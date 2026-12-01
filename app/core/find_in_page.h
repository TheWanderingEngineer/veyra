// Find in page for Alloy-style tabs (PG-002; macOS, where Chromium's find bar
// does not exist for Alloy tabs, KNOWN_GAPS #14): the CEF-free rules of the
// find bar (app/core/find_bar.h) and its window (app/core/
// veyra_window_find.cc), unit tested in tests/unit/find_in_page_test.cc.
//
// Like Chrome, every tab has its own find state: the text in the field, whether
// its bar is open, and the results of the search running in its page. Closing
// the bar keeps the text (it is shown, selected, when the bar opens again);
// a new page in the tab keeps the bar open and the text but clears the
// results (Chrome's FindBarController on navigation); closing the tab drops
// it all. Nothing is stored on disk (private windows included).
//
// Covers: PG-002

#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>

#include "app/core/window_layout.h"

namespace veyra::find_in_page {

// The bar's size and place in the page area (DIP): at the top right, clear of
// a page's scroll bar, like Chrome's.
inline constexpr int kBarWidthDip = 360;
inline constexpr int kBarHeightDip = 44;
inline constexpr int kBarMinWidthDip = 200;  // Narrower page areas get no bar.
inline constexpr int kBarTopDip = 8;
inline constexpr int kBarRightDip = 18;
inline constexpr int kBarLeftDip = 18;  // When it moves away from the match.
// Longest search text (bytes of UTF-8); longer text is cut.
inline constexpr size_t kMaxTextBytes = 1000;

struct TabFind {
  std::string text;      // The field's text; kept while the bar is closed.
  bool open = false;     // The tab's bar is open.
  std::string searched;  // Text of the search running in the page ("": none).
  int count = -1;        // Matches of |searched| (-1: not known yet).
  int ordinal = 0;       // The active match, 1-based (0: none).
  int last_id = 0;       // Highest result identifier seen (older ones are stale).
  window::Rect match;    // The active match in the page (DIP; empty: unknown).
};

// The find states of one window's tabs, by tab id.
class Session {
 public:
  TabFind* Get(int tab_id);
  const TabFind* Get(int tab_id) const;
  TabFind& Ensure(int tab_id);
  void Erase(int tab_id);
  size_t size() const { return tabs_.size(); }

 private:
  std::map<int, TabFind> tabs_;
};

// |text| cut to kMaxTextBytes (never inside a UTF-8 sequence), with control
// characters (line breaks, tabs) turned into spaces.
std::string CleanText(std::string_view text);

// The text a bar opening over a selection starts with: the selection's first
// line, trimmed and cleaned; empty if there is none (the tab's last text is
// shown then).
std::string PrefillFromSelection(std::string_view selection);

// The field's text changed (typing). The results of the old text are gone;
// true if the page must search for the new text (a new search), false if it
// is empty (the page stops finding and clears its highlights).
bool SetText(TabFind& f, std::string_view text);

// A search to send to the page (CefBrowserHost::Find). Chromium itself tells
// a new search (other text, or after a stop) from a step within the running
// one, like Chrome's find bar: a step moves to the next / previous match, a
// new search lands on the first match from the current one (or from the
// page's selection), so typing keeps the match in place while it still fits.
struct Request {
  std::string text;
  bool forward = true;
};
// What Enter, Shift+Enter, Cmd+G, Cmd+Shift+G and the arrow buttons do:
// step to the next / previous match of the running search, or start one for
// the field's text (a new page, a reopened bar). None while it is empty.
std::optional<Request> StepRequest(const TabFind& f, bool forward);

// A search for |text| was sent to the page.
void NoteSearch(TabFind& f, std::string_view text);

// A result from the page (CefFindHandler::OnFindResult). Ignored (false)
// without a running search and for an identifier older than the newest seen.
bool ApplyResult(TabFind& f, int identifier, int count, int ordinal, const window::Rect& match);

// The page's search ended (the bar closed, a new page loaded): no results
// until the next search; the text stays.
void ResetResults(TabFind& f);

// The match counter: "3/12", "0/0" when nothing matches, "" while there is no
// text or no result yet.
std::string CounterText(const TabFind& f);
// The counter shows the warning tint: a search found nothing.
bool CounterWarns(const TabFind& f);

// Where the bar goes (client pixels) in the page area |area_px| at |scale|:
// the top right; at the top left when |match_px| (the active match, client
// pixels; may be empty) is under it there and not there. Empty if the area is
// too small for a bar.
window::Rect BarBounds(const window::Rect& area_px, float scale, const window::Rect& match_px);

}  // namespace veyra::find_in_page
