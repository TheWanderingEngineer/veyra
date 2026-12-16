// Windows process sampling for the live usage meters (process_stats.h).

#if defined(_WIN32)

#include "app/features/meters/process_stats.h"

#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>

#include <winternl.h>

#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace veyra::meters {

namespace {

uint64_t FileTimeNs(const FILETIME& ft) {
  ULARGE_INTEGER v;
  v.LowPart = ft.dwLowDateTime;
  v.HighPart = ft.dwHighDateTime;
  return v.QuadPart * 100;  // 100 ns units
}

struct TreeEntry {
  DWORD ppid = 0;
  std::wstring exe;
};

// Veyra's process and its descendants (pid -> parent, executable), from one Toolhelp snapshot.
std::map<DWORD, TreeEntry> VeyraTree() {
  const DWORD self = GetCurrentProcessId();
  std::map<DWORD, TreeEntry> tree;
  tree[self] = TreeEntry{};
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snap != INVALID_HANDLE_VALUE) {
    std::multimap<DWORD, DWORD> children;  // parent -> child
    std::map<DWORD, TreeEntry> all;
    PROCESSENTRY32W pe = {};
    pe.dwSize = sizeof pe;
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
      all[pe.th32ProcessID] = TreeEntry{pe.th32ParentProcessID, pe.szExeFile};
      if (pe.th32ProcessID != self) children.emplace(pe.th32ParentProcessID, pe.th32ProcessID);
    }
    CloseHandle(snap);
    if (auto me = all.find(self); me != all.end()) tree[self] = me->second;
    // Two levels below the browser are enough (helpers do not start further processes); a stale parent ID of an
    // unrelated process is filtered by the start-time check below.
    std::vector<DWORD> frontier = {self};
    for (int depth = 0; depth < 2 && !frontier.empty(); ++depth) {
      std::vector<DWORD> next;
      for (DWORD parent : frontier) {
        auto [b, e] = children.equal_range(parent);
        for (auto it = b; it != e; ++it) {
          if (tree.emplace(it->second, all[it->second]).second) next.push_back(it->second);
        }
      }
      frontier = std::move(next);
    }
  }
  return tree;
}

}  // namespace

std::vector<ProcSample> SampleProcesses() {
  std::vector<ProcSample> out;
  const DWORD self = GetCurrentProcessId();
  std::set<DWORD> ours;
  for (const auto& [pid, entry] : VeyraTree()) ours.insert(pid);
  FILETIME self_created = {}, unused1 = {}, unused2 = {}, unused3 = {};
  GetProcessTimes(GetCurrentProcess(), &self_created, &unused1, &unused2, &unused3);
  for (DWORD pid : ours) {
    HANDLE h = pid == self ? GetCurrentProcess() : OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) continue;
    FILETIME created = {}, exited = {}, kernel = {}, user = {};
    ProcSample s;
    s.pid = pid;
    bool keep = GetProcessTimes(h, &created, &exited, &kernel, &user) != 0;
    // A reused ID whose parent ID merely matches ours: started before Veyra.
    if (keep && pid != self && CompareFileTime(&created, &self_created) < 0) keep = false;
    if (keep) {
      s.cpu_ns = FileTimeNs(kernel) + FileTimeNs(user);
      // Private commit: what Chromium's task manager calls the memory footprint on Windows.
      PROCESS_MEMORY_COUNTERS_EX mc = {};
      mc.cb = sizeof mc;
      if (GetProcessMemoryInfo(h, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mc), sizeof mc)) {
        s.mem_bytes = mc.PrivateUsage;
      }
      out.push_back(s);
    }
    if (pid != self) CloseHandle(h);
  }
  return out;
}

