// macOS process sampling for the live usage meters (process_stats.h).

#include "app/features/meters/process_stats.h"

#include <libproc.h>
#include <mach/mach_time.h>
#include <sys/resource.h>
#include <sys/sysctl.h>
#include <unistd.h>

#include <signal.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace veyra::meters {

namespace {

// proc_pid_rusage reports CPU time in Mach absolute time units (not ns on Apple Silicon).
uint64_t MachToNs(uint64_t t) {
  static const mach_timebase_info_data_t tb = [] {
    mach_timebase_info_data_t info = {};
    mach_timebase_info(&info);
    if (!info.denom) info = {1, 1};
    return info;
  }();
  return t * tb.numer / tb.denom;
}

std::vector<pid_t> Children(pid_t parent) {
  std::vector<pid_t> pids(512);
  const int bytes = proc_listpids(PROC_PPID_ONLY, static_cast<uint32_t>(parent), pids.data(),
                                  static_cast<int>(pids.size() * sizeof(pid_t)));
  if (bytes <= 0) return {};
  pids.resize(std::min(pids.size(), static_cast<size_t>(bytes) / sizeof(pid_t)));
  std::vector<pid_t> out;
  for (pid_t p : pids) {
    if (p > 0) out.push_back(p);
  }
  return out;
}

// Veyra's process and its descendants (child -> parent): two levels, as on Windows.
std::map<pid_t, pid_t> VeyraTree() {
  const pid_t self = getpid();
  std::map<pid_t, pid_t> tree = {{self, getppid()}};
  std::vector<pid_t> frontier = {self};
  for (int depth = 0; depth < 2 && !frontier.empty(); ++depth) {
    std::vector<pid_t> next;
    for (pid_t parent : frontier) {
      for (pid_t child : Children(parent)) {
        if (tree.emplace(child, parent).second) next.push_back(child);
      }
    }
    frontier = std::move(next);
  }
  return tree;
}

}  // namespace

std::vector<ProcSample> SampleProcesses() {
  std::vector<ProcSample> out;
  std::set<pid_t> ours;
  for (const auto& [pid, parent] : VeyraTree()) ours.insert(pid);
  for (pid_t pid : ours) {
    rusage_info_v2 ri = {};
    if (proc_pid_rusage(pid, RUSAGE_INFO_V2, reinterpret_cast<rusage_info_t*>(&ri)) != 0) continue;
    ProcSample s;
    s.pid = pid;
    s.cpu_ns = MachToNs(ri.ri_user_time + ri.ri_system_time);
    s.mem_bytes = ri.ri_phys_footprint;
    out.push_back(s);
  }
  return out;
}

namespace {

// argv of a process of the same user, joined with spaces (KERN_PROCARGS2: argc, the executable path, padding, then
// argv). "" if it cannot be read.
std::string CommandLineOf(pid_t pid) {
  static const int arg_max = [] {
    int mib[2] = {CTL_KERN, KERN_ARGMAX};
    int value = 0;
    size_t len = sizeof value;
    return sysctl(mib, 2, &value, &len, nullptr, 0) == 0 && value > 0 ? std::min(value, 1 << 20) : 256 * 1024;
  }();
  std::vector<char> buf(static_cast<size_t>(arg_max));
  int mib[3] = {CTL_KERN, KERN_PROCARGS2, pid};
  size_t len = buf.size();
  if (sysctl(mib, 3, buf.data(), &len, nullptr, 0) != 0 || len < sizeof(int)) return {};
  int argc = 0;
  std::memcpy(&argc, buf.data(), sizeof argc);
  size_t at = sizeof argc;
  while (at < len && buf[at] != '\0') ++at;  // the executable path
  while (at < len && buf[at] == '\0') ++at;  // padding
  std::string line;
  for (int i = 0; i < argc && at < len; ++i) {
    const size_t start = at;
    while (at < len && buf[at] != '\0') ++at;
    if (!line.empty()) line += ' ';
    line.append(buf.data() + start, at - start);
    ++at;
  }
  return line;
}

std::string ExeNameOf(pid_t pid) {
  char path[PROC_PIDPATHINFO_MAXSIZE] = {};
  if (proc_pidpath(pid, path, sizeof path) <= 0) return {};
  std::string p(path);
  const size_t slash = p.rfind('/');
  return slash == std::string::npos ? p : p.substr(slash + 1);
}

struct DetailCache {
  std::mutex mu;
  std::map<pid_t, std::pair<uint64_t, std::pair<std::string, std::string>>> lines;  // pid -> start, (exe, line)
};
DetailCache& Lines() {
  static DetailCache* c = new DetailCache();
  return *c;
}

}  // namespace

std::vector<ProcDetail> SampleProcessDetails() {
  std::vector<ProcDetail> out;
  const pid_t self = getpid();
  DetailCache& cache = Lines();
  std::lock_guard<std::mutex> lock(cache.mu);
  std::set<pid_t> seen;
  for (const auto& [pid, parent] : VeyraTree()) {
    rusage_info_v2 ri = {};
    if (proc_pid_rusage(pid, RUSAGE_INFO_V2, reinterpret_cast<rusage_info_t*>(&ri)) != 0) continue;
    ProcDetail d;
    d.pid = pid;
    d.ppid = parent;
    d.start_id = ri.ri_proc_start_abstime;
    d.cpu_ns = MachToNs(ri.ri_user_time + ri.ri_system_time);
    d.mem_bytes = ri.ri_phys_footprint;
    d.is_self = pid == self;
    auto& cached = cache.lines[pid];
    if (cached.first != d.start_id || cached.second.first.empty()) {
      cached = {d.start_id, {ExeNameOf(pid), d.is_self ? std::string() : CommandLineOf(pid)}};
    }
    d.exe = cached.second.first;
    d.command_line = cached.second.second;
    seen.insert(pid);
    out.push_back(std::move(d));
  }
  for (auto it = cache.lines.begin(); it != cache.lines.end();) {
    it = seen.count(it->first) ? std::next(it) : cache.lines.erase(it);
  }
  return out;
}

bool EndProcess(int64_t pid) {
  if (pid <= 0 || static_cast<pid_t>(pid) == getpid()) return false;
  return kill(static_cast<pid_t>(pid), SIGKILL) == 0;
}

uint64_t TotalMemoryBytes() {
  uint64_t mem = 0;
  size_t len = sizeof mem;
  return sysctlbyname("hw.memsize", &mem, &len, nullptr, 0) == 0 ? mem : 0;
}

int LogicalCores() {
  const unsigned n = std::thread::hardware_concurrency();
  return n ? static_cast<int>(n) : 1;
}

}  // namespace veyra::meters
