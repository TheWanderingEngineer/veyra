// Tab sorting and old-tab cleanup (TAB-013). CEF-free, unit tested (tests/unit/spaces_test.cc).
//
// Sorting (commands "Sort tabs by site / by title / by last used", one space at a time): pinned tabs stay first in
// their order; groups keep their order and stay together, right after the pinned tabs, each sorted inside; then the
// tabs outside groups, sorted. Ties keep the current order (stable).
//
// Cleanup ("Clean up tabs" panel, and the optional "Close tabs not used for X days"): a tab is offered when it was
// not used for |days| days (stale) or when another tab of the same space shows the same page (duplicate: all but the
// most recently used copy). Never offered: the active tab, pinned tabs, tabs playing sound, tabs set to "Never sleep"
// (keep-awake), tabs in a mirrored group (they live on every device), ghost tabs (they close themselves) and new tab
// pages (they cost nothing).

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::spaces {

inline constexpr int64_t kDayMs = 24LL * 60 * 60 * 1000;
inline constexpr int kDefaultCleanupDays = 7;
inline constexpr int kMinCleanupDays = 1;
inline constexpr int kMaxCleanupDays = 365;
// The automatic cleanup looks at most this often.
inline constexpr int64_t kAutoCloseCheckMs = 60LL * 60 * 1000;
// The optional "Close tabs not used for X days" (pref, registered by app/features/spaces/spaces_feature.cc; edited in
// Settings > Tabs): "off" (default) or one of the choices below.
inline constexpr char kAutoClosePref[] = "tabs.autoClose";
inline constexpr char kAutoCloseOff[] = "off";
inline constexpr std::string_view kAutoCloseChoices[] = {"off", "1d", "3d", "7d", "14d", "30d"};
// The days of a choice ("7d": 7); 0 for "off" or anything else.
int AutoCloseDays(std::string_view choice);

enum class SortMode { kSite, kTitle, kLastUsed };
// "site" | "title" | "lastUsed".
bool ParseSortMode(std::string_view name, SortMode* out);

struct TidyTab {
  int id = 0;
  bool pinned = false;
  int group = 0;
  std::string url;
  std::string title;          // What the sidebar shows (custom name or page title).
  int64_t last_used_ms = 0;   // Wall ms; 0: unknown (counts as just used).
  bool active = false;
  bool audible = false;
  bool keep_awake = false;
  bool mirrored = false;      // In a mirrored group (or a synced pinned tab).
  bool ghost = false;
  bool new_tab_page = false;
  bool operator==(const TidyTab&) const = default;
};

// The site a tab is sorted by: the host without "www." (lower case), else the URL.
std::string SortSite(std::string_view url);

// The new order of |tabs| (one space, in strip order): see the top.
std::vector<int> SortedOrder(const std::vector<TidyTab>& tabs, SortMode mode);

struct CleanupCandidate {
  int id = 0;
  bool stale = false;
  bool duplicate = false;
  int64_t idle_ms = 0;  // How long unused (0 for the active tab / unknown).
  bool operator==(const CleanupCandidate&) const = default;
};

// The tabs of one space (strip order) the panel offers, in strip order. |days| clamped to the allowed range.
std::vector<CleanupCandidate> CleanupCandidates(const std::vector<TidyTab>& tabs, int64_t now_ms, int days);

// The automatic cleanup: stale tabs only (never duplicates), same exclusions.
std::vector<int> AutoCloseIds(const std::vector<TidyTab>& tabs, int64_t now_ms, int days);

}  // namespace veyra::spaces
