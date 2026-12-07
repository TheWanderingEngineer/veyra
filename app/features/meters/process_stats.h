// Live usage meters (MEM-008): the OS side. Samples Veyra's processes (this browser process and every process it
// started: renderers, GPU, utilities, crash handler) without any permission: Windows Toolhelp snapshot +
// GetProcessTimes / GetProcessMemoryInfo (private working set); macOS proc_listpids(PROC_PPID_ONLY) +
// proc_pid_rusage (CPU time, physical footprint). Network bytes come from Veyra's own counters
// (core/meters_math.h NetCounters), not from the OS.
//
// Any thread (the meters feature samples on a file thread).

#pragma once

#include <cstdint>
#include <vector>

#include "app/features/meters/core/meters_math.h"

namespace veyra::meters {

std::vector<ProcSample> SampleProcesses();
uint64_t TotalMemoryBytes();
int LogicalCores();

}  // namespace veyra::meters
