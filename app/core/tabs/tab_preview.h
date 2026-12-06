// Tab hover cards (TAB-008): when a tab's page thumbnail is taken and which
// part of the page it shows. CEF-free (unit tested in
// tests/unit/tabs_plus_test.cc); the capture itself is platform code
// (app/platform/thumbnail.h) driven by app/core/veyra_window_tabsplus.cc.
//
// Thumbnails are cheap by construction: only the tab the user sees is ever
// captured (a hidden or sleeping tab keeps its last picture), once after its
// page finished loading, once after it became the active tab, when the
// pointer enters the tab list (so the tab being left has a fresh picture
// before the user picks another; at most every kThumbnailHintMinAgeMs) and
// right before another tab replaces it on screen (keyboard switches; at most
// every kThumbnailSwitchMinAgeMs). No timer runs while nothing happens. A picture is
// a small JPEG kept in memory with the tab only (never written to disk, so
// private windows leave nothing either) and dropped with the tab.
//
// Covers: TAB-008

#pragma once

#include <cstdint>

namespace veyra::tabs {

// The card's picture: at most this many pixels, 16:10.
inline constexpr int kThumbnailMaxWidth = 400;
inline constexpr int kThumbnailMaxHeight = 250;
inline constexpr int kThumbnailQuality = 72;  // JPEG, 0..100.
// After the active tab's page finished loading / after a tab became active.
inline constexpr int kThumbnailAfterLoadMs = 900;
inline constexpr int kThumbnailAfterActivateMs = 1200;
// The sidebar's hint (pointer entered the tab list) refreshes a picture
// older than this.
inline constexpr int64_t kThumbnailHintMinAgeMs = 2000;
// Switching tabs: the tab being left (still on screen) gets a picture if its
// last one is older than this.
inline constexpr int64_t kThumbnailSwitchMinAgeMs = 10000;

struct CropRect {
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
};

// The part of a |width| x |height| page area the thumbnail shows: the top
// of a tall area (full width), the middle of a very wide one (full height),
// 16:10 either way. Empty for areas too small to show anything.
CropRect ThumbnailCrop(int width, int height);

struct ThumbnailState {
  bool enabled = true;   // Hover cards and their thumbnails are on.
  bool visible = true;   // The tab is the active tab of a shown window.
  bool loading = false;  // Its page is still loading.
  int64_t last_ms = 0;   // When its picture was taken (0: never).
};

// True if a picture should be taken now (|now_ms| on the same clock as
// |last_ms|); a picture younger than |min_age_ms| is kept.
bool ThumbnailWanted(const ThumbnailState& state, int64_t now_ms, int64_t min_age_ms);

}  // namespace veyra::tabs
