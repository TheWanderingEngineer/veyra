#include "app/core/veyra_app.h"

#include <filesystem>
#include <set>
#include <system_error>

#include "app/features/certdata/core/certdata.h"
#include "app/features/defaultbrowser/defaultbrowser.h"
#include "app/features/feature.h"
#include "app/features/passwords/password_renderer.h"
#include "app/features/privacy/secure_dns_startup.h"
#include "app/features/shields/fingerprint_renderer.h"
#include "app/features/shields/shields_renderer.h"
#include "app/features/taskmanager/process_report.h"
#include "app/features/translate/translate_renderer.h"
#include "app/services/diagnostics/log_files.h"
#include "app/services/util/utf8_path.h"

#include "app/core/gpu_crashes.h"
#include "app/core/page_canvas.h"
#include "app/core/profile_hub.h"
#include "app/core/perf_markers.h"
#include "app/core/profile_picker.h"
#include "app/core/link_click_renderer.h"
#include "app/core/link_preview_renderer.h"
#include "app/core/media_devices_renderer.h"
#include "app/core/tab_audio_renderer.h"
#include "app/core/test_hooks.h"
#include "app/core/ui_scheme.h"
#include "app/core/veyra_window.h"
#include "app/platform/shell_integration.h"
#include "veyra_build_config.h"
#if VEYRA_TEST_HOOKS
#include "app/core/basics_selftest.h"
#include "app/core/test_fixtures.h"
#endif

#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_parser.h"
#include "include/cef_request_context.h"
#include "include/base/cef_callback.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {

namespace {
int g_exit_code = 0;
}  // namespace

void SetBrowserExitCode(int code) { g_exit_code = code; }
int BrowserExitCode() { return g_exit_code; }

namespace {
int g_background_browsers = 0;
#if defined(OS_MAC)
// Renderer side: Chrome-style tabs (kChromeTabKey), where Chromium itself
// hides the device names from sites without camera/microphone permission,
// and where a site the user allowed must see them (PRIV-023 is for
// Alloy-style browsers, where CEF lets every site see them).
std::set<int>& ChromeStyleTabs() {
  static std::set<int> ids;
  return ids;
}
#endif
}  // namespace

void BackgroundBrowserOpened() { ++g_background_browsers; }

void BackgroundBrowserClosed() {
  if (g_background_browsers > 0 && --g_background_browsers == 0) VeyraWindow::QuitIfIdle();
}

int BackgroundBrowserCount() { return g_background_browsers; }

bool WaitForBackgroundBrowsers() {
  static bool waiting = false;
  if (g_background_browsers <= 0) return false;
  if (!waiting) {
    waiting = true;
    constexpr int kMaxWaitMs = 4000;
    CefPostDelayedTask(TID_UI, base::BindOnce([] {
                         if (g_background_browsers <= 0) return;  // Closed in time: already quit.
                         LOG(WARNING) << "A background browser did not close in time; quitting anyway";
                         g_background_browsers = 0;
                         VeyraWindow::QuitIfIdle();
                       }),
                       kMaxWaitMs);
  }
  return true;
}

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
    // window (never recorded by a normal one, INC-001); one of another
    // profile only by a window of that profile (PRF-001).
    const bool is_private =
        VeyraWindow::IsPrivateContext(browser->GetHost()->GetRequestContext());
#if VEYRA_TEST_HOOKS
    if (!chrome_ntp) ++BasicsTest().stray_adoptions;  // Tests (basics_selftest.h).
