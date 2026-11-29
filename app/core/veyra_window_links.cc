// Plain link clicks (TAB-015): by default a link the user clicks opens in a
// new tab right after the current one, and that tab becomes the active one;
// Settings -> Appearance -> "When you click a link" (pref tabs.linkClick)
// also offers "Open in the same tab" and "New tab only for other sites".
//
// How it works (rules and their reasons: app/core/link_open_rules.h):
//   - the top frame's renderer watch (app/core/link_click_renderer.cc) reports
//     every plain, trusted click on a link that would navigate the tab
//     (link_open::kLinkClickMessage, OnLinkClickReport);
//   - OnBeforeBrowse (Chromium's navigation throttle, called for every
//     navigation in Chrome-style and Alloy tabs alike, before any request is
//     sent) asks MaybeOpenLinkInNewTab: a navigation that is exactly such a
//     click (link transition, user gesture, GET, no redirect, http(s) from an
//     http(s) page, the reported URL) is cancelled and the URL opens in a new
//     tab (OpenLinkTab, posted: no browser is created inside the throttle).
//     The new tab loads the URL without Referer or opener, the original tab
//     stays as it was, a POST is never turned into a GET;
//   - a link tab that stops loading without showing a page (the link was a
//     download, or a 204 response) is closed again and its opener comes back
//     (NoteLinkTabLoading / CloseEmptyLinkTab), like Chrome does for downloads
//     opened in a new tab;
//   - closing a link tab while it is still the active tab returns to the tab
//     it was opened from, unless the user switched tabs in between
//     (LinkCloseSuccessor), like Chrome.
// Private windows follow the profile's setting (their tabs open in the same
// private window, in its in-memory context).

#include <chrono>

#include "app/core/profile_hub.h"
#include "app/core/veyra_window.h"
#include "app/features/settings/core/settings_schema.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {
namespace {

int64_t SteadyNowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// A link tab that stopped loading without a page waits this long for a late
// load start before it is closed.
constexpr int64_t kEmptyLinkTabGraceMs = 400;
// Test log entries kept (--veyra-linkopen-test).
constexpr size_t kMaxTestLog = 200;

}  // namespace

void VeyraWindow::OnLinkClickReport(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                                    CefRefPtr<CefProcessMessage> message) {
  if (!frame || !frame->IsMain() || IsUiBrowser(browser)) return;
  Tab* tab = FindTabByBrowser(browser);
  if (!tab || tab->closing) return;
  CefRefPtr<CefListValue> args = message->GetArgumentList();
  if (!args || args->GetSize() != 1 || args->GetType(0) != VTYPE_STRING) return;
  link_open::NoteClick(tab->link_clicks, args->GetString(0).ToString(), SteadyNowMs());
}

bool VeyraWindow::MaybeOpenLinkInNewTab(Tab* tab, CefRefPtr<CefFrame> frame, CefRefPtr<CefRequest> request,
                                        bool user_gesture, bool is_redirect) {
  if (!tab || tab->closing || closing_ || !frame || !request) return false;
  link_open::Navigation nav;
  nav.url = request->GetURL().ToString();
  nav.source_url = frame->GetURL().ToString();
  nav.method = request->GetMethod().ToString();
  nav.main_frame = frame->IsMain();
  nav.user_gesture = user_gesture;
  nav.is_redirect = is_redirect;
  nav.transition = static_cast<unsigned>(request->GetTransitionType());
  const int64_t now = SteadyNowMs();
  nav.clicked = link_open::MatchClick(tab->link_clicks, nav.url, now, /*consume=*/false);
  const link_open::Mode mode = link_open::ParseMode(profile_->prefs().GetString(settings::kLinkClickKey));
  const link_open::Result result = link_open::Decide(mode, nav);
  const bool open = result.decision == link_open::Decision::kNewTab;
  // A double click on the link: the second navigation does not open a
  // second tab (and does not navigate this one either).
  const bool repeat =
      open && link_open::IsRepeatOpen(tab->last_link_open_url, tab->last_link_open_ms, nav.url, now);
  if (link_test_log_.size() < kMaxTestLog) {
    link_test_log_.push_back(std::string(repeat ? "repeat" : result.reason) + "|" + nav.url);
  }
  if (!open) return false;
  link_open::MatchClick(tab->link_clicks, nav.url, now, /*consume=*/true);
  if (repeat) return true;
  tab->last_link_open_url = nav.url;
  tab->last_link_open_ms = now;
  CefPostTask(TID_UI, base::BindOnce(&VeyraWindow::OpenLinkTab, CefRefPtr<VeyraWindow>(this), tab->id,
                                     nav.url));
  return true;  // Cancels the navigation in this tab.
}

void VeyraWindow::OpenLinkTab(int opener_id, const std::string& url) {
  if (closing_) return;
  const Tab* opener = FindTabById(opener_id);
  const bool has_opener = opener && !opener->closing && strip_.Contains(opener_id);
  NewTabOptions options;
  options.activate = true;
  // Right after the opener, in its group (after the pinned tabs for a pinned
  // opener); -1 (the end) if the opener went away meanwhile.
  if (has_opener) options.index = strip_.IndexBelow(opener_id, &options.group);
  const int id = InsertNewTab(url, options);
  Tab* tab = FindTabById(id);
  if (!tab) return;
  tab->link_opener = has_opener ? opener_id : 0;
  tab->link_pending = true;
  link_return_tab_ = has_opener ? id : 0;
  link_return_opener_ = tab->link_opener;
}

void VeyraWindow::NoteLinkTabLoadStart(Tab* tab, const std::string& frame_url) {
  // The initial empty document of a new browser is not the page.
  if (tab->link_pending && !frame_url.empty() && frame_url != "about:blank") tab->link_pending = false;
}

void VeyraWindow::NoteLinkTabLoading(Tab* tab, bool is_loading) {
  if (!tab->link_pending) return;
  if (is_loading) {
    tab->link_saw_loading = true;
    return;
  }
  if (!tab->link_saw_loading || !tab->error_page_allowed.empty()) return;
  CefPostDelayedTask(TID_UI,
                     base::BindOnce(&VeyraWindow::CloseEmptyLinkTab, CefRefPtr<VeyraWindow>(this), tab->id),
                     kEmptyLinkTabGraceMs);
}

void VeyraWindow::CloseEmptyLinkTab(int tab_id) {
  Tab* tab = FindTabById(tab_id);
  if (closing_ || !tab || tab->closing || !tab->link_pending || tab->loading || !tab->error_page_allowed.empty()) {
    return;
  }
  // Only while the opener is there to come back to (never the window's last tab).
  const Tab* opener = FindTabById(tab->link_opener);
  if (!opener || opener->closing) return;
  tab->link_pending = false;
  if (tab_id == active_tab_id_) {
    link_return_tab_ = tab_id;
    link_return_opener_ = opener->id;
  }
  ++link_test_empty_closed_;
  VLOG(1) << "Link tab " << tab_id << " showed no page (download?): closed";
  CloseTab(tab_id);
}

int VeyraWindow::LinkCloseSuccessor(int closing_id) {
  if (closing_id == 0 || closing_id != link_return_tab_ || link_return_opener_ == 0) return 0;
  const Tab* opener = FindTabById(link_return_opener_);
  return opener && !opener->closing ? opener->id : 0;
}

void VeyraWindow::NoteLinkActivation(int id) {
  if (id == link_return_tab_) return;
  link_return_tab_ = 0;
  link_return_opener_ = 0;
}

}  // namespace veyra
