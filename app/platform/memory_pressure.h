// OS memory-pressure signals and installed RAM (MEM-001, MEM-003).
// Platform-specific (PLT-008): app/platform/win/memory_pressure_win.cc
// (CreateMemoryResourceNotification), app/platform/mac/memory_pressure_mac.mm
// (DISPATCH_SOURCE_TYPE_MEMORYPRESSURE).
//
// Event-driven, no polling (PERF-040): Windows waits on the low-memory
// notification object in the thread pool (RegisterWaitForSingleObject);
// macOS uses a dispatch source. While the system stays low on memory the
// signal repeats at most every kMemoryPressureRepeatMs.
//
// Process-wide (one OS subscription however many profiles observe it).
// UI thread only; observers run on the UI thread.

#pragma once

#include <cstdint>
#include <functional>

namespace veyra::platform {

inline constexpr int kMemoryPressureRepeatMs = 30 * 1000;

// Installed physical memory in bytes (0 if unknown).
uint64_t InstalledMemoryBytes();

// Adds an observer called on every pressure signal; returns its id. The OS
// subscription starts with the first observer and stops with the last.
int AddMemoryPressureObserver(std::function<void()> observer);
void RemoveMemoryPressureObserver(int id);

// Tests (--veyra-memory-test): delivers one signal to the observers through
// the same path as an OS notification.
void SimulateMemoryPressure();

}  // namespace veyra::platform