#endif
    LOG(WARNING) << "Adopting stray " << (is_private ? "private " : "")
                 << "browser " << browser->GetIdentifier()
                 << (chrome_ntp ? " (closing Chromium NTP)" : " -> Veyra tab")
                 << ": " << (is_private ? std::string("<private>") : diagnostics::RedactUrl(url));
    // Never act synchronously inside the stray browser's first navigation
    // (closing it here crashed libcef): cancel now, adopt on a posted task.
    CefPostTask(TID_UI,
                base::BindOnce(
                    [](CefRefPtr<CefBrowser> stray, std::string target,
                       bool open) {
                      if (open) {
                        VeyraWindow::OpenUrlInActiveWindow(
                            target, stray->GetHost()->GetRequestContext());
                      }
                      stray->GetHost()->CloseBrowser(true);
                    },
                    browser, url, !chrome_ntp));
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
  // A link or file from another app: before Chromium may forward this command
  // line to a running Veyra (single instance, defaultbrowser.h).
  defaultbrowser::MarkShellOpenLaunch(command_line);

  // SEC-003 / TST-003: remote debugging only in test builds, on request.
  ApplyTestHookSwitches(command_line);

  // SES-005: --disable-gpu when the user turned hardware acceleration off
  // (Settings > System, or the notice after repeated GPU crashes). Software
  // rendering; the GPU process stays sandboxed.
  gpu::ApplyStartupSwitches(command_line);

  // Privacy defaults that are safe to set in Phase 1 (PRIV-001, PRIV-004).
  // Each one is a switch understood by Chromium; none weakens security.
  // Each entry below was confirmed by the idle NetLog capture
  // (tests/privacy/netlog_idle.ps1) or by name in libcef.dll for CEF 158.
  command_line->AppendSwitch("disable-background-networking");
  command_line->AppendSwitch("no-default-browser-check");
  command_line->AppendSwitch("no-first-run");
  // PRIV-004 / ADR-0017: Chromium's component updater stays on so it loads
  // the CRLSet and PKI Metadata (CT log list) that app/features/certdata
  // fetches from the user's own update feed, but its update checks and pings
  // (update.googleapis.com, downloads from edgedl.me.gvt1.com) go to a
  // loopback port Chromium refuses: no component is ever downloaded by
  // Chromium itself. --disable-component-update on the command line still
  // turns every component off.
  if (!command_line->HasSwitch("disable-component-update")) {
    command_line->AppendSwitchWithValue(certdata::kComponentUpdaterSwitch,
                                        certdata::kComponentUpdaterSwitchValue);
  }
  command_line->AppendSwitch("disable-domain-reliability");
  command_line->AppendSwitch("disable-sync");
  // EXT-010: skips Chromium's default external extension providers, i.e. the
  // Windows registry (Software\Google\Chrome\Extensions, HKLM + HKCU) and the
  // external-extension JSON/pref directories. Component extensions such as the
  // built-in PDF viewer are not external providers and still load.
  command_line->AppendSwitch("disable-default-apps");
  // Profiles (ADR-0011): Chromium would otherwise load its "last used"
  // profile at startup (Local State profile.last_used), i.e. another Veyra
  // profile's directory, even when no window of it opens; that keeps its
  // files open (and blocks deleting it). Veyra's startup profile is always
  // the global context's directory; other profiles load on demand.
  command_line->AppendSwitchWithValue("profile-directory", "Default");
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
      // content-autofill.googleapis.com/v1/pages/... (form field type
      // predictions sent for every page with a form; seen in the basics e2e
      // NetLog). Local autofill keeps working.
      "AutofillServerCommunication,"
      // www.gstatic.com translate ranker model (fetched when a page loads in
      // a new profile; found by tests/privacy/selftest_offline.ps1). Built-in
      // Google Translate is off anyway (translate.enabled, profile_hub.cc).
      "TranslateRankerQuery,"
      "TranslateRankerEnforcement,"
      "SegmentationPlatform,"
      // MED-005: audible autoplay needs an interaction with the page unless
      // the user allowed the site (per-site rules: privacy feature). Without
      // this, sites with a high Media Engagement Index (played often) would
      // autoplay with sound on their own; Blink reads it as the runtime
      // feature of the same name. Not RecordMediaEngagementScores: Chromium
      // 158 still creates the MEI service and fails CHECKs when it is off
      // (non-fatal until M161).
      "MediaEngagementBypassAutoplayPolicies,"
      // Chromium's built-in "Gemini in Chrome" component extension
      // (admccjkmockfdflocgggjfgdacdodkdf): a background service worker that
      // google.com / gemini.google.com pages may talk to (externally
      // connectable, glicPrivate API). Veyra has no Gemini; it is loaded only
      // while this feature is on (ComponentLoader::AddGlicExtension).
      "ApiGlicPrivate"
#if !defined(OS_MAC)
      // PERF-001/002/004: Skia's Graphite backend (on Dawn) delayed the first
      // presented frame of every window by 0.45-0.7 s at each start on
      // Windows (sidebar and new tab page painted at ~1.35 s instead of
      // ~0.6 s; GPU process start unchanged). Ganesh is Chromium's mature
      // backend; no effect on the sandbox. Revisit when Chromium drops it
      // (docs/PERF_REFERENCE.md, round 7).
      // Never on macOS: Chromium 158 has no Ganesh path there any more, so
      // without Graphite the browser never starts a hardware GPU process
      // (chrome://gpu: "gl=disabled", "GPU access is disabled due to
      // frequent crashes" at the first start): software compositing, no
      // WebGL (the new tab's animated backgrounds), software video decoding
      // and choppy video. Checked 2026-11-29 on an M2.
      ",SkiaGraphite"
