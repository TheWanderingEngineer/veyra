#include "app/core/veyra_app.h"

#include "app/features/feature.h"
#include "app/features/shields/shields_renderer.h"

#include "app/core/ui_scheme.h"
#include "app/core/veyra_window.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_parser.h"
#include "include/cef_request_context.h"
#include "include/base/cef_callback.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

// Injected into an extension popup page before its own scripts run. Redirects
// chrome.tabs.query({active, currentWindow|lastFocusedWindow}) and
// chrome.windows.getCurrent/getLastFocused (called from the popup page) to the
// tab the popup was opened for. Needed because every Veyra tab and the popup
// are separate Chromium windows. Background scripts are not affected.
constexpr char kPopupTabShim[] = R"JS((() => {
  // Owner tab as Veyra knows it (CEF browser ids are not extension tab ids,
  // so the tab is matched by its URL; most recently created match wins).
  const OWNER_URL = __VEYRA_OWNER_URL__;
  const install = () => {
    const c = globalThis.chrome;
    if (!c || !c.tabs || !c.tabs.query) return false;
    if (c.tabs.__veyraShim) return true;
    const query = c.tabs.query.bind(c.tabs);
    const self = location.origin;
    const findOwner = () => new Promise((resolve) => {
      query({}, (tabs) => {
        void (c.runtime && c.runtime.lastError);
        const matches = (tabs || []).filter((t) => t.url === OWNER_URL && !(t.url || '').startsWith(self));
        matches.sort((a, b) => b.id - a.id);
        resolve(matches[0]);
      });
    });
    const wantsOwnerTab = (q) => !!q && q.active === true &&
        (q.currentWindow === true || q.lastFocusedWindow === true) &&
        q.windowId === undefined && q.url === undefined;
    c.tabs.query = function (q, cb) {
      if (!OWNER_URL || !wantsOwnerTab(q)) return cb === undefined ? query(q) : query(q, cb);
      const p = findOwner().then((t) => {
        console.debug('VEYRA_SHIM tabs.query ' + (t ? 'redirected' : 'no match'));
        return t ? [t] : new Promise((r) => query(q, r));
      });
      if (typeof cb === 'function') { p.then(cb); return undefined; }
      return p;
    };
    if (c.windows) {
      for (const name of ['getCurrent', 'getLastFocused']) {
        const orig = c.windows[name];
        if (typeof orig !== 'function') continue;
        const bound = orig.bind(c.windows);
        c.windows[name] = function (a, b) {
          const opts = typeof a === 'object' && a !== null ? a : {};
          const cb = typeof a === 'function' ? a : b;
          const p = findOwner().then((t) => t
              ? new Promise((r) => c.windows.get(t.windowId, opts, (w) => { void (c.runtime && c.runtime.lastError); r(w); }))
              : new Promise((r) => bound(opts, r)));
          if (typeof cb === 'function') { p.then(cb); return undefined; }
          return p;
        };
      }
    }
    Object.defineProperty(c.tabs, '__veyraShim', { value: true });
    return true;
  };
  if (!install()) {
    Promise.resolve().then(install);
    document.addEventListener('readystatechange', install);
  }
})();)JS";

void InstallPopupTabShim(CefRefPtr<CefV8Context> context,
                         const std::string& owner_url) {
  std::string code = kPopupTabShim;
  const std::string marker = "__VEYRA_OWNER_URL__";
  // Embed the URL as a JSON string literal (safe quoting).
  CefRefPtr<CefValue> v = CefValue::Create();
  v->SetString(owner_url);
  code.replace(code.find(marker), marker.size(),
               CefWriteJSON(v, JSON_WRITER_DEFAULT).ToString());
  CefRefPtr<CefV8Value> result;
  CefRefPtr<CefV8Exception> exception;
  if (!context->Eval(code, "veyra://popup-tab-shim", 1, result, exception)) {
    LOG(ERROR) << "Popup tab shim failed: "
               << (exception ? exception->GetMessage().ToString() : "?");
  }
}

