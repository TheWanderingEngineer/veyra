// Themed error pages (UI-040) and the crashed-tab page for VeyraWindow.
//
// Mechanism (Chrome style): a failed main-frame navigation commits Chromium's
// own error page for the failed URL (OnLoadError, then OnLoadEnd). Veyra then
// runs location.replace("veyra://error/?...") in that error page, so the
// history entry is *replaced*: Back/Forward skip the failure, the address bar
// keeps the failed URL (ErrorPageDisplayUrl), and Reload/Retry runs
// location.replace(<failed URL>) in the error page, which again replaces the
// entry. If the replace did not happen (no error document to script), the
// error page is loaded as a normal navigation after a short delay instead.
//
// Only the one veyra://error URL created for a failure (random nonce) may be
// loaded, once, in that tab; back/forward to such entries is allowed too.
// Web content can never reach veyra://error (SEC-006). Certificate errors,
// interstitials and ERR_ABORTED are left to Chromium (ShouldShowErrorPage).
// The debug log never names URLs (private windows).

#include <random>

#include "app/core/error_pages.h"
#include "app/core/internal_pages.h"
#include "app/core/veyra_window.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"

namespace veyra {
namespace {

// How long Chromium's error page may take before Veyra loads its own page as
// a plain navigation instead of replacing the entry.
constexpr int kErrorPageFallbackMs = 2500;

std::string RandomNonce() {
  static constexpr char kHex[] = "0123456789abcdef";
  std::random_device rd;
  std::string out;
  for (int i = 0; i < 32; ++i) out.push_back(kHex[rd() & 0xF]);
  return out;
}

std::string_view TerminationStatusName(cef_termination_status_t status) {
  switch (status) {
    case TS_ABNORMAL_TERMINATION: return "ABNORMAL_TERMINATION";
    case TS_PROCESS_WAS_KILLED: return "PROCESS_WAS_KILLED";
    case TS_PROCESS_CRASHED: return "PROCESS_CRASHED";
    case TS_PROCESS_OOM: return "PROCESS_OOM";
    default: return "RENDERER_TERMINATED";
  }
}

std::string ReplaceScript(const std::string& url) {
  return "location.replace(" + JsStringLiteral(url) + ");";
}

class EntryCounter : public CefNavigationEntryVisitor {
 public:
  bool Visit(CefRefPtr<CefNavigationEntry> entry, bool current, int index,
             int total) override {
    count_ = total;
    return false;
  }
  int count() const { return count_; }