#endif
#if defined(OS_MAC) && VEYRA_TEST_HOOKS
      // Test builds only (TST-003): at every start Chromium copies the app
      // (~470 MB) to $TMPDIR/../X/<bundle id>.code_sign_clone so an update
      // replacing the bundle cannot break the running browser; a normal quit
      // removes it, but tests stop their Veyra hard (kill), so the copies piled
      // up (94 copies, ~42 GB, found 2026-12-14). Test builds never update in
      // place. Release builds (the owner's Veyra) keep Chromium's behaviour.
      ",MacAppCodeSignClone"
#endif
      );
}

void VeyraApp::OnRegisterCustomSchemes(
    CefRawPtr<CefSchemeRegistrar> registrar) {
  // Called in every process; registration must match everywhere.
  RegisterUiScheme(registrar);
}

void VeyraApp::OnRegisterCustomPreferences(
    cef_preferences_type_t type,
    CefRawPtr<CefPreferenceRegistrar> registrar) {
  // SEC-022: the marker of Veyra's one-time secure DNS default (Local State).
  if (type == CEF_PREFERENCES_TYPE_GLOBAL) privacy::RegisterSecureDnsPrefs(registrar);
}

void VeyraApp::OnContextInitialized() {
  CEF_REQUIRE_UI_THREAD();
  // SEC-022: secure DNS (Quad9) by default, before any window or request
  // exists (Local State: every profile and private windows).
  privacy::ApplySecureDnsDefault();
  perf::Mark("cef_initialized");  // Perf runs only (--veyra-perf-markers).
  perf::LoggingReady();
  RegisterUiSchemeHandler();
  CefRefPtr<CefRequestContext> global = CefRequestContext::GetGlobalContext();
  DisableChromiumHistory(global);
  VeyraWindow::ApplyPageDefaults(global);  // CTX-002
  perf::Mark("global_prefs_set");
  // The profile list lives next to the profiles: <root>/Veyra/profiles.db,
  // where <root> is CEF's root_cache_path (the Default profile's parent).
  std::string root = global ? global->GetCachePath().ToString() : std::string();
  if (const size_t sep = root.find_last_of("/\\"); sep != std::string::npos) {
    root.resize(sep);
  } else {
    root.clear();
  }
  ProfileHub& hub = ProfileHub::Get();
  hub.Init(root);
  perf::Mark("profiles_listed");
  // SES-001: a log off / shut down saves every open window first (the OS
  // ends Veyra without closing them; Windows never sends WM_CLOSE).
  platform::WatchSessionEnd([] { ProfileHub::Get().OnSessionEnding(); });

  // Test runs that name their start pages skip session restore.
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
#if VEYRA_TEST_HOOKS
  // Loopback fixture pages for the built-in tests (TST-004); no-op otherwise.
  test_fixtures::StartIfRequested(cl);
  const bool test_start =
      cl->HasSwitch("veyra-self-test") || cl->HasSwitch("veyra-private-test") ||
      cl->HasSwitch("veyra-profile-test") || cl->HasSwitch("veyra-basics-test") ||
      cl->HasSwitch("veyra-reliability-test") || cl->HasSwitch("veyra-perf-test");
#else
  const bool test_start = false;
#endif
  // --veyra-private-window opens the first window as a private window (tests,
  // screenshots); restore never opens private windows.
  const bool private_start = cl->HasSwitch("veyra-private-window");
  const bool explicit_start = cl->HasSwitch("veyra-start-url") ||
                              cl->HasSwitch("veyra-start-urls") || test_start || private_start;
  // Which profiles open (PRF-002): --veyra-profile=<name or dir> (tests,
  // taskbar shortcuts), else the picker if enabled, else the profiles that
  // had windows open when the app last stopped (or crashed), else Default.
  // --veyra-create-profile=<name> (tests, scripted setup): creates that
  // profile first unless one with this name exists.
  if (cl->HasSwitch("veyra-create-profile")) {
    const std::string name = cl->GetSwitchValue("veyra-create-profile").ToString();
    if (!hub.store().FindByNameOrDir(name)) {
      const profiles::Error error = hub.store().Create(
          name, "", "", 0, [&root](const std::string& dir) {
            std::error_code ec;
            return std::filesystem::exists(veyra::PathFromUtf8(root + "/" + dir), ec);
          },
          nullptr);
      if (error != profiles::Error::kNone) {
        LOG(ERROR) << "profiles: cannot create the requested profile";  // No name (REL-007).
      }
    }
  }
  // URLs and files on the command line (a link clicked in another app, a
  // file opened from Explorer, a script) open as tabs of the first startup
  // profile, added to what the startup setting opens (defaultbrowser.h).
  std::error_code cwd_error;
  const std::u8string cwd = std::filesystem::current_path(cwd_error).u8string();
  const launch::LaunchRequest launch = defaultbrowser::RequestFromCommandLine(
      cl, std::string(cwd.begin(), cwd.end()));
  std::vector<int64_t> start_profiles;
  bool picker = false;
  if (cl->HasSwitch("veyra-profile")) {
    const std::string name = cl->GetSwitchValue("veyra-profile").ToString();
    if (const profiles::Profile* p = hub.store().FindByNameOrDir(name)) {
      start_profiles.push_back(p->id);
    } else {
      LOG(WARNING) << "profiles: no profile with the requested name; opening the Default profile";
    }
  } else if (!explicit_start && launch.urls.empty() &&
             hub.store().picker_at_startup() &&
             hub.store().profiles().size() > 1) {
    picker = true;
  } else if (!explicit_start) {
    start_profiles = hub.store().open_profiles();
  }
  if (start_profiles.empty()) start_profiles.push_back(profiles::kDefaultProfileId);
  // Recorded again as this run's windows open.
  hub.store().SetOpenProfiles({});
  if (picker) {
    ProfilePicker::Show();
  } else {
    for (size_t i = 0; i < start_profiles.size(); ++i) {
      defaultbrowser::OpenStartupWindowsWithUrls(
          start_profiles[i], explicit_start, private_start && i == 0,
          i == 0 ? launch.urls : std::vector<std::string>());
    }
  }
  perf::Mark("startup_windows_created");
  defaultbrowser::OnStartupDone();  // Jump list (OSW-003), test logging.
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
  gpu::OnChildProcessLaunch(command_line);   // SES-005 (GPU restarts)
}

