// Ghost tabs (TAB-017): temporary tabs that close by themselves after a while
// without use, and never leave the device. CEF-free rules (unit tested in
// tests/unit/ghost_tabs_test.cc); app/core/veyra_window_ghost.cc applies them.
//
// "Without use" is the time since the tab was last the active tab of a
// focused window, or last played sound. The duration is the profile's
// setting (tabs.ghostDuration, default one day) unless the tab has its own.
//
// Clocks: inside one run the idle time is measured on the steady clock, so
// changing the computer's clock never closes (or keeps) a tab early. Across a
// restart only the wall clock exists: the session saves when the tab was last
// used (wall ms) and the next start counts from there; a clock set back in
// between counts as no time passed, never as negative time.
//
// Covers: TAB-017

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace veyra::tabs {

struct GhostDuration {
  std::string_view id;  // The pref value ("1d").
  int minutes;
  std::string_view label;  // "1 day".
};

// The choices, shortest first (Settings and the tab menu).
inline constexpr std::array<GhostDuration, 8> kGhostDurations = {{
    {"30m", 30, "30 minutes"},
    {"1h", 60, "1 hour"},
    {"6h", 6 * 60, "6 hours"},
    {"12h", 12 * 60, "12 hours"},
    {"1d", 24 * 60, "1 day"},
    {"3d", 3 * 24 * 60, "3 days"},
    {"1w", 7 * 24 * 60, "1 week"},
    {"1mo", 30 * 24 * 60, "1 month"},
}};
inline constexpr std::string_view kDefaultGhostDuration = "1d";
inline constexpr int kDefaultGhostMinutes = 24 * 60;
// How often open ghost tabs are checked (also once at startup and after a
// window becomes active).
inline constexpr int kGhostCheckIntervalMs = 60 * 1000;

// Minutes for a pref value; nullopt if it is not one of kGhostDurations.
std::optional<int> GhostMinutesFor(std::string_view id);
// A tab's own duration (minutes) if it is one of the choices; 0 otherwise
// (0 = follow the profile's setting).
int SanitizeGhostMinutes(int minutes);
// The duration that applies: the tab's own, else the profile's.
inline int EffectiveGhostMinutes(int tab_minutes, int profile_minutes) {
  return tab_minutes > 0 ? tab_minutes : profile_minutes;
}
// "1 day", "3 days", "6 hours", "30 minutes" (also for any other count).
std::string GhostDurationLabel(int minutes);

// Idle time of a tab restored from the session: from the wall time it was
// last used to |now_wall_ms|; a future time (clock set back) counts as 0.
int64_t RestoredIdleMs(int64_t last_used_wall_ms, int64_t now_wall_ms);
// True when a tab idle for |idle_ms| has outlived |minutes|.
bool GhostExpired(int64_t idle_ms, int minutes);

// One open ghost tab's clock, in steady milliseconds of this run.
class GhostClock {
 public:
  // A new or restored tab, idle for |idle_ms| already.
  void Start(int64_t now_steady_ms, int64_t idle_ms = 0);
  // In use right now (active in a focused window, playing sound).
  void Touch(int64_t now_steady_ms) { last_used_ = now_steady_ms; }
  int64_t IdleMs(int64_t now_steady_ms) const;
  // For the session: when it was last used, on the wall clock.
  int64_t LastUsedWallMs(int64_t now_steady_ms, int64_t now_wall_ms) const {
    return now_wall_ms - IdleMs(now_steady_ms);
  }
  // Wall ms when it closes if it stays unused (the hover card).
  int64_t ClosesAtWallMs(int64_t now_steady_ms, int64_t now_wall_ms, int minutes) const {
    return LastUsedWallMs(now_steady_ms, now_wall_ms) + static_cast<int64_t>(minutes) * 60000;
  }

 private:
  int64_t last_used_ = 0;
};

}  // namespace veyra::tabs
