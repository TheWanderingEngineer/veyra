// Was a user action behind a download (DL-010)? CEF does not say
// (CefDownloadItem has no HasUserGesture), so the downloads feature puts it
// together from what it does see. CEF-free; unit tested in
// tests/unit/downloads_risk_test.cc.
//
//   - CefDownloadHandler::CanDownload: called for every download a web page
//     starts (link, script, form), never for the ones Veyra starts itself
//     ("Save ... as", Retry). No such call: the user started it.
//   - OnBeforeBrowse of the tab (Feature::OnNavigationStarting): for a
//     download that comes from a navigation (a link, location.href, a form, a
//     redirect), Chromium's own user-gesture bit of that navigation, and
//     whether the navigation came from the browser (address bar, bookmark, a
//     link Veyra opened in a new tab), which is the user too.
//   - The page the user opened within the last minute: a "your download
//     starts in 5 seconds" page (mirror sites) is not a drive-by.
// Anything else ("<a download>" clicks, blob: downloads, a script long after
// a click) is answered by the page itself: whether the user ever interacted
// with it (navigator.userActivation.hasBeenActive, read by the feature in an
// isolated world, out of the page's reach). Only "no" from all of these is a
// drive-by.

#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::downloads {

// How long notes are remembered (and how recent "the page the user just
// opened" must be).
inline constexpr int64_t kGestureWindowMs = 60'000;

// True when a navigation with this cef_transition_type_t did not come from
// the page (address bar, bookmark, reload, back/forward, a tab Veyra opened):
// that is the user's own action.
bool IsBrowserInitiatedTransition(uint32_t transition);

class GestureTracker {
 public:
  // CanDownload for |url| (any tab).
  void NoteWebDownload(std::string url, int64_t now_ms);
  // A navigation of a tab's frame that goes ahead. |user|: user gesture or
  // browser-initiated. A redirect continues the frame's last chain.
  void NoteNavigation(int browser_id, bool main_frame, std::string url, bool user, bool is_redirect,
                      int64_t now_ms);
  // The tab's browser is gone.
  void Forget(int browser_id);

  enum class Answer {
    kUser,       // A user action is behind it: never a drive-by.
    kAskPage,    // Not known here: ask the page whether the user interacted with it.
  };
  Answer Lookup(int browser_id, std::string_view original_url, std::string_view url, int64_t now_ms) const;

  size_t SizeForTest() const;

 private:
  struct Chain {
    std::vector<std::string> urls;
    bool user = false;
    bool main_frame = false;
    int64_t start_ms = 0;
  };
  void Expire(int64_t now_ms);

  std::deque<std::pair<std::string, int64_t>> web_downloads_;
  std::map<int, std::deque<Chain>> chains_;  // Per browser, oldest first.
};

}  // namespace veyra::downloads