bool VeyraApp::OnAlreadyRunningAppRelaunch(
    CefRefPtr<CefCommandLine> command_line,
    const CefString& current_directory) {
  // Handled in every case: Chromium's default would open a plain Chrome
  // window with the arguments unchecked.
  return defaultbrowser::HandleRelaunch(command_line,
                                        current_directory.ToString());
}

void VeyraApp::OnWebKitInitialized() {
  renderer_router_ = CefMessageRouterRendererSide::Create(UiBridgeConfig());
}

CefRefPtr<CefLoadHandler> VeyraApp::GetLoadHandler() {
  // TAB-005's handler, plus at commit PRIV-018's fingerprint protection
  // (fingerprint_renderer.h) and, on macOS, PRIV-023's media-devices guard
  // (media_devices_renderer.h).
  class Handler : public CefLoadHandler {
   public:
    explicit Handler(CefRefPtr<CefLoadHandler> tab_audio) : tab_audio_(tab_audio) {}
    void OnLoadStart(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                     TransitionType transition_type) override {
      FingerprintOnLoadStart(browser, frame);
#if defined(OS_MAC)
      if (!ChromeStyleTabs().contains(browser->GetIdentifier())) GuardMediaDevicesOnLoadStart(frame);
#endif
      tab_audio_->OnLoadStart(browser, frame, transition_type);
    }

   private:
    CefRefPtr<CefLoadHandler> tab_audio_;
    IMPLEMENT_REFCOUNTING(Handler);
  };
  if (!renderer_load_handler_) renderer_load_handler_ = new Handler(CreateTabAudioLoadHandler());
  return renderer_load_handler_;
}

void VeyraApp::OnBrowserCreated(CefRefPtr<CefBrowser> browser,
                                CefRefPtr<CefDictionaryValue> extra_info) {
  if (extra_info && extra_info->GetType(kPopupForTabKey) == VTYPE_STRING) {
    popup_tabs_[browser->GetIdentifier()] =
        extra_info->GetString(kPopupForTabKey).ToString();
  }
#if defined(OS_MAC)
  if (extra_info && extra_info->GetType(kChromeTabKey) == VTYPE_BOOL && extra_info->GetBool(kChromeTabKey)) {
    ChromeStyleTabs().insert(browser->GetIdentifier());
  }
#endif
  ShieldsBrowserCreated(browser, extra_info);  // SHLD-006 scriptlet rules + policy
  LinkPreviewBrowserCreated(browser, extra_info);  // WS-001 link preview mode
}