// Client for browsers Chromium creates without Veyra asking — e.g. a tab
// opened by an extension (chrome.tabs.create) shows up in a plain Chromium
// window. Their first navigation is cancelled and re-opened as a Veyra tab,
// then the stray browser (and its window) is closed. DevTools is left alone.
class AdoptingClient : public CefClient, public CefRequestHandler {
 public:
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }

  bool OnBeforeBrowse(CefRefPtr<CefBrowser> browser,
                      CefRefPtr<CefFrame> frame,
                      CefRefPtr<CefRequest> request,
                      bool user_gesture,
                      bool is_redirect) override {
    if (!frame->IsMain()) return false;
    const std::string url = request->GetURL().ToString();
    if (url.rfind("devtools:", 0) == 0) return false;
    // Chromium's own New Tab page (Google NTP) comes with a stray window:
    // never adopt it, just close it.
    const bool chrome_ntp = url.rfind("chrome://new-tab-page", 0) == 0 ||
                            url.rfind("chrome://newtab", 0) == 0 ||
                            url.rfind("chrome-search://", 0) == 0;
    // A stray browser of the private profile is adopted only by a private
    // window (never recorded by a normal one, INC-001).
    const bool is_private =
        VeyraWindow::IsPrivateContext(browser->GetHost()->GetRequestContext());
    LOG(WARNING) << "Adopting stray " << (is_private ? "private " : "")
                 << "browser " << browser->GetIdentifier()
                 << (chrome_ntp ? " (closing Chromium NTP)" : " -> Veyra tab")
                 << ": " << (is_private ? std::string("<private>") : url.substr(0, 120));
    // Never act synchronously inside the stray browser's first navigation
    // (closing it here crashed libcef): cancel now, adopt on a posted task.
    CefPostTask(TID_UI,
                base::BindOnce(
                    [](CefRefPtr<CefBrowser> stray, std::string target,
                       bool open, bool is_private) {
                      if (open) {
                        VeyraWindow::OpenUrlInActiveWindow(target, is_private);
                      }
                      stray->GetHost()->CloseBrowser(true);
                    },
                    browser, url, !chrome_ntp, is_private));
    return true;
  }

 private:
  IMPLEMENT_REFCOUNTING(AdoptingClient);
};

}  // namespace

void VeyraApp::OnBeforeCommandLineProcessing(
    const CefString& process_type,
    CefRefPtr<CefCommandLine> command_line) {
  if (!process_type.empty()) return;  // Browser process only.

  // Privacy defaults that are safe to set in Phase 1 (PRIV-001, PRIV-004).
  // Each one is a switch understood by Chromium; none weakens security.
  // Each entry below was confirmed by the idle NetLog capture
  // (tests/privacy/netlog_idle.ps1) or by name in libcef.dll for CEF 158.
  command_line->AppendSwitch("disable-background-networking");
  command_line->AppendSwitch("no-default-browser-check");
  command_line->AppendSwitch("no-first-run");
  // update.googleapis.com + edgedl.me.gvt1.com component downloads. Re-enable
  // selectively later for CRLSet/Widevine via our own mirror (PRIV-004).
  command_line->AppendSwitch("disable-component-update");
  command_line->AppendSwitch("disable-domain-reliability");
  command_line->AppendSwitch("disable-sync");
  // EXT-010: skips Chromium's default external extension providers, i.e. the
  // Windows registry (Software\Google\Chrome\Extensions, HKLM + HKCU) and the
  // external-extension JSON/pref directories. Component extensions such as the
  // built-in PDF viewer are not external providers and still load.
  command_line->AppendSwitch("disable-default-apps");
  // MERGE with features CEF already disabled (e.g. GlicActorUi, LensOverlay,
  // AutofillActorMode, KillOnInvalidNavigationHeaders): appending a second
  // --disable-features replaces CEF's list, and re-enabling GlicActorUi
  // crashes Chrome-style browser views (Phase 1 repro, ADR-0002).
  std::string disabled = command_line->GetSwitchValue("disable-features");
  if (!disabled.empty()) disabled += ",";
  command_line->AppendSwitchWithValue(
      "disable-features",
      disabled +
      "PrivacySandboxSettings4,"
      "BrowsingTopics,"
      "InterestFeedContentSuggestions,"
      "OptimizationHints,"
      "OptimizationHintsFetchingSRP,"
      "MediaRouter,"
      // www.google.com/async/folae (Google "AI Mode" eligibility check).
      // "AimEligibilityService" is only the KeyedService name, not a feature.
      // The startup request is the one seen at idle; the identity-change
      // (cookie jar / account) and AIM-URL-navigation triggers are disabled
      // too so the request does not come back after visiting Google.
      "AimServerRequestOnStartupEnabled,"
      "AimServerRequestOnIdentityChangeEnabled,"
      "AimUrlNavigationFetchEnabled,"
      // Startup + periodic preconnect (DNS + TLS, no request) to the default
      // search engine, which is still Google until OMN-003 sets our own.
      "PreconnectToSearch,"
      "SearchEnginePreconnect2,"
      // clients2.google.com/time/1/current (secure network time queries).
      "NetworkTimeServiceQuerying,"
      "SegmentationPlatform");
}

void VeyraApp::OnRegisterCustomSchemes(
    CefRawPtr<CefSchemeRegistrar> registrar) {
  // Called in every process; registration must match everywhere.
  RegisterUiScheme(registrar);
}

