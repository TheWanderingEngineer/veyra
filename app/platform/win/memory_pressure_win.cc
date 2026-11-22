// MEM-003 on Windows: the system's low-memory notification object
// (CreateMemoryResourceNotification(LowMemoryResourceNotification)), waited
// on in the thread pool with RegisterWaitForSingleObject: no polling
// (PERF-040). The object stays signaled while memory is low, so after each
// signal the wait is re-armed only kMemoryPressureRepeatMs later.
//
// Note: Windows signals "low" late (roughly 32 MB of available memory per
// 4 GB of RAM, at most 64 MB), i.e. when the system already trims working
// sets. docs/KNOWN_GAPS.md has the proposal for an earlier level.

#include "app/platform/memory_pressure.h"

#include <windows.h>

#include <map>
#include <utility>

#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra::platform {
namespace {

struct PressureState {
  std::map<int, std::function<void()>> observers;
  int next_id = 1;
  HANDLE notification = nullptr;
  HANDLE wait = nullptr;
  // Invalidates callbacks and re-arm tasks of an earlier subscription.
  intptr_t generation = 0;
};

// UI thread only.
PressureState& State() {
  static PressureState state;
  return state;
}

void Deliver() {
  CEF_REQUIRE_UI_THREAD();
  // A copy: observers may add or remove observers.
  const std::map<int, std::function<void()>> observers = State().observers;
  for (const auto& [id, observer] : observers) observer();
}

void Arm();

void Rearm(intptr_t generation) {
  PressureState& s = State();
  if (s.generation == generation && s.notification && !s.wait) Arm();
}

void OnSignaled(intptr_t generation) {
  CEF_REQUIRE_UI_THREAD();
  PressureState& s = State();
  if (s.generation != generation || !s.wait) return;
  // One-shot wait: release it (the callback has returned or is returning;
  // INVALID_HANDLE_VALUE waits for it), deliver, re-arm later.
  UnregisterWaitEx(s.wait, INVALID_HANDLE_VALUE);
  s.wait = nullptr;
  LOG(WARNING) << "Low memory notification";
  Deliver();
  CefPostDelayedTask(TID_UI, base::BindOnce(&Rearm, generation), kMemoryPressureRepeatMs);
}

VOID CALLBACK WaitCallback(PVOID context, BOOLEAN /*timed_out*/) {
  // Thread-pool thread: hop to the UI thread.
  CefPostTask(TID_UI, base::BindOnce(&OnSignaled, reinterpret_cast<intptr_t>(context)));
}

void Arm() {
  PressureState& s = State();
  if (!RegisterWaitForSingleObject(&s.wait, s.notification, &WaitCallback,
                                   reinterpret_cast<PVOID>(s.generation), INFINITE,
                                   WT_EXECUTEONLYONCE)) {
    LOG(ERROR) << "RegisterWaitForSingleObject failed: " << GetLastError();
    s.wait = nullptr;
  }
}

void Start() {
  PressureState& s = State();
  ++s.generation;
  s.notification = CreateMemoryResourceNotification(LowMemoryResourceNotification);
  if (!s.notification) {
    LOG(ERROR) << "CreateMemoryResourceNotification failed: " << GetLastError();
    return;
  }
  Arm();
}

void Stop() {
  PressureState& s = State();
  ++s.generation;
  if (s.wait) UnregisterWaitEx(s.wait, INVALID_HANDLE_VALUE);
  s.wait = nullptr;
  if (s.notification) CloseHandle(s.notification);
  s.notification = nullptr;
}

}  // namespace

uint64_t InstalledMemoryBytes() {
  ULONGLONG kb = 0;
  // The installed (nominal) size: "8 GB" machines report 8 GB here, while
  // GlobalMemoryStatusEx subtracts hardware-reserved memory.
  if (GetPhysicallyInstalledSystemMemory(&kb) && kb > 0) return kb * 1024ull;
  MEMORYSTATUSEX status = {};
  status.dwLength = sizeof(status);
  return GlobalMemoryStatusEx(&status) ? status.ullTotalPhys : 0;
}

int AddMemoryPressureObserver(std::function<void()> observer) {
  CEF_REQUIRE_UI_THREAD();
  PressureState& s = State();
  const int id = s.next_id++;
  s.observers.emplace(id, std::move(observer));
  if (s.observers.size() == 1) Start();
  return id;
}

void RemoveMemoryPressureObserver(int id) {
  CEF_REQUIRE_UI_THREAD();
  PressureState& s = State();
  if (s.observers.erase(id) && s.observers.empty()) Stop();
}

void SimulateMemoryPressure() {
  CEF_REQUIRE_UI_THREAD();
  LOG(WARNING) << "Simulated memory pressure";
  CefPostTask(TID_UI, base::BindOnce(&Deliver));
}

}  // namespace veyra::platform
