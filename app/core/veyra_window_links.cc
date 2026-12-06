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
//   - the report can reach the browser after the navigation started even
//     though the renderer sent it first (separate IPC channels; navigation
//     tasks run first). A navigation that qualifies except for the report
//     therefore goes on, but its network request (GetResourceRequestHandler,
//     IO thread, after OnBeforeBrowse) waits up to kLinkCheckWaitMs for it
//     (TakeLinkCheck / ResolveLinkCheck): with the report it is cancelled and
//     opens in a new tab like above, without it it continues unchanged (a
//     script navigation after a click is only delayed that much);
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
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "app/core/profile_hub.h"
#include "app/core/veyra_window.h"
#include "app/features/settings/core/settings_schema.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/wrapper/cef_closure_task.h"
#include "veyra_build_config.h"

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
// How long a qualifying link navigation without the page's report waits for
// it (the request is held, then continues unchanged).
constexpr int64_t kLinkCheckWaitMs = 150;
constexpr int64_t kLinkCheckPollMs = 5;
// A held check older than this is stale (its request never came).
constexpr int64_t kLinkCheckMaxAgeMs = 2000;

// Link navigations waiting for the page's report, by browser id. Written on
// the UI thread (OnBeforeBrowse), taken on the IO thread
// (GetResourceRequestHandler); process-wide because a tab moved to another
// window keeps its first window as CEF client.
struct LinkCheck {
  std::string url;
  int tab_id = 0;
  int64_t ms = 0;
};
std::mutex& LinkChecksMutex() {
  static std::mutex mutex;
  return mutex;
}
std::map<int, LinkCheck>& LinkChecks() {
  static std::map<int, LinkCheck> checks;
  return checks;
}

// The last handler of a held link navigation's request: after every
// feature's handler (Shields, privacy) ran, it holds the request until
// VeyraWindow::ResolveLinkCheck decides.
class LinkCheckHandler : public CefResourceRequestHandler {
 public:
  LinkCheckHandler(int tab_id, std::string url) : tab_id_(tab_id), url_(std::move(url)) {}
  ReturnValue OnBeforeResourceLoad(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                                   CefRefPtr<CefRequest> request, CefRefPtr<CefCallback> callback) override {
    if (used_) return RV_CONTINUE;  // Only the navigation's first request.
    used_ = true;
    CefPostTask(TID_UI, base::BindOnce(&VeyraWindow::ResolveLinkCheck, tab_id_, url_, callback, SteadyNowMs()));
    return RV_CONTINUE_ASYNC;
  }

 private:
  const int tab_id_;
  const std::string url_;
  bool used_ = false;
  IMPLEMENT_REFCOUNTING(LinkCheckHandler);
};

#if VEYRA_TEST_HOOKS
// Test log entries kept (--veyra-linkopen-test).
constexpr size_t kMaxTestLog = 200;
#endif

}  // namespace

void VeyraWindow::OnLinkClickReport(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                                    CefRefPtr<CefProcessMessage> message) {
  if (!frame || !frame->IsMain() || IsUiBrowser(browser)) return;
  Tab* tab = FindTabByBrowser(browser);
  if (!tab || tab->closing) return;
  CefRefPtr<CefListValue> args = message->GetArgumentList();
  if (!args || args->GetSize() != 1 || args->GetType(0) != VTYPE_STRING) return;
  link_open::NoteClick(tab->link_clicks, args->GetString(0).ToString(), SteadyNowMs());
#if VEYRA_TEST_HOOKS
  if (link_test_log_.size() < kMaxTestLog) link_test_log_.push_back("report|" + args->GetString(0).ToString());
#endif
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
  const bool clicked = link_open::MatchClick(tab->link_clicks, nav.url, now, /*consume=*/false);
  // Decided as if the page had reported the click; without the report (yet)
  // a navigation that would open a new tab is held at its request instead.
  nav.clicked = true;
  const link_open::Mode mode = link_open::ParseMode(profile_->prefs().GetString(settings::kLinkClickKey));
  const link_open::Result result = link_open::Decide(mode, nav);
  if (!clicked && result.decision == link_open::Decision::kNewTab) {
    if (CefRefPtr<CefBrowser> browser = tab->browser) {
      std::lock_guard<std::mutex> lock(LinkChecksMutex());
      LinkChecks()[browser->GetIdentifier()] = {nav.url, tab->id, now};
    }
#if VEYRA_TEST_HOOKS
    if (link_test_log_.size() < kMaxTestLog) link_test_log_.push_back("hold|" + nav.url);
#endif
    return false;
  }
  const bool open = result.decision == link_open::Decision::kNewTab;
  // A double click on the link: the second navigation does not open a
  // second tab (and does not navigate this one either).
  const bool repeat =
      open && link_open::IsRepeatOpen(tab->last_link_open_url, tab->last_link_open_ms, nav.url, now);
#if VEYRA_TEST_HOOKS
  if (link_test_log_.size() < kMaxTestLog) {
    link_test_log_.push_back(std::string(repeat ? "repeat" : result.reason) + "|" + nav.url);
  }
#endif
  if (!open) return false;
  link_open::MatchClick(tab->link_clicks, nav.url, now, /*consume=*/true);
  if (repeat) return true;
  tab->last_link_open_url = nav.url;
  tab->last_link_open_ms = now;
  CefPostTask(TID_UI, base::BindOnce(&VeyraWindow::OpenLinkTab, CefRefPtr<VeyraWindow>(this), tab->id,
                                     nav.url));
  return true;  // Cancels the navigation in this tab.
}

