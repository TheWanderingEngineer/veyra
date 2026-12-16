// Split view pairs of one window (WS-001), CEF-free (unit tested in
// tests/unit/split_pairs_test.cc). A pair is two tabs shown side by side (or
// one above the other); the window shows a pair whenever one of its tabs is
// the active tab, the active tab being the focused pane.
//
// Invariants (kept by Normalize after every change of the tab strip):
//  - a tab is in at most one pair, never with itself;
//  - both tabs are in the strip, unpinned, in the same group (or none), and
//    next to each other: the one higher in the strip is the left (top) pane,
//    so the tab list shows the pair as one joined item and dragging one row
//    above the other swaps the panes;
//  - a pair whose tabs cannot be put back together ends (the tabs stay as
//    normal tabs).
//
// The session stores a pair per tab (schema v13, SavedTab::split_*): both
// tabs carry the pair's window-local number, the ratio and the orientation
// (ToSaved / FromSaved).
//
// Covers: WS-001

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

#include "app/core/tabs/tab_strip_model.h"

namespace veyra::tabs {

struct SplitPair {
  int first = 0;    // Left (top) pane: the higher one in the strip.
  int second = 0;   // Right (bottom) pane, right below |first| in the strip.
  int ratio = 500;  // The first slot's share in permille (window::LayoutSplit).
  bool vertical = false;  // Top / bottom instead of left / right.

  bool Has(int tab) const { return tab != 0 && (tab == first || tab == second); }
  int Other(int tab) const { return tab == first ? second : tab == second ? first : 0; }
  bool operator==(const SplitPair&) const = default;
};

class SplitPairs {
 public:
  const std::vector<SplitPair>& pairs() const { return pairs_; }
  bool empty() const { return pairs_.empty(); }

  // The pair |tab| is in (null: none). The pointer is valid until the next
  // change.
  const SplitPair* Find(int tab) const;
  int PartnerOf(int tab) const;

  // Pairs |first| (left / top) with |second|; each leaves the pair it was in.
  // False for 0 ids or a tab with itself. The strip order is not touched:
  // Normalize puts |second| right below |first|.
  bool Add(int first, int second, int ratio = 500, bool vertical = false);
  // Ends |tab|'s pair. False if it has none.
  bool Remove(int tab);
  // The other pane becomes the first (the strip order follows in Normalize:
  // the caller moves the tabs, see SwapMove).
  bool Swap(int tab);
  bool SetRatio(int tab, int ratio);
  bool SetVertical(int tab, bool vertical);

  // Restores the strip invariants after any strip change. |anchor|: the tab
  // the user just moved (0: none); when it is in a pair whose tabs were
  // pulled apart, its partner follows it (to its left side if the partner
  // was the left pane), otherwise the second tab goes back below the first.
  // Pairs with a tab that left the strip or got pinned end. Returns true if
  // the strip or the pairs changed. |ended| (may be null) gets the tabs whose
  // pair ended. |kept| (WS-002 spaces): a pair with neither tab in |strip| for
  // which it returns true stays as it is (both tabs wait in another space's
  // strip; normalized when that space shows).
  bool Normalize(TabStripModel& strip, int anchor, std::vector<int>* ended = nullptr,
                 const std::function<bool(const SplitPair&)>& kept = {});

  // Session (schema v13): the window-local pair number (1..n in strip order)
  // |tab| gets, or 0. |strips|: every strip of the window (its spaces), in a
  // fixed order, so numbers stay unique in the window.
  int SavedNumber(const TabStripModel& strip, int tab) const;
  int SavedNumber(const std::vector<const TabStripModel*>& strips, int tab) const;

  // Restores pairs from per-tab session data: |tabs| in strip order, each
  // with its saved pair number (0: none), ratio and orientation. Tabs with
  // the same number are paired (the higher one first); numbers used by one
  // tab or by more than two are ignored.
  struct SavedTab {
    int tab_id = 0;
    int number = 0;
    int ratio = 500;
    bool vertical = false;
  };
  void Restore(const std::vector<SavedTab>& tabs);

  void Clear() { pairs_.clear(); }

 private:
  SplitPair* MutableFind(int tab);
  std::vector<SplitPair> pairs_;
};

}  // namespace veyra::tabs
