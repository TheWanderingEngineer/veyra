#include "app/core/tabs/ghost_tabs.h"

#include <algorithm>

namespace veyra::tabs {

std::optional<int> GhostMinutesFor(std::string_view id) {
  for (const GhostDuration& d : kGhostDurations) {
    if (d.id == id) return d.minutes;
  }
  return std::nullopt;
}

int SanitizeGhostMinutes(int minutes) {
  for (const GhostDuration& d : kGhostDurations) {
    if (d.minutes == minutes) return minutes;
  }
  return 0;
}

std::string GhostDurationLabel(int minutes) {
  for (const GhostDuration& d : kGhostDurations) {
    if (d.minutes == minutes) return std::string(d.label);
  }
  auto unit = [](int n, const char* one, const char* many) {
    return std::to_string(n) + " " + (n == 1 ? one : many);
  };
  if (minutes >= 24 * 60 && minutes % (24 * 60) == 0) return unit(minutes / (24 * 60), "day", "days");
  if (minutes >= 60 && minutes % 60 == 0) return unit(minutes / 60, "hour", "hours");
  return unit(std::max(minutes, 0), "minute", "minutes");
}

int64_t RestoredIdleMs(int64_t last_used_wall_ms, int64_t now_wall_ms) {
  if (last_used_wall_ms <= 0) return 0;  // Unknown: counts from now.
  return std::max<int64_t>(0, now_wall_ms - last_used_wall_ms);
}

bool GhostExpired(int64_t idle_ms, int minutes) {
  return minutes > 0 && idle_ms >= static_cast<int64_t>(minutes) * 60000;
}

void GhostClock::Start(int64_t now_steady_ms, int64_t idle_ms) {
  last_used_ = now_steady_ms - std::max<int64_t>(0, idle_ms);
}

int64_t GhostClock::IdleMs(int64_t now_steady_ms) const {
  return std::max<int64_t>(0, now_steady_ms - last_used_);
}

}  // namespace veyra::tabs
