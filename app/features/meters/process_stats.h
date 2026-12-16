// Live usage meters (MEM-008): the OS side. Samples Veyra's processes (this browser process and every process it
// started: renderers, GPU, utilities, crash handler) without any permission: Windows Toolhelp snapshot +
// GetProcessTimes / GetProcessMemoryInfo (private commit, PrivateUsage); macOS proc_listpids(PROC_PPID_ONLY) +
// proc_pid_rusage (CPU time, physical footprint). Network bytes come from Veyra's own counters
// (core/meters_math.h NetCounters), not from the OS.
//
// Any thread (the meters feature samples on a file thread).

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "app/features/meters/core/meters_math.h"

namespace veyra::meters {

std::vector<ProcSample> SampleProcesses();
uint64_t TotalMemoryBytes();
int LogicalCores();

// The task manager (MEM-007, app/features/taskmanager): the same process tree in detail. Command lines are read once
// per process (Windows NtQueryInformationProcess, macOS KERN_PROCARGS2) and cached by pid and start time.
struct ProcDetail {
  int64_t pid = 0;
  int64_t ppid = 0;
  uint64_t start_id = 0;   // creation time (Windows FILETIME, macOS Mach absolute time)
  uint64_t cpu_ns = 0;
  uint64_t mem_bytes = 0;  // Windows PrivateUsage, macOS ri_phys_footprint (as SampleProcesses)
  std::string exe;         // executable file name
  std::string command_line;
  bool is_self = false;    // this browser process
};
std::vector<ProcDetail> SampleProcessDetails();
// Ends one process (Windows TerminateProcess with Chromium's "killed" exit code 1, macOS SIGKILL). The caller checks
// first that |pid| is one of Veyra's own children (SampleProcessDetails, start time); never this process. Any thread.
bool EndProcess(int64_t pid);

}  // namespace veyra::meters