namespace {

std::string Utf8(const std::wstring& w) {
  if (w.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
  std::string s(static_cast<size_t>(n > 0 ? n : 0), '\0');
  if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
  return s;
}

// The process's command line (ProcessCommandLineInformation, Windows 8.1+; PROCESS_QUERY_LIMITED_INFORMATION is
// enough, also for Chromium's sandboxed children). "" if it cannot be read.
std::string CommandLineOf(HANDLE h) {
  using QueryFn = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
  static const QueryFn query = reinterpret_cast<QueryFn>(
      reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess")));
  if (!query) return {};
  constexpr ULONG kProcessCommandLineInformation = 60;
  ULONG needed = 0;
  query(h, kProcessCommandLineInformation, nullptr, 0, &needed);
  if (needed < sizeof(UNICODE_STRING) || needed > (1u << 20)) return {};
  std::vector<unsigned char> buf(needed);
  if (query(h, kProcessCommandLineInformation, buf.data(), needed, &needed) < 0) return {};
  const auto* us = reinterpret_cast<const UNICODE_STRING*>(buf.data());
  if (!us->Buffer || us->Length == 0) return {};
  return Utf8(std::wstring(us->Buffer, us->Length / sizeof(wchar_t)));
}

// Command lines read once per process (pid + creation time): a renderer's does not change.
struct CommandLineCache {
  std::mutex mu;
  std::map<DWORD, std::pair<uint64_t, std::string>> lines;
};
CommandLineCache& Lines() {
  static CommandLineCache* c = new CommandLineCache();
  return *c;
}

}  // namespace

std::vector<ProcDetail> SampleProcessDetails() {
  std::vector<ProcDetail> out;
  const DWORD self = GetCurrentProcessId();
  const std::map<DWORD, TreeEntry> tree = VeyraTree();
  FILETIME self_created = {}, unused1 = {}, unused2 = {}, unused3 = {};
  GetProcessTimes(GetCurrentProcess(), &self_created, &unused1, &unused2, &unused3);
  CommandLineCache& cache = Lines();
  std::lock_guard<std::mutex> lock(cache.mu);
  std::set<DWORD> seen;
  for (const auto& [pid, entry] : tree) {
    HANDLE h = pid == self ? GetCurrentProcess() : OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) continue;
    FILETIME created = {}, exited = {}, kernel = {}, user = {};
    bool keep = GetProcessTimes(h, &created, &exited, &kernel, &user) != 0;
    if (keep && pid != self && CompareFileTime(&created, &self_created) < 0) keep = false;
    if (keep) {
      ProcDetail d;
      d.pid = pid;
      d.ppid = entry.ppid;
      d.start_id = FileTimeNs(created);
      d.cpu_ns = FileTimeNs(kernel) + FileTimeNs(user);
      d.is_self = pid == self;
      d.exe = Utf8(entry.exe);
      PROCESS_MEMORY_COUNTERS_EX mc = {};
      mc.cb = sizeof mc;
      if (GetProcessMemoryInfo(h, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mc), sizeof mc)) {
        d.mem_bytes = mc.PrivateUsage;
      }
      auto& cached = cache.lines[pid];
      if (cached.first != d.start_id || (cached.second.empty() && !d.is_self)) {
        cached = {d.start_id, d.is_self ? std::string() : CommandLineOf(h)};
      }
      d.command_line = cached.second;
      seen.insert(pid);
      out.push_back(std::move(d));
    }
    if (pid != self) CloseHandle(h);
  }
  for (auto it = cache.lines.begin(); it != cache.lines.end();) {
    it = seen.count(it->first) ? std::next(it) : cache.lines.erase(it);
  }
  return out;
}

bool EndProcess(int64_t pid) {
  if (pid <= 0 || static_cast<DWORD>(pid) == GetCurrentProcessId()) return false;
  HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, static_cast<DWORD>(pid));
  if (!h) return false;
  // 1 = Chromium's RESULT_CODE_KILLED: the tab reports "killed", as with Chrome's own task manager.
  const bool ok = TerminateProcess(h, 1) != 0;
  CloseHandle(h);
  return ok;
}

uint64_t TotalMemoryBytes() {
  MEMORYSTATUSEX ms = {};
  ms.dwLength = sizeof ms;
  return GlobalMemoryStatusEx(&ms) ? ms.ullTotalPhys : 0;
}

int LogicalCores() {
  const unsigned n = std::thread::hardware_concurrency();
  return n ? static_cast<int>(n) : 1;
}

}  // namespace veyra::meters

#endif  // _WIN32
