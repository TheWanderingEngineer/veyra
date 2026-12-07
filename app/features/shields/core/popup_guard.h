// Pop-up guard (SEC-023): which new tabs a page may open. Pure C++ (no CEF):
// unit tested in tests/unit/shields_popup_guard_test.cc.
//
// Ad-heavy sites (streaming, "free movie" pages) open ad tabs on the user's
// clicks: a click anywhere calls window.open, an invisible full-page overlay
// (a link or an iframe) catches the first click, a target=_blank link gets a
// new href on mousedown, the page opens a tab and then sends itself to an ad
// (tab-under), or opens one tab per click. Chromium's own blocker only stops
// pop-ups without a user gesture, and every one of these has one.
//
// Veyra always cancels the native pop-up and opens an allowed one as a tab of
// its own (VeyraWindow::OnBeforePopup), so the guard decides there, in the
// browser, with:
//   - what the user really pressed: the Shields content agent (rust/js/
//     agent.js, every http(s) frame, window capture listeners registered
//     before any page script) reports each trusted press and click with the
//     element it hit: a link (and its href at press and at click time), a
//     button-like control, plain page content, or an invisible overlay
//     (which it also defuses: the click never reaches the page and the
//     overlay stops taking clicks);
//   - what the page called: the agent's window.open / a.click() watch
//     reports the URL and whether the call came from a listener on window,
//     document, <html> or <body> (a "click anywhere" handler);
//   - the lists: $popup rules (filter_lists.h SplitPopupRules) and
//     $document/$all rules (ShieldsService::CheckPopup).
// Decide() below is the whole policy; the agent's reports are only hints
// from the page's renderer (a page can hide from them, e.g. by calling
// window.open of a fresh about:blank iframe): without a matching report the
// stricter answer is taken.
//
// Tab-unders: right after a page opened (or tried to open) a tab, a
// navigation of the page itself to another site that is not the link the
// user clicked is cancelled (IsTabUnder; the request handler checks it on the
// IO thread).

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::shields {

// A press/click counts for pop-ups opened this long after it (Chromium's
// transient user activation also lasts 5 s).
inline constexpr int64_t kPopupClickWindowMs = 5000;
// A cross-site navigation of the opener this soon after a pop-up is a
// tab-under.
inline constexpr int64_t kTabUnderWindowMs = 1500;

enum class ClickKind {
  kNone,
  kLink,     // An <a href> / <area href> (not an overlay).
  kControl,  // A button, form control, label, summary, [role=button]... or
             // an element the page styles as clickable (cursor: pointer).
  kPlain,    // Page content (text, a picture, a video area...).
  kOverlay,  // An invisible element covering much of the page.
};
ClickKind ParseClickKind(std::string_view name);
std::string_view ClickKindName(ClickKind kind);

struct ClickReport {
  int64_t time = 0;        // Browser clock (ms) when the report arrived.
  double seq = 0;          // The agent's press counter in that frame.
  std::string frame_id;
  std::string frame_url;
  bool main_frame = false;
  ClickKind kind = ClickKind::kNone;
  std::string href;        // The link's URL at click time ("" if none).
  std::string href_press;  // ... at press time ("" if none or unknown).
  bool new_tab = false;    // target=_blank, or a modifier / middle button.
  int opened = 0;          // Tabs allowed for this click so far.
};

struct OpenReport {
  int64_t time = 0;
  std::string frame_id;
  std::string url;         // Absolute.
  bool delegated = false;  // Called from a window/document/html/body listener.
};

struct PopupRequest {
  std::string url;         // What the page wants to open.
  std::string top_url;     // The opener tab's page.
  std::string frame_url;   // The frame that opened it.
  std::string frame_id;
  bool main_frame = true;
  bool user_gesture = true;
  bool list_match = false;  // ShieldsService::CheckPopup.
  int64_t now = 0;
};

struct PopupVerdict {
  bool block = false;
  std::string_view reason;   // For logs, tests and the panel ("list", "overlay", ...).
  std::string open_instead;  // A swapped link: the link the user clicked.
};

// The state of one tab.
class PopupGuard {
 public:
  // A press or click report. A report with the frame and press counter of
  // the current click updates it (the href at click time); any other starts
  // a new click.
  void NoteClick(ClickReport click);
  void NoteOpen(OpenReport open);
  // The decision for one new tab; an allowed one counts against the click.
  PopupVerdict Decide(const PopupRequest& request);
  // The current click if it is at most kPopupClickWindowMs old.
  const ClickReport* RecentClick(int64_t now) const;

 private:
  ClickReport click_;
  std::vector<OpenReport> opens_;  // The last few, oldest first.
};

// Sign-in, payment and share pages that sites open from their own buttons (Google,
// Microsoft, Apple, Facebook, GitHub, X, PayPal, Stripe...): never treated
// as an ad because of where the page's click handler sits.
bool IsKnownSignInOrPayment(std::string_view url);

// Whether a navigation of a tab's top frame to |nav_url| (from |page_url|) is
// a tab-under: a page-initiated (link-transition) navigation to another site
// until |guard_until| (ms), not to the link the user clicked.
bool IsTabUnder(std::string_view nav_url, std::string_view page_url, std::string_view clicked_href,
                int64_t guard_until, int64_t now, bool link_transition);

// The clock of every time above (steady, ms; UI and IO thread alike).
int64_t PopupClockMs();

// Same site for pop-up purposes: link_open::IsSameSite, with blob: URLs
// taken as their origin's.
bool PopupSameSite(std::string_view a, std::string_view b);

}  // namespace veyra::shields
