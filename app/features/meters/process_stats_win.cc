// Windows process sampling for the live usage meters (process_stats.h).

#if defined(_WIN32)

#include "app/features/meters/process_stats.h"

#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>

#include <map>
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

}  // namespace

std::vector<ProcSample> SampleProcesses() {
  std::vector<ProcSample> out;
  const DWORD self = GetCurrentProcessId();
  std::set<DWORD> ours = {self};
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snap != INVALID_HANDLE_VALUE) {
    std::multimap<DWORD, DWORD> children;  // parent -> child
    PROCESSENTRY32W pe = {};
    pe.dwSize = sizeof pe;
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
      if (pe.th32ProcessID != self) children.emplace(pe.th32ParentProcessID, pe.th32ProcessID);
    }
    CloseHandle(snap);
    // Two levels below the browser are enough (helpers do not start further processes); a stale parent ID of an
    // unrelated process is filtered by the start-time check below.
    std::vector<DWORD> frontier = {self};
    for (int depth = 0; depth < 2 && !frontier.empty(); ++depth) {
      std::vector<DWORD> next;
      for (DWORD parent : frontier) {
        auto [b, e] = children.equal_range(parent);
        for (auto it = b; it != e; ++it) {
          if (ours.insert(it->second).second) next.push_back(it->second);
        }
      }
      frontier = std::move(next);
    }
  }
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
