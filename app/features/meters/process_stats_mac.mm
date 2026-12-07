// macOS process sampling for the live usage meters (process_stats.h).

#include "app/features/meters/process_stats.h"

#include <libproc.h>
#include <mach/mach_time.h>
#include <sys/resource.h>
#include <sys/sysctl.h>
#include <unistd.h>

#include <algorithm>
#include <set>
#include <thread>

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

}  // namespace

std::vector<ProcSample> SampleProcesses() {
  std::vector<ProcSample> out;
  const pid_t self = getpid();
  std::set<pid_t> ours = {self};
  std::vector<pid_t> frontier = {self};
  for (int depth = 0; depth < 2 && !frontier.empty(); ++depth) {
    std::vector<pid_t> next;
    for (pid_t parent : frontier) {
      for (pid_t child : Children(parent)) {
        if (ours.insert(child).second) next.push_back(child);
      }
    }
    frontier = std::move(next);
  }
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
