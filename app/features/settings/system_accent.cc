#include "app/features/settings/system_accent.h"

#include <map>
#include <utility>

#include "include/base/cef_callback.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra::settings {
namespace {

std::map<int, std::function<void()>>& Observers() {
  static auto* observers = new std::map<int, std::function<void()>>();
  return *observers;
}
int g_next_id = 0;
bool g_watching = false;
bool g_pending = false;

void Deliver() {
  g_pending = false;
  // Copied: an observer may remove itself.
  const auto observers = Observers();
  for (const auto& [id, fn] : observers) {
    if (Observers().count(id)) fn();
  }
}

}  // namespace

std::optional<uint32_t> SystemAccentColor() { return internal::ReadPlatformAccent(); }

int AddSystemAccentObserver(std::function<void()> changed) {
  const int id = ++g_next_id;
  Observers()[id] = std::move(changed);
  if (!g_watching) {
    g_watching = true;
    internal::StartPlatformAccentWatch();
  }
  return id;
}

void RemoveSystemAccentObserver(int id) { Observers().erase(id); }

namespace internal {

void NotifySystemAccentChanged() {
  // Windows sends a burst while the accent animates in Settings: one delivery after it settles.
  if (g_pending) return;
  g_pending = true;
  CefPostDelayedTask(TID_UI, base::BindOnce(&Deliver), 200);
}

#if !defined(_WIN32) && !defined(__APPLE__)
std::optional<uint32_t> ReadPlatformAccent() { return std::nullopt; }
void StartPlatformAccentWatch() {}
#endif

}  // namespace internal
}  // namespace veyra::settings