void VeyraApp::OnBrowserDestroyed(CefRefPtr<CefBrowser> browser) {
  popup_tabs_.erase(browser->GetIdentifier());
#if defined(OS_MAC)
  ChromeStyleTabs().erase(browser->GetIdentifier());
#endif
  edit_focus_.erase(browser->GetIdentifier());
  ShieldsBrowserDestroyed(browser);
  LinkPreviewBrowserDestroyed(browser);  // WS-001
}

void VeyraApp::OnFocusedNodeChanged(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                                    CefRefPtr<CefDOMNode> node) {
  // TAB-016: Ctrl/Cmd+Z undoes a tab action only while no text field (or
  // other editable element) has the keys; only changes are sent.
  const bool editable = node && node->IsEditable();
  const int id = browser->GetIdentifier();
  if (auto it = edit_focus_.find(id); it != edit_focus_.end() && it->second == editable) return;
  edit_focus_[id] = editable;
  CefRefPtr<CefFrame> target = frame ? frame : browser->GetMainFrame();
  if (!target) return;
  CefRefPtr<CefProcessMessage> message = CefProcessMessage::Create(tabs::kEditFocusMessage);
  message->GetArgumentList()->SetBool(0, editable);
  target->SendProcessMessage(PID_BROWSER, message);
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
    // THM-001: pages without a background of their own get Chrome's canvas
    // color, not the dark browser color behind them (app/core/page_canvas.h).
    if (WantsCanvasFallback(frame->GetURL().ToString())) {
      CefRefPtr<CefV8Value> result;
      CefRefPtr<CefV8Exception> exception;
      if (!context->Eval(CanvasFallbackScript(), "veyra://page-canvas", 1, result, exception)) {
        LOG(ERROR) << "Page canvas script failed: "
                   << (exception ? exception->GetMessage().ToString() : "?");
      }
    }
  }
  InstallShieldsRendererHooks(browser, frame, context);  // PRIV-013, SHLD-006, web frames only
  InstallTabAudioWatch(frame, context);         // TAB-005, web frames only
  InstallPasswordWatch(frame, context);         // PWD-002, http(s) frames only
  InstallLinkClickWatch(frame, context);        // TAB-015, http(s) top frames only
  InstallLinkPreviewWatch(browser, frame, context);  // WS-001, http(s) top frames of tabs only
  InstallTranslateWatch(frame, context);        // TRN-004/006, http(s) top frames only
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
  ReleaseTabAudioWatch(frame, context);  // TAB-005
  ReleasePasswordWatch(frame, context);  // PWD-002
  ReleaseLinkClickWatch(frame, context);  // TAB-015
  ReleaseLinkPreviewWatch(frame, context);  // WS-001
  ReleaseTranslateWatch(frame, context);  // TRN-004/006
  ReleaseFingerprintGuard(frame, context);  // PRIV-018
#if defined(OS_MAC)
  ReleaseMediaDevicesGuard(frame, context);  // PRIV-023
#endif
  ReleaseShieldsRendererHooks(frame, context);  // SHLD-006
  if (renderer_router_) {
    renderer_router_->OnContextReleased(browser, frame, context);
  }
}

bool VeyraApp::OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
                                        CefRefPtr<CefFrame> frame,
                                        CefProcessId source_process,
                                        CefRefPtr<CefProcessMessage> message) {
  // MEM-007: the task manager asks which process runs this frame.
  if (source_process == PID_BROWSER && process_report::HandleQuery(browser, frame, message)) return true;
  // PWD-002: a login the user picked in Veyra's UI, for this frame only.
  if (source_process == PID_BROWSER && HandlePasswordMessage(browser, frame, message)) return true;
  // TRN-004/006: the browser's answers for the page's translation script.
  if (source_process == PID_BROWSER && HandleTranslateMessage(browser, frame, message)) return true;
  // SHLD-006/007: Shields policy, scriptlet rules, content agent, picker.
  if (source_process == PID_BROWSER && HandleShieldsRendererMessage(browser, frame, message)) return true;
  // WS-001: the link preview setting changed.
  if (source_process == PID_BROWSER && HandleLinkPreviewMessage(browser, message)) return true;
  return renderer_router_ && renderer_router_->OnProcessMessageReceived(
                                 browser, frame, source_process, message);
}

}  // namespace veyra
