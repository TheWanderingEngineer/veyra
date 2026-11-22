// MEM-003 on macOS: a DISPATCH_SOURCE_TYPE_MEMORYPRESSURE source (warn and
// critical levels) on the main queue: event-driven, no polling (PERF-040).
// Repeated signals are coalesced to at most one per kMemoryPressureRepeatMs.
// Not compiled yet (macOS is not built in this phase).

#include "app/platform/memory_pressure.h"

#include <dispatch/dispatch.h>
#include <sys/sysctl.h>

#include <chrono>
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
  dispatch_source_t source = nullptr;
  int64_t last_signal_ms = 0;
};

// UI thread only.
PressureState& State() {
  static PressureState state;
  return state;
}

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

void Deliver() {
  CEF_REQUIRE_UI_THREAD();
  const std::map<int, std::function<void()>> observers = State().observers;
  for (const auto& [id, observer] : observers) observer();
}

void OnSignaled() {
  CEF_REQUIRE_UI_THREAD();
  PressureState& s = State();
  if (!s.source) return;
  const int64_t now = NowMs();
  if (s.last_signal_ms && now - s.last_signal_ms < kMemoryPressureRepeatMs) return;
  s.last_signal_ms = now;
  LOG(WARNING) << "Memory pressure notification";
  Deliver();
}

void Start() {
  PressureState& s = State();
  s.source = dispatch_source_create(DISPATCH_SOURCE_TYPE_MEMORYPRESSURE, 0,
                                    DISPATCH_MEMORYPRESSURE_WARN | DISPATCH_MEMORYPRESSURE_CRITICAL,
                                    dispatch_get_main_queue());
  if (!s.source) {
    LOG(ERROR) << "Cannot create the memory pressure dispatch source";
    return;
  }
  dispatch_source_set_event_handler(s.source, ^{
    // The main queue is the CEF UI thread on macOS; post anyway so observers
    // always run from a CEF task.
    CefPostTask(TID_UI, base::BindOnce(&OnSignaled));
  });
  dispatch_resume(s.source);
}

void Stop() {
  PressureState& s = State();
  if (!s.source) return;
  dispatch_source_cancel(s.source);
#if !__has_feature(objc_arc)
  dispatch_release(s.source);  // ARC releases it otherwise.
#endif
  s.source = nullptr;
}

}  // namespace

uint64_t InstalledMemoryBytes() {
  uint64_t bytes = 0;
  size_t size = sizeof(bytes);
  if (sysctlbyname("hw.memsize", &bytes, &size, nullptr, 0) != 0) return 0;
  return bytes;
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