namespace {

// ARC-021: Chrome-style CEF runs Chromium's own history service. Veyra's
// history feature is the only history store, so Chromium's is switched off
// (same as the SavingBrowserHistoryDisabled policy), and the network action
// predictor, which records typed URLs, too.
void DisableChromiumHistory() {
  CefRefPtr<CefRequestContext> context = CefRequestContext::GetGlobalContext();
  if (!context) return;
  auto set = [&](const char* name, CefRefPtr<CefValue> value) {
    CefString error;
    if (!context->CanSetPreference(name) ||
        !context->SetPreference(name, value, error)) {
      LOG(ERROR) << "Cannot set preference " << name << ": "
                 << error.ToString();
    }
  };
  CefRefPtr<CefValue> yes = CefValue::Create();
  yes->SetBool(true);
  set("history.saving_disabled", yes);
  CefRefPtr<CefValue> never = CefValue::Create();
  never->SetInt(2);  // NETWORK_PREDICTION_NEVER
  set("net.network_prediction_options", never);
}

}  // namespace

void VeyraApp::OnContextInitialized() {
  CEF_REQUIRE_UI_THREAD();
  RegisterUiSchemeHandler();
  DisableChromiumHistory();
  FeatureHost& host = VeyraWindow::GetFeatureHost();
  // Settings first: features register and read their keys in Start().
  if (const std::string dir = host.DataDir(); !dir.empty()) {
    prefs::Prefs::Get().Load(dir + "/prefs.db");
  }
  FeatureRegistry::Get().StartAll(host);
  // Test runs that name their start pages skip session restore.
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  // --veyra-private-window opens the first window as a private window (tests,
  // screenshots); restore never opens private windows.
  const bool private_start = cl->HasSwitch("veyra-private-window");
  const bool explicit_start = cl->HasSwitch("veyra-start-url") ||
                              cl->HasSwitch("veyra-start-urls") ||
                              cl->HasSwitch("veyra-self-test") ||
                              cl->HasSwitch("veyra-private-test") ||
                              private_start;
  if (explicit_start || !FeatureRegistry::Get().OpenStartupWindows(host)) {
    VeyraWindow::Create({}, 0, private_start);
  }
}

CefRefPtr<CefClient> VeyraApp::GetDefaultClient() {
  // Browsers Chromium creates on its own (not via a Veyra window) get the
  // adopting client so they become normal Veyra tabs.
  static CefRefPtr<CefClient> client = new AdoptingClient();
  return client;
}

void VeyraApp::OnBeforeChildProcessLaunch(
    CefRefPtr<CefCommandLine> command_line) {
  AppendShieldsChildSwitches(command_line);  // PRIV-013 (renderers)
}

void VeyraApp::OnWebKitInitialized() {
  renderer_router_ = CefMessageRouterRendererSide::Create(UiBridgeConfig());
}

void VeyraApp::OnBrowserCreated(CefRefPtr<CefBrowser> browser,
                                CefRefPtr<CefDictionaryValue> extra_info) {
  if (extra_info && extra_info->GetType(kPopupForTabKey) == VTYPE_STRING) {
    popup_tabs_[browser->GetIdentifier()] =
        extra_info->GetString(kPopupForTabKey).ToString();
  }
}

void VeyraApp::OnBrowserDestroyed(CefRefPtr<CefBrowser> browser) {
  popup_tabs_.erase(browser->GetIdentifier());
}

void VeyraApp::OnContextCreated(CefRefPtr<CefBrowser> browser,
                                CefRefPtr<CefFrame> frame,
                                CefRefPtr<CefV8Context> context) {
  // Extension action popups (EXT-003): make "the active tab of the current
  // window" mean the tab the popup was opened for, not the popup itself.
  if (frame->IsMain()) {
    auto it = popup_tabs_.find(browser->GetIdentifier());
    if (it != popup_tabs_.end() && !it->second.empty() &&
        frame->GetURL().ToString().rfind("chrome-extension://", 0) == 0) {
      InstallPopupTabShim(context, it->second);
    }
  }
  InstallShieldsRendererHooks(frame, context);  // PRIV-013, web frames only
  // Only the internal UI origin gets the bridge function. The browser process
  // re-checks the origin of every query (SEC-006, SEC-009).
  if (renderer_router_ && frame->IsMain() &&
      IsBridgeUrl(frame->GetURL().ToString())) {
    renderer_router_->OnContextCreated(browser, frame, context);
  }
}

void VeyraApp::OnContextReleased(CefRefPtr<CefBrowser> browser,
                                 CefRefPtr<CefFrame> frame,
                                 CefRefPtr<CefV8Context> context) {
  if (renderer_router_) {
    renderer_router_->OnContextReleased(browser, frame, context);
  }
}

bool VeyraApp::OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
                                        CefRefPtr<CefFrame> frame,
                                        CefProcessId source_process,
                                        CefRefPtr<CefProcessMessage> message) {
  return renderer_router_ && renderer_router_->OnProcessMessageReceived(
                                 browser, frame, source_process, message);
}

}  // namespace veyra