 private:
  int count_ = -1;
  IMPLEMENT_REFCOUNTING(EntryCounter);
};

}  // namespace

// static
bool VeyraWindow::ShowsErrorPage(CefRefPtr<CefBrowser> browser) {
  CefRefPtr<CefFrame> main = browser ? browser->GetMainFrame() : nullptr;
  return main && IsErrorPageUrl(main->GetURL().ToString());
}

void VeyraWindow::OnLoadEnd(CefRefPtr<CefBrowser> browser,
                            CefRefPtr<CefFrame> frame,
                            int httpStatusCode) {
  if (VeyraWindow* owner = MovedTabOwner(browser)) {
    return owner->OnLoadEnd(browser, frame, httpStatusCode);
  }
  if (!frame->IsMain()) return;
  Tab* tab = FindTabByBrowser(browser);
  if (!tab) return;
  tab->main_frame_loaded = true;
  if (tab->restore_scroll) RestoreScrollAfterWake(tab, frame);  // MEM-001.
  if (!tab->error_page_allowed.empty() && tab->error_frame) {
    ReplaceWithErrorPage(tab->id, tab->error_seq);
  } else if (tab->error_page_allowed.empty()) {
    const TabInfo info = MakeTabInfo(*tab);  // RL-001 / PG-006 reader check.
    Features().ForEach([&](Feature& f) { f.OnTabLoaded(info, frame, httpStatusCode); });
  }
}

void VeyraWindow::OnLoadError(CefRefPtr<CefBrowser> browser,
                              CefRefPtr<CefFrame> frame,
                              ErrorCode errorCode,
                              const CefString& errorText,
                              const CefString& failedUrl) {
  if (VeyraWindow* owner = MovedTabOwner(browser)) {
    return owner->OnLoadError(browser, frame, errorCode, errorText, failedUrl);
  }
  if (!frame->IsMain() || closing_) return;
  Tab* tab = FindTabByBrowser(browser);
  if (!tab || tab->closing) return;
  const int code = static_cast<int>(errorCode);
  const std::string url = failedUrl.ToString();
  if (!ShouldShowErrorPage(code) || !IsErrorPageTargetUrl(url)) return;

  ErrorPageParams params;
  params.kind = ErrorKindForNetError(code);
  // VPN-004 kill switch: a proxy error while the VPN covers this tab but its tunnel is not up gets the VPN page
  // ("VPN is reconnecting") instead of a connection error. The vpn feature decides (BrowserUiState).
  if (Feature* vpn = Features().FindForCommand("vpn.status")) {
    const std::string ask = std::string(is_private_ ? "killswitch private " : "killswitch normal ") +
                            std::to_string(code);
    if (vpn->BrowserUiState(ask) == "on") params.kind = ErrorPageKind::kVpn;
  }
  params.code = code;
  params.code_name = SanitizeErrorCodeName(errorText.ToString());
  params.url = url;
  params.nonce = RandomNonce();
  tab->error_page_allowed = BuildErrorPageUrl(params);
  tab->error_frame = frame;
  tab->last_failed_url = url;
  const int seq = ++tab->error_seq;
  LOG(WARNING) << "Load error " << code << " in tab " << tab->id
               << ": showing error page (" << ErrorPageKindName(params.kind)
               << ")";
  // Chromium's error document may already be loaded (OnLoadEnd first).
  if (tab->main_frame_loaded) ReplaceWithErrorPage(tab->id, seq);
  CefPostDelayedTask(TID_UI,
                     base::BindOnce(&VeyraWindow::ErrorPageFallback,
                                    CefRefPtr<VeyraWindow>(this), tab->id, seq),
                     kErrorPageFallbackMs);
}

bool VeyraWindow::HandleErrorPageNavigation(Tab* tab, const std::string& url,
                                            unsigned transition_type,
                                            bool is_redirect, bool* cancel) {
  if (!IsErrorPageUrl(url)) {
    // Any other main-frame navigation supersedes a pending error page.
    if (!tab->error_page_allowed.empty()) {
      tab->error_page_allowed.clear();
      tab->error_frame = nullptr;
    }
    return false;  // Normal rules apply.
  }
  *cancel = true;
  if (is_redirect) return true;
  if (!tab->error_page_allowed.empty() && url == tab->error_page_allowed) {
    tab->error_page_allowed.clear();  // One-shot.
    tab->error_frame = nullptr;
    ++tab->error_pages_shown;
    *cancel = false;
    return true;
  }
  if (transition_type & kTransitionForwardBackFlag) {
    // A history entry Veyra created earlier: show it again as it was. (The
    // entry keeps the client-redirect bit of the location.replace() that
    // created it, so that bit is expected here; history navigations can only
    // reach entries that already exist in this tab.)
    *cancel = false;
    return true;
  }
  if ((transition_type & kTransitionSourceMask) == kTransitionReload) {
    // Reload on an error page = Retry the failed URL.
    CefPostTask(TID_UI, base::BindOnce(&VeyraWindow::RetryErrorPage,
                                       CefRefPtr<VeyraWindow>(this), tab->id));
    return true;
  }
  LOG(WARNING) << "Blocked navigation to veyra://error/ in tab " << tab->id
               << " (transition 0x" << std::hex << transition_type << ")";
  return true;
}

void VeyraWindow::ReplaceWithErrorPage(int tab_id, int seq) {
  Tab* tab = FindTabById(tab_id);
  if (!tab || tab->closing || tab->error_seq != seq ||
      tab->error_page_allowed.empty() || !tab->error_frame) {
    return;
  }
  CefRefPtr<CefFrame> frame = tab->error_frame;
  tab->error_frame = nullptr;  // At most once; the fallback covers failures.
  // Only script Chromium's error document for the failed URL, never a page
  // that replaced it in the meantime.
  if (!frame->IsValid() || frame->GetURL().ToString() != tab->last_failed_url) {
    LOG(WARNING) << "Error page: tab " << tab_id
                 << " has no error document to replace; using fallback";
    return;
  }
  frame->ExecuteJavaScript(ReplaceScript(tab->error_page_allowed), "", 0);
}

void VeyraWindow::ErrorPageFallback(int tab_id, int seq) {
  Tab* tab = FindTabById(tab_id);
  if (!tab || tab->closing || !tab->browser || tab->error_seq != seq ||
      tab->error_page_allowed.empty()) {
    return;  // Replaced already, superseded, or the tab is gone.
  }
  LOG(WARNING) << "Error page: replace did not happen in tab " << tab_id
               << "; loading it as a new entry";
  tab->error_frame = nullptr;
  if (CefRefPtr<CefFrame> main = tab->browser->GetMainFrame()) {
    main->LoadURL(tab->error_page_allowed);
  }
}

void VeyraWindow::RetryErrorPage(int tab_id) {
  Tab* tab = FindTabById(tab_id);
  if (!tab || tab->closing || !tab->browser) return;
  CefRefPtr<CefFrame> frame = tab->browser->GetMainFrame();
  ErrorPageParams params;
  if (!frame || !ParseErrorPageUrl(frame->GetURL().ToString(), &params)) {
    tab->browser->Reload();  // Not (or no longer) an error page.
    return;
  }
  LOG(WARNING) << "Error page: retry in tab " << tab_id << " ("
               << ErrorPageKindName(params.kind) << ")";
  if (params.kind == ErrorPageKind::kCrashed && tab->can_go_back) {
    // The crashed page is the entry right before the crashed-page entry:
    // going back reloads it in a new renderer.
    tab->browser->GoBack();
    return;
  }
  // Replaces the error page's entry with the failed URL again.
  frame->ExecuteJavaScript(ReplaceScript(params.url), "", 0);
}

void VeyraWindow::ShowCrashedPage(Tab* tab, TerminationStatus status,
                                  int error_code) {
  if (!tab || tab->closing || closing_ || !tab->browser) return;
  CefRefPtr<CefFrame> main = tab->browser->GetMainFrame();
  std::string url = main ? main->GetURL().ToString() : std::string();
  if (url.empty()) url = tab->url;
  // An error page that crashes keeps the plain retitled tab (no loops).
  if (IsErrorPageUrl(url) || !IsCrashPageTargetUrl(url)) return;
  ErrorPageParams params;
  params.kind = ErrorPageKind::kCrashed;
  params.code = error_code;
  params.code_name = std::string(TerminationStatusName(status));
  params.url = url;
  params.nonce = RandomNonce();
  tab->error_page_allowed = BuildErrorPageUrl(params);
  tab->error_frame = nullptr;
  ++tab->error_seq;
  LOG(WARNING) << "Renderer of tab " << tab->id << " ended ("
               << params.code_name << "): showing the crashed page";
  // The renderer is gone, so there is nothing to replace: load it as a new
  // entry (Back = the crashed page, reloaded).
  CefRefPtr<CefBrowser> browser = tab->browser;
  const std::string target = tab->error_page_allowed;
  CefPostTask(TID_UI, base::BindOnce(
                          [](CefRefPtr<CefBrowser> b, const std::string& u) {
                            if (CefRefPtr<CefFrame> f = b->GetMainFrame()) {
                              f->LoadURL(u);
                            }
                          },
                          browser, target));
}

#if VEYRA_TEST_HOOKS
// --veyra-self-test (UI-040). Deterministic and offline: http://127.0.0.1:1/
// always fails (Chromium refuses port 1 itself: ERR_UNSAFE_PORT).
//  1. The failure shows veyra://error while the tab reports the original URL,
//     and the error page replaced the failed entry (one history entry).
//  2. Reload (the F5 / sidebar path) loads the original URL again.
//  3. History: page A -> failure -> Back shows A, Forward shows the error page.
//  4. A renderer crash (chrome://crash) shows the crashed page with the old
//     title; Retry goes back to the crashed page.
// Each check waits for its state (polled every 250 ms, up to 20 s) instead of
// a fixed delay: on a busy machine a new renderer (the crashed page needs one)
// took more than 4 s to start, and the check used to run first.
void VeyraWindow::RunErrorPageSelfTestStep(int step, int next_step) {
  if (!window_) return;
  static int polls = 0;
  constexpr int kPollMs = 250;
  constexpr int kMaxPolls = 80;
  static constexpr char kFailUrl[] = "http://127.0.0.1:1/";
  static constexpr char kBeforeUrl[] = "data:text/html,before";
  static constexpr char kCrashUrl[] = "data:text/html,crashtest";
  int delay_ms = 4000;
  Tab* tab = FindTabById(step <= 6 ? self_test_error_tab_id_
                                   : self_test_crash_tab_id_);
  CefRefPtr<CefBrowser> browser = tab ? tab->browser : nullptr;
  const std::string frame_url =
      browser ? browser->GetMainFrame()->GetURL().ToString() : std::string();
  ErrorPageParams params;
  const bool on_error = ParseErrorPageUrl(frame_url, &params);
  int entries = -1;
  if (browser) {
    CefRefPtr<EntryCounter> counter = new EntryCounter();
    browser->GetHost()->GetNavigationEntries(counter, false);
    entries = counter->count();
  }
  auto report = [&](const char* label, bool ok) {
    LOG(WARNING) << "SELFTEST " << label << (ok ? " PASS" : " FAIL")
                 << " on_error_page=" << on_error << " kind="
                 << (on_error ? ErrorPageKindName(params.kind) : "-")
                 << " code=" << params.code << " name=" << params.code_name
                 << " tab_url=" << (tab ? tab->url : "-")
                 << " entries=" << entries
                 << " shown=" << (tab ? tab->error_pages_shown : -1);
  };
  const bool fail_shown = tab && on_error && params.url == kFailUrl &&
                          tab->url == kFailUrl &&
                          tab->last_failed_url == kFailUrl;
  // True when step |step| may report: its state is there, or the wait is over
  // (then it reports FAIL). Otherwise the same step runs again shortly.
  auto ready = [&](bool ok) {
    if (ok || polls >= kMaxPolls) {
      polls = 0;
      return true;
    }
    ++polls;
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunErrorPageSelfTestStep,
                                      CefRefPtr<VeyraWindow>(this), step, next_step),
                       kPollMs);
    return false;
  };
  switch (step) {
    case 0:
      NewTab(kFailUrl, /*activate=*/true);
      self_test_error_tab_id_ = tabs_.back()->id;
      break;
    case 1:
      if (!ready(fail_shown && entries == 1)) return;
      report("error-page", fail_shown && entries == 1);
      if (browser) {
        self_test_error_count_ = tab->error_pages_shown;
        browser->Reload();  // Same path as F5 / the sidebar's Reload.
      }
      break;
    case 2: {
      const bool ok = fail_shown && entries == 1 &&
                      tab->error_pages_shown == self_test_error_count_ + 1;
      if (!ready(ok)) return;
      report("error-retry", ok);
      if (browser) browser->GetMainFrame()->LoadURL(kBeforeUrl);
      delay_ms = 2500;
      break;
    }
    case 3:
      if (browser) browser->GetMainFrame()->LoadURL(kFailUrl);
      break;
    case 4:
      if (!ready(fail_shown && entries == 3)) return;
      report("error-history-new", fail_shown && entries == 3);
      if (browser) browser->GoBack();
      delay_ms = 2500;
      break;
    case 5: {
      const bool ok = tab && frame_url == kBeforeUrl && tab->url == kBeforeUrl &&
                      tab->can_go_forward;
      if (!ready(ok)) return;
      report("error-history-back", ok);
      if (browser) browser->GoForward();
      delay_ms = 3000;
      break;
    }
    case 6:
      if (!ready(fail_shown && entries == 3)) return;
      report("error-history-forward", fail_shown && entries == 3);
      NewTab(kCrashUrl, /*activate=*/true);
      self_test_crash_tab_id_ = tabs_.back()->id;
      delay_ms = 2500;
      break;
    case 7:
      if (browser) browser->GetMainFrame()->LoadURL("chrome://crash");
      break;
    case 8: {
      const bool ok = tab && on_error && params.kind == ErrorPageKind::kCrashed &&
                      tab->url == kCrashUrl &&
                      tab->title == "Page crashed - reload to try again";
      if (!ready(ok)) return;
      report("crashed-page", ok);
      if (tab) RetryErrorPage(tab->id);
      delay_ms = 3000;
      break;
    }
    case 9:
      if (!ready(tab && frame_url == kCrashUrl && tab->url == kCrashUrl)) return;
      report("crashed-retry", tab && frame_url == kCrashUrl &&
                                  tab->url == kCrashUrl);
      CefPostDelayedTask(TID_UI,
                         base::BindOnce(&VeyraWindow::RunSelfTestStep,
                                        CefRefPtr<VeyraWindow>(this), next_step),
                         500);
      return;
    default:
      return;
  }
  CefPostDelayedTask(TID_UI,
                     base::BindOnce(&VeyraWindow::RunErrorPageSelfTestStep,
                                    CefRefPtr<VeyraWindow>(this), step + 1,
                                    next_step),
                     delay_ms);
}
#endif  // VEYRA_TEST_HOOKS

}  // namespace veyra
