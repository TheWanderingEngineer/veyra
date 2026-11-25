// The Back / Forward history menus (PG-001: right-click or press and hold on
// the sidebar's Back or Forward button). CEF-free (unit tested in
// tests/unit/nav_history_test.cc); the window code reads a tab's navigation
// entries and jumps through the DevTools protocol
// (app/core/veyra_window_page.cc).
//
// Covers: PG-001

#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace veyra::tabs {

// One entry of a tab's session history, oldest first.
struct NavEntry {
  std::string url;
  std::string title;
};

// One step of a menu: how far from the current entry (-1 = one back, +2 =
// two forward) and what is there.
struct NavStep {
  int offset = 0;
  std::string url;
  std::string title;
};

// Like Chrome's menus.
constexpr size_t kNavMenuMaxSteps = 15;
// A jump further than this is not a menu choice.
constexpr int kNavMaxOffset = 1000;
// URLs in the menu are cut to this length (a data: URL can be megabytes); a
// jump compares entries by the same cut URL.
constexpr size_t kNavMaxUrl = 8192;

// The entries in one direction from |current| (an index into |entries|),
// nearest first, at most |limit|. Empty if |current| is out of range.
std::vector<NavStep> NavSteps(const std::vector<NavEntry>& entries, int current, bool forward,
                              size_t limit = kNavMenuMaxSteps);

// Where a menu choice made from an earlier list goes now: the entry at
// |current| + |offset| if it still shows |url|; otherwise (the history moved
// on since the menu opened) the entry showing |url| nearest to that position
// in the same direction; nullopt if there is none, if |offset| is 0 or out of
// range, or if |url| is empty.
std::optional<int> ResolveNavJump(const std::vector<NavEntry>& entries, int current, int offset,
                                  const std::string& url);

}  // namespace veyra::tabs
