// What a plain click on a link does (TAB-015): open it in a new tab next to the
// current one and switch there (the default), keep it in the same tab, or open
// only links to other sites in a new tab. Per profile, pref "tabs.linkClick"
// (app/features/settings/core/settings_schema.h, synced with the profile's other
// settings).
//
// How a click is recognized. Chromium tells the browser about a navigation
// (VeyraWindow::OnBeforeBrowse: transition type, user gesture, redirect) but
// not whether it came from a link: a script that sets location.href within a
// few seconds after any click also has a "user gesture". So the page reports
// the click itself: a watch in the top frame's main world (app/core/
// link_click_renderer.cc; native listeners, invisible to the page) sends the
// URL of a link the user presses with a plain, trusted left button (or Enter)
// when the link would navigate this tab (no target, _self, _top, _parent; no
// download attribute), at the press, so the report is in the browser before
// the navigation starts. The browser takes over a navigation only when it is
// exactly such a click (Decide below); everything else keeps Chromium's
// behaviour:
//   - Ctrl/Shift/Alt/Cmd clicks and middle clicks already open new tabs or
//     windows (OnOpenURLFromTab), target=_blank links too (OnBeforePopup);
//   - form submits, reloads, back/forward, redirects (server, JavaScript, meta
//     refresh), address-bar / bookmark / Veyra-initiated loads, navigations
//     from script (no reported click), iframes, POST requests;
//   - links on Veyra's own pages (veyra://) and on non-web pages, links to
//     anything but http(s) (javascript:, mailto: and other protocols);
//   - links to the same document (#fragment; those normally never reach the
//     browser) and, with "other sites", links within the same site
//     (registrable domain of the Public Suffix List; the exact host for IP
//     addresses and single-label hosts such as localhost).
//
// The new tab gets the URL only (no Referer, no window.opener, like
// rel=noopener noreferrer); the original tab stays as it was. A tab opened
// this way that ends without showing a page (a download, a 204 response) is
// closed again and the original tab comes back.
//
// Pure C++ (no CEF): unit tested in tests/unit/link_open_rules_test.cc.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace veyra::link_open {

enum class Mode { kNewTab, kSameTab, kOtherSites };

// The pref values (settings::kLinkClickModes): "new-tab" (default),
// "same-tab", "other-sites". Anything else is kNewTab.
Mode ParseMode(std::string_view name);
std::string_view ModeName(Mode mode);

// Renderer -> browser: a plain click on a link in the top frame (one string
// argument, the link's absolute URL).
inline constexpr char kLinkClickMessage[] = "veyra.linkclick";
// Longer URLs are not reported (such links stay in the tab).
inline constexpr size_t kMaxReportedUrlLength = 8192;
// A reported click counts for a navigation that starts within this time.
inline constexpr int64_t kClickWindowMs = 3000;
// The same URL opened again from the same tab within this time (a double
// click) does not open a second tab.
inline constexpr int64_t kRepeatWindowMs = 1000;
// Reports kept per tab (the watch may report a link twice when the page
// changes its href while the click runs).
inline constexpr size_t kMaxRecentClicks = 4;

// ------------------------------------------------------------ renderer side

// A click event as the watch sees it.
struct Click {
  bool trusted = false;      // Event.isTrusted (not dispatched by the page).
  int button = 0;            // MouseEvent.button (0 = main button).
  bool ctrl = false, shift = false, alt = false, meta = false;
  bool main_frame = false;   // The click is in the tab's top frame.
  std::string href;          // The link's absolute URL ("" if none).
  std::string target;        // Its target attribute.
  bool download = false;     // It has a download attribute.
};

// Whether the watch reports |click| to the browser.
bool ShouldReport(const Click& click);

// ------------------------------------------------------------- browser side

// The clicks a tab's top frame reported: (URL, time in ms), oldest first.
using RecentClicks = std::vector<std::pair<std::string, int64_t>>;

// Adds a report; drops old and surplus ones.
void NoteClick(RecentClicks& clicks, std::string url, int64_t now_ms);

// True if a report for |url| (fragment ignored) is at most kClickWindowMs
// old. Removes the matching report when |consume|.
bool MatchClick(RecentClicks& clicks, std::string_view url, int64_t now_ms, bool consume);

// A navigation of a tab, as OnBeforeBrowse sees it.
struct Navigation {
  std::string url;          // Where it goes.
  std::string source_url;   // The frame's current document.
  std::string method;       // "GET" / "POST".
  bool main_frame = false;
  bool user_gesture = false;
  bool is_redirect = false;
  unsigned transition = 0;  // cef_transition_type_t bits.
  bool clicked = false;     // MatchClick: the page reported a click on |url|.
};

enum class Decision { kKeep, kNewTab };

struct Result {
  Decision decision = Decision::kKeep;
  std::string_view reason;  // For logs and tests ("new-tab", "same-tab", ...).
};

Result Decide(Mode mode, const Navigation& nav);

// --------------------------------------------------------------- helpers

// http: or https: (case-insensitive scheme).
bool IsWebUrl(std::string_view url);
// |url| without its "#..." part.
std::string_view WithoutFragment(std::string_view url);
// The lowercase host of an http(s) URL, without user info, port and IPv6
// brackets; "" if there is none.
std::string HostOf(std::string_view url);
// Same site: the same registrable domain (Public Suffix List with its
// private section, as Chromium's sites); for IP addresses and hosts without
// one (localhost) the same host. The scheme and port do not matter.
bool IsSameSite(std::string_view a, std::string_view b);
// A second open of the same URL (fragment ignored) from the same tab within
// kRepeatWindowMs.
bool IsRepeatOpen(std::string_view last_url, int64_t last_ms, std::string_view url, int64_t now_ms);

}  // namespace veyra::link_open