// static (IO thread)
CefRefPtr<CefResourceRequestHandler> VeyraWindow::TakeLinkCheck(CefRefPtr<CefBrowser> browser,
                                                               CefRefPtr<CefRequest> request,
                                                               CefRefPtr<CefResourceRequestHandler> chain) {
  if (!browser || !request) return nullptr;
  LinkCheck check;
  {
    std::lock_guard<std::mutex> lock(LinkChecksMutex());
    auto& checks = LinkChecks();
    auto it = checks.find(browser->GetIdentifier());
    if (it == checks.end()) return nullptr;
    check = it->second;
    if (check.url != request->GetURL().ToString()) return nullptr;
    checks.erase(it);
  }
  if (SteadyNowMs() - check.ms > kLinkCheckMaxAgeMs) return nullptr;
  std::vector<CefRefPtr<CefResourceRequestHandler>> handlers = {chain,
                                                                new LinkCheckHandler(check.tab_id, check.url)};
  return CombineResourceRequestHandlers(std::move(handlers));
}

// static
void VeyraWindow::ResolveLinkCheck(int tab_id, std::string url, CefRefPtr<CefCallback> callback,
                                   int64_t started_ms) {
  VeyraWindow* window = nullptr;
  for (VeyraWindow* w : LiveWindows()) {
    if (w->FindTabById(tab_id)) window = w;
  }
  Tab* tab = window ? window->FindTabById(tab_id) : nullptr;
  if (!tab || tab->closing || window->closing_) {
    callback->Continue();
    return;
  }
  const int64_t now = SteadyNowMs();
  if (link_open::MatchClick(tab->link_clicks, url, now, /*consume=*/true)) {
    // The click it was: like MaybeOpenLinkInNewTab, a new tab (once).
    const bool repeat = link_open::IsRepeatOpen(tab->last_link_open_url, tab->last_link_open_ms, url, now);
#if VEYRA_TEST_HOOKS
    if (window->link_test_log_.size() < kMaxTestLog) {
      window->link_test_log_.push_back(std::string(repeat ? "repeat" : "held-new-tab") + "|" + url);
    }
#endif
    callback->Cancel();
    if (repeat) return;
    tab->last_link_open_url = url;
    tab->last_link_open_ms = now;
    window->OpenLinkTab(tab_id, url);
    return;
  }
  if (now - started_ms < kLinkCheckWaitMs) {
    CefPostDelayedTask(TID_UI, base::BindOnce(&VeyraWindow::ResolveLinkCheck, tab_id, url, callback, started_ms),
                       kLinkCheckPollMs);
    return;
  }
#if VEYRA_TEST_HOOKS
  if (window->link_test_log_.size() < kMaxTestLog) window->link_test_log_.push_back("held-continue|" + url);
#endif
  callback->Continue();  // No click: the navigation goes on in this tab.
}

void VeyraWindow::OpenLinkTab(int opener_id, const std::string& url) {
  if (closing_) return;
  const Tab* opener = FindTabById(opener_id);
  const bool has_opener = opener && !opener->closing && strip_.Contains(opener_id);
  // Right after the opener (and the background tabs opened from it just
  // before), in its group; at the end if the opener went away meanwhile.
  const int id = OpenChildTab(has_opener ? opener_id : 0, url, /*activate=*/true);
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
#if VEYRA_TEST_HOOKS
  ++link_test_empty_closed_;
#endif
  VLOG(1) << "Link tab " << tab_id << " showed no page (download?): closed";
  CloseTab(tab_id);
}

int VeyraWindow::LinkCloseSuccessor(int closing_id) {
  if (closing_id == 0 || closing_id != link_return_tab_ || link_return_opener_ == 0) return 0;
  const Tab* opener = FindTabById(link_return_opener_);
  return opener && !opener->closing ? opener->id : 0;
}

VeyraWindow::NewTabOptions VeyraWindow::ChildTabOptions(int opener_id) const {
  NewTabOptions options;  // At the end without an opener.
  if (opener_id == 0 || !strip_.Contains(opener_id)) return options;
  options.index = strip_.IndexBelow(opener_id, &options.group);
  // After the background tabs this page opened just before (still below it).
  if (child_run_opener_ == opener_id) {
    const int last = strip_.IndexOf(child_run_last_);
    const tabs::TabEntry* entry = strip_.Find(child_run_last_);
    if (last >= options.index && entry && !entry->pinned) {
      options.index = last + 1;
      options.group = entry->group;
    }
  }
  return options;
}

int VeyraWindow::OpenChildTab(int opener_id, const std::string& url, bool activate) {
  NewTabOptions options = ChildTabOptions(opener_id);
  options.activate = activate;
  options.check_duplicate = activate;  // TAB-012: a page opened in front.
  const int id = InsertNewTab(url, options);
  const bool run = id && !activate && opener_id != 0 && strip_.Contains(opener_id);
  child_run_opener_ = run ? opener_id : 0;
  child_run_last_ = run ? id : 0;
  return id;
}

void VeyraWindow::NoteLinkActivation(int id) {
  if (id != child_run_opener_) {
    child_run_opener_ = 0;
    child_run_last_ = 0;
  }
  if (id == link_return_tab_) return;
  link_return_tab_ = 0;
  link_return_opener_ = 0;
}

}  // namespace veyra
