#include "app/core/veyra_window.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <random>

#include "app/core/error_pages.h"
#include "app/services/diagnostics/log_files.h"
#include "app/core/extension_agent.h"
#include "app/core/extension_popup.h"
#include "app/core/find_bar.h"
#include "app/core/link_preview.h"
#include "app/core/link_preview_renderer.h"
#include "app/core/internal_pages.h"
#include "app/core/palette_window.h"
#include "app/features/wheel/wheel_overlay.h"
#include "app/core/perf_markers.h"
#include "app/core/private_browsing.h"
#include "app/core/profile_hub.h"
#include "app/core/profile_picker.h"
#include "app/core/tab_browser.h"
#include "app/core/tabs/tab_preview.h"
#include "app/core/ui_scheme.h"
#include "app/core/url_input.h"
#include "app/core/veyra_app.h"
#include "app/features/settings/core/settings_schema.h"
#include "app/features/taskmanager/process_report.h"
#include "app/services/commands/custom_shortcuts.h"  // KEY-002
#include "app/services/prefs/prefs.h"
#include "app/services/util/utf8_path.h"
#include "include/base/cef_logging.h"
#include "include/cef_app.h"
#include "include/cef_command_line.h"
#include "include/cef_cookie.h"
#include "include/cef_id_mappers.h"
#include "include/cef_image.h"
#include "include/cef_parser.h"
#include "include/cef_request_context.h"
#include "include/cef_request_context_handler.h"
#include "include/views/cef_box_layout.h"
#include "include/views/cef_display.h"
#include "include/views/cef_fill_layout.h"
#include "include/base/cef_callback.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"
#if VEYRA_TEST_HOOKS
#include "app/core/basics_selftest.h"
#include "app/core/test_fixtures.h"
#endif

namespace veyra {
namespace {

constexpr size_t kMaxQueryBytes = 64 * 1024;
constexpr size_t kMaxWorkspaceQueryBytes = 9 * 1024 * 1024;
constexpr const char* kNewTabUrl = kNewTabPageUrl;

int g_window_count = 0;
int g_next_window_id = 1;
// Tab ids are unique across all windows (features rely on it).
int g_next_tab_id = 1;
// Every live VeyraWindow, in creation order (features see this order).
std::vector<VeyraWindow*>& AllWindows() {
  static std::vector<VeyraWindow*> windows;
  return windows;
}
// Most recently active window (target for adopted browsers).
VeyraWindow* g_active_window = nullptr;
std::vector<CefRefPtr<CefWindow>>& OpenWindows() {
  static std::vector<CefRefPtr<CefWindow>> windows;
  return windows;
}

#if VEYRA_TEST_HOOKS
// Test builds only (SEC-003, audit F7): release builds ignore these switches.
constexpr char kAlloyTabsSwitch[] = "veyra-alloy-tabs";
constexpr char kPrivateTestSwitch[] = "veyra-private-test";
constexpr char kProfileTestSwitch[] = "veyra-profile-test";
constexpr char kTabsTestSwitch[] = "veyra-tabs-test";
#endif

// Window activation order (VeyraWindow::last_active_seq_).
int64_t g_activation_seq = 0;

// ---------------------------------------------------------------------------
// Private browsing (INC-001, INC-002, INC-007)
//
// Every private window's tabs share ONE in-memory request context: Chrome
// style turns a context with an empty cache_path into an off-the-record
// profile of the main profile (cookies, cache, localStorage, IndexedDB,
// service workers, permissions and form data live in memory only). The
// context lives while at least one private window is open; when the last one
// closes, Veyra drops its reference, CEF destroys the off-the-record profile
// with all its data (INC-002), and the next private window gets a new one.

CefRefPtr<CefRequestContext> g_private_context;
int g_private_window_count = 0;

// Chromium's "profile.cookie_controls_mode": 0 allow all, 1 block third-party
// cookies, 2 block third-party cookies in incognito only (Chromium's default,
// which covers this off-the-record profile).
constexpr char kCookieControlsModePref[] = "profile.cookie_controls_mode";

int CookieControlsMode(CefRefPtr<CefRequestContext> context) {
  CefRefPtr<CefValue> value =
      context ? context->GetPreference(kCookieControlsModePref) : nullptr;
  return value && value->GetType() == VTYPE_INT ? value->GetInt() : -1;
}

// The settings feature applies the theme (and the finish) to its profile's context only.
// Private windows follow the light/dark mode of the profile they were opened
// from (the global context by default; not its accent color: Chrome's own UI
// in private tabs keeps the default color, the sidebar shows the private
// tint). Synced when the context is initialized, when a private window opens
// and whenever one is activated, so theme changes reach open private windows.
CefRefPtr<CefRequestContext> g_private_theme_source;

void SyncPrivateColorScheme(CefRefPtr<CefRequestContext> source = nullptr) {
  if (source) g_private_theme_source = source;
  CefRefPtr<CefRequestContext> from = g_private_theme_source
                                          ? g_private_theme_source
                                          : CefRequestContext::GetGlobalContext();
  if (!g_private_context || !from) return;
  // THM-013: and its finish (the private context's pages are served with it).
  SetUiFinish(g_private_context, GetUiFinish(from));
  const cef_color_variant_t mode = from->GetChromeColorSchemeMode();
  if (g_private_context->GetChromeColorSchemeMode() != mode) {
    g_private_context->SetChromeColorScheme(mode, 0);
  }
}

class PrivateContextHandler : public CefRequestContextHandler {
 public:
  void OnRequestContextInitialized(
      CefRefPtr<CefRequestContext> context) override {
    if (context->IsSame(g_private_context)) SyncPrivateColorScheme();
    // CTX-002 / REL-012: the same page defaults as every profile.
    VeyraWindow::ApplyPageDefaults(context);
    // VPN-003: features' settings for private windows (the VPN's proxy), before the first page loads.
    RunPrivateContextHooks(context);
    // INC-007: third-party cookies are always blocked in private windows.
    // Chromium's default (2) already does that for off-the-record profiles;
    // only an explicit "allow all" is overridden, on this context only.
    const int mode = CookieControlsMode(context);
    if (mode == 1 || mode == 2) return;
    CefRefPtr<CefValue> block = CefValue::Create();
    block->SetInt(1);
    CefString error;
    if (!context->CanSetPreference(kCookieControlsModePref) ||
        !context->SetPreference(kCookieControlsModePref, block, error)) {
      LOG(ERROR) << "private: cannot block third-party cookies (mode " << mode
                 << "): " << error.ToString();
    }
  }

 private:
  IMPLEMENT_REFCOUNTING(PrivateContextHandler);
};

CefRefPtr<CefRequestContext> AcquirePrivateContext(
    CefRefPtr<CefRequestContext> theme_source) {
  CEF_REQUIRE_UI_THREAD();
  if (!g_private_context) {
    CefRequestContextSettings settings;  // Empty cache_path: in memory only.
    settings.persist_session_cookies = false;
    g_private_context =
        CefRequestContext::CreateContext(settings, new PrivateContextHandler());
    // Scheme handlers are per context: without this the new tab page (and
    // every veyra:// page) would not load in private windows. Registered
    // right away so it is queued before the first browser of the context.
    if (g_private_context) {
      RegisterUiSchemeHandler(g_private_context, /*mark_private=*/true);
    }
  }
  SyncPrivateColorScheme(theme_source);
  ++g_private_window_count;
  return g_private_context;
}

void ReleasePrivateContext() {
  CEF_REQUIRE_UI_THREAD();
  if (g_private_window_count == 0 || --g_private_window_count > 0) return;
  // Last private window gone (its tab browsers closed before the window was
  // destroyed): drop the context so CEF discards the private profile.
  if (g_private_context) g_private_context->ClearSchemeHandlerFactories();
  g_private_context = nullptr;
  g_private_theme_source = nullptr;
  VLOG(1) << "private: last private window closed, context released";
}

// Delegate for the sidebar view only: Alloy style (lighter); its width is
// the tab panel width (VT-002, app/core/veyra_window_frame.cc).
class UiViewDelegate : public CefBrowserViewDelegate {
 public:
  explicit UiViewDelegate(VeyraWindow* window) : window_(window) {}

  void OnBrowserCreated(CefRefPtr<CefBrowserView> browser_view,
                        CefRefPtr<CefBrowser> browser) override {
    if (window_) window_->SetUiBrowser(browser);
  }
  cef_runtime_style_t GetBrowserRuntimeStyle() override {
    return CEF_RUNTIME_STYLE_ALLOY;
  }
  CefSize GetPreferredSize(CefRefPtr<CefView> view) override {
    // Height must be non-zero: CEF ignores "empty" sizes. The box layout
    // stretches the sidebar to the window height anyway.
    return CefSize(window_ ? window_->SidebarLayoutWidth()
                           : window::kSidebarDefaultWidth,
                   600);
  }

 private:
  VeyraWindow* window_;  // Owns this delegate via ui_view_delegate_.
  IMPLEMENT_REFCOUNTING(UiViewDelegate);
};

// Empty panel that reserves the tab area in the Views layout; the native tab
// container follows its bounds.
class TabAreaDelegate : public CefPanelDelegate {
 public:
  explicit TabAreaDelegate(VeyraWindow* window) : window_(window) {}
  void OnLayoutChanged(CefRefPtr<CefView> view,
                       const CefRect& new_bounds) override {
    if (window_) window_->OnTabAreaLayoutChanged();
  }

 private:
  VeyraWindow* window_;  // The window owns the panel and outlives it.
  IMPLEMENT_REFCOUNTING(TabAreaDelegate);
};

// Loads branding PNGs from resources/icons into a multi-resolution image.
CefRefPtr<CefImage> LoadIcon(
    std::initializer_list<std::pair<float, const char*>> files) {
  CefRefPtr<CefImage> image = CefImage::CreateImage();
  const std::string dir = AppResourceDir() + "/icons/";
  for (const auto& [scale, name] : files) {
    std::ifstream in(dir + name, std::ios::binary);
    if (!in) continue;
    const std::string bytes((std::istreambuf_iterator<char>(in)),
                            std::istreambuf_iterator<char>());
    image->AddPNG(scale, bytes.data(), bytes.size());
  }
  return image->IsEmpty() ? nullptr : image;
}

bool IsSecureUrl(const std::string& url) {
  return url.rfind("https://", 0) == 0 || url.rfind("veyra://", 0) == 0;
}

}  // namespace

// static
void VeyraWindow::Create(std::vector<std::string> urls, int active_index,
                         bool is_private, int64_t profile_id) {
  CEF_REQUIRE_UI_THREAD();
  CefWindow::CreateTopLevelWindow(
      new VeyraWindow(std::move(urls), active_index, is_private, profile_id));
}

// static
VeyraWindow* VeyraWindow::NormalWindowOf(BrowserProfile* profile) {
  VeyraWindow* best = nullptr;
  for (VeyraWindow* w : AllWindows()) {
    if (w->profile_ != profile || w->is_private_ || !w->window_ || w->closing_) {
      continue;
    }
    if (!best || w->last_active_seq_ > best->last_active_seq_) best = w;
  }
  return best;
}

// static
VeyraWindow* VeyraWindow::FromId(int window_id) {
  for (VeyraWindow* w : AllWindows()) {
    if (w->window_id_ == window_id) return w;
  }
  return nullptr;
}

// static
bool VeyraWindow::FocusProfileWindow(BrowserProfile* profile) {
  VeyraWindow* best = NormalWindowOf(profile);
  if (!best) return false;
  if (best->window_->IsMinimized()) best->window_->Restore();
  best->window_->Activate();
  return true;
}

// static
void VeyraWindow::CloseProfileWindows(BrowserProfile* profile) {
  const auto windows = AllWindows();  // Copy: closing mutates the list.
  for (VeyraWindow* w : windows) {
    if (w->profile_ == profile && w->window_ && !w->closing_) w->window_->Close();
  }
}

// static
void VeyraWindow::OnProfilesChanged() {
  for (VeyraWindow* w : AllWindows()) {
    w->UpdateWindowTitle();
    w->PushState();
    w->BroadcastEvent("profiles.changed", CefDictionaryValue::Create());
  }
}

// static
void VeyraWindow::QuitIfIdle() {
  ProfileHub& hub = ProfileHub::Get();
  if (hub.TotalWindowCount() > 0 || ProfilePicker::IsOpen()) return;
  // The last window closed (its last tab, its close button, Cmd+Shift+W):
  // Veyra quits, on macOS too unless the user turned on "Keep Veyra running
  // when its last window closes" (Settings > On startup). Then the app stays
  // in the Dock without a window (its profiles already unloaded, the session
  // saved) until Quit (Cmd+Q, Dock > Quit, logout), which calls CloseAll and
  // ends up here with quitting() set.
  if (!hub.quitting() && hub.KeepRunningWithoutWindows()) {
    LOG(WARNING) << "Last window closed: Veyra keeps running without a window (macOS setting)";
    return;
  }
  // Every profile's features finish their writes before CEF shuts down.
  hub.Shutdown();
  // A feature's hidden browser (veyra_app.h) is still closing: its
  // OnBeforeClose calls back here. CEF must not shut down with it alive.
  wheel::Overlay::Get().Shutdown();  // Its off-screen browser closes too (UI-060).
  if (WaitForBackgroundBrowsers()) return;
#if VEYRA_TEST_HOOKS
  test_fixtures::Stop();  // The test-only loopback server, if any (TST-004).
#endif
  CefQuitMessageLoop();
}

// static
bool VeyraWindow::IsPrivateContext(CefRefPtr<CefRequestContext> context) {
  return context && !context->IsGlobal() && context->GetCachePath().empty();
}

// static
void VeyraWindow::CloseAll() {
  CEF_REQUIRE_UI_THREAD();
  // Every window closes now: features keep the whole session, not just the
  // last window to close, and every profile with windows is restored at the
  // next start.
  ProfileHub::Get().OnQuitRequested();
  ProfilePicker::CloseCurrent();
  const auto windows = OpenWindows();  // Copy: Close() mutates the list.
  for (const auto& window : windows) window->Close();
  // No window to wait for (macOS, running without a window): quit now.
  if (windows.empty()) QuitIfIdle();
}

// static
bool VeyraWindow::OpenUrlInActiveWindow(const std::string& url,
                                        CefRefPtr<CefRequestContext> context) {
  CEF_REQUIRE_UI_THREAD();
  if (url.empty() || IsVeyraUrl(url)) return false;
  // Most recently active window of the same kind: a private page must never
  // open in a normal window (it would be recorded) and vice versa, and a
  // profile's page stays in that profile (PRF-001).
  const bool is_private = IsPrivateContext(context);
  BrowserProfile* profile = nullptr;
  if (!is_private) {
    profile = context ? ProfileHub::Get().ForContext(context)
                      : ProfileHub::Get().Default();
    if (!profile) return false;
  }
  VeyraWindow* win = nullptr;
  for (VeyraWindow* w : AllWindows()) {
    if (w->is_private_ != is_private || !w->window_ || w->closing_) continue;
    if (!is_private && w->profile_ != profile) continue;
    if (!win || w->last_active_seq_ > win->last_active_seq_) win = w;
  }
  if (!win) return false;
  win->NewTab(url, /*activate=*/true);
  win->window_->Activate();
  // Extensions open pages like this right after being installed.
  win->ScheduleExtensionRescan();
  return true;
}

// static
bool VeyraWindow::HasActiveWindow() {
  CEF_REQUIRE_UI_THREAD();
  return g_active_window && g_active_window->window_ && !g_active_window->closing_;
}

// static
bool VeyraWindow::ActiveWindowInfo(bool* is_private, std::string* data_dir) {
  CEF_REQUIRE_UI_THREAD();
  if (!HasActiveWindow()) return false;
  if (is_private) *is_private = g_active_window->is_private_;
  if (data_dir) *data_dir = g_active_window->profile_ ? g_active_window->profile_->data_dir() : std::string();
  return true;
}

// static
bool VeyraWindow::RunCommandInActiveWindow(const std::string& id) {
  CEF_REQUIRE_UI_THREAD();
  if (!HasActiveWindow()) return false;
  // A reference: the command may close the window.
  CefRefPtr<VeyraWindow> win(g_active_window);
  return win->RunCommand(id);
}

// static
void VeyraWindow::OpenExternalUrls(const std::vector<std::string>& urls,
                                   int64_t profile_id, bool is_private,
                                   bool new_window) {
  CEF_REQUIRE_UI_THREAD();
  ProfileHub& hub = ProfileHub::Get();
  BrowserProfile* profile =
      hub.Find(profile_id > 0 ? profile_id : profiles::kDefaultProfileId);
  if (!profile || !profile->entry() || profile->pending_delete()) {
    profile = hub.Default();
  }
  if (!profile) return;
  VeyraWindow* win = nullptr;
  if (!new_window && !urls.empty()) {
    for (VeyraWindow* w : AllWindows()) {
      if (w->profile_ != profile || w->is_private_ != is_private ||
          !w->window_ || w->closing_) {
        continue;
      }
      if (!win || w->last_active_seq_ > win->last_active_seq_) win = w;
    }
  }
  if (!win) {
    Create(urls, 0, is_private, profile->id());
    return;
  }
  for (size_t i = 0; i < urls.size(); ++i) win->NewTab(urls[i], i == 0);
  if (win->window_->IsMinimized()) win->window_->Restore();
  win->window_->Activate();
}

void VeyraWindow::OnWindowActivationChanged(CefRefPtr<CefWindow> window,
                                            bool active) {
  if (platform::TabsAreOwnWindows()) {
    // A click into the page makes the tab's own window key: this window
    // resigns, yet the user did not leave it (macOS Chrome-style tabs).
    CefPostTask(TID_UI, base::BindOnce(&VeyraWindow::OnFamilyActivationChanged, CefRefPtr<VeyraWindow>(this)));
    return;
  }
  ApplyActivation(active);
}

bool VeyraWindow::WindowIsActive() const {
  if (!window_) return false;
  return window_->IsActive() || platform::TabWindowHasKeys(window_->GetWindowHandle());
}

void VeyraWindow::OnFamilyActivationChanged() {
  if (!window_ || closing_) return;
  const bool active = WindowIsActive();
  if (active == family_active_) {
    UpdateChromeColors();
    return;
  }
  ApplyActivation(active);
}

void VeyraWindow::ApplyActivation(bool active) {
  family_active_ = active;
  if (active) {
    g_active_window = this;
    last_active_seq_ = ++g_activation_seq;
    if (is_private_) SyncPrivateColorScheme(profile_->context());
    RefreshExtensions(/*force=*/false);
    OnShortcutsActivation(true);  // KEY-002: the menu bar shows this profile's shortcuts.
  } else if (!sidebarnav_test_ || nav_test_deactivating_) {
    OnShortcutsActivation(false);  // KEY-002: an open shortcut recorder ends.
    // Another window got the focus. (--veyra-sidebarnav-test sends its own
    // deactivation; the desktop's come at random during a test run.)
    DismissSidebarPopups("deactivate");
    wheel::Overlay::Get().CancelForWindow(window_id_);
  }
  UpdateChromeColors();  // Inactive windows dim their caption.
  NoteGhostFocus(active);  // TAB-017: its active tab is in use while focused.
}

VeyraWindow::VeyraWindow(std::vector<std::string> urls, int active_index,
                         bool is_private, int64_t profile_id)
    : window_id_(g_next_window_id++),
      initial_urls_(std::move(urls)),
      initial_active_index_(active_index),
      is_private_(is_private) {
  // The profile is loaded (features started) before its first window, and
  // counted from now on so it cannot unload while this window is created.
  ProfileHub& hub = ProfileHub::Get();
  profile_ = hub.EnsureLoaded(profile_id > 0 ? profile_id
                                             : profiles::kDefaultProfileId);
  if (!profile_) profile_ = hub.EnsureLoaded(profiles::kDefaultProfileId);
  hub.OnWindowOpened(profile_, is_private_);
  profile_dir_ = profile_->cache_path();
  // Taken before any tab exists; released in OnWindowDestroyed.
  if (is_private_) {
    request_context_ = AcquirePrivateContext(profile_->context());
  } else {
    request_context_ = profile_->tab_context();
  }
  router_ = CefMessageRouterBrowserSide::Create(UiBridgeConfig());
  router_->AddHandler(this, /*first=*/true);
  LiveWindows().push_back(this);
#if VEYRA_TEST_HOOKS
  // Test builds: Alloy-style tabs (on macOS hosted in the container as before
  // Chrome-style tabs got their own windows, ADR-0002 "macOS").
  alloy_tabs_ =
      CefCommandLine::GetGlobalCommandLine()->HasSwitch(kAlloyTabsSwitch);
#endif
  if (!platform::TabWindowsCanBeChromeStyle()) alloy_tabs_ = true;
  // Every feature's request handler (Shields, privacy, ...) sees every tab
  // request, chained in feature-name order.
  std::vector<CefRefPtr<CefResourceRequestHandler>> request_handlers;
  Features().ForEach([this, &request_handlers](Feature& f) {
    if (!download_handler_) download_handler_ = f.GetDownloadHandler();
    request_handlers.push_back(f.GetResourceRequestHandler());
  });
  resource_request_handler_ = CombineResourceRequestHandlers(std::move(request_handlers));
}

VeyraWindow::~VeyraWindow() {
  auto& live = LiveWindows();
  live.erase(std::remove(live.begin(), live.end(), this), live.end());
}

CefRefPtr<CefDownloadHandler> VeyraWindow::GetDownloadHandler() {
  if (download_handler_) return download_handler_;
  return this;
}

FeatureRegistry& VeyraWindow::Features() { return profile_->features(); }

std::string VeyraWindow::Resolve(std::string_view text, bool force_search) const {
  // Typed text searches with this window's profile's engine (OMN-005);
  // keywords ("yt cats") first (OMN-006).
  return force_search ? ResolveSearchInput(text, profile_->search())
                      : ResolveNavigationInput(text, profile_->search());
}

// ---------------------------------------------------------------------------
// Window

void VeyraWindow::OnWindowCreated(CefRefPtr<CefWindow> window) {
  window_ = window;
  OnShortcutsChanged();  // KEY-002: the menu bar's table, also before any window has the focus.
  // AGT: a window opened behind the user's window is not the one they use (until they activate it).
  if (!in_background_) {
    g_active_window = this;
    last_active_seq_ = ++g_activation_seq;
  }
  ++g_window_count;
  AllWindows().push_back(this);
  OpenWindows().push_back(window);
  UpdateWindowTitle();
  EnsureWheelInput();  // UI-060 (Windows: the hold detection).
  // Fold mark for the title bar (16 px) and taskbar / Alt+Tab (32+ px).
  if (auto icon = LoadIcon({{1.0f, "icon-16.png"}, {2.0f, "icon-32.png"}})) {
    window_->SetWindowIcon(icon);
  }
  if (auto app_icon = LoadIcon({{1.0f, "icon-32.png"}, {8.0f, "icon-256.png"}})) {
    window_->SetWindowAppIcon(app_icon);
  }

  CefBrowserSettings settings;
  ui_view_delegate_ = new UiViewDelegate(this);
  ui_view_ = CefBrowserView::CreateBrowserView(this, kUiStartUrl, settings,
                                               nullptr, nullptr,
                                               ui_view_delegate_);
  tab_area_ = CefPanel::CreatePanel(new TabAreaDelegate(this));
  // Sidebar | (title strip / tab area), WIN-002 / VT-002.
  BuildChromeLayout();
  ApplyAutoHidePrefs();  // VT-006: before the first paint.
  // Veyra's own title area before the first paint where the handle exists
  // already (else right after showing).
  InstallFrame();

  if (in_background_) platform::SetShowWithoutActivating(window_->GetWindowHandle(), true);
  window_->Show();
  if (in_background_) platform::SetShowWithoutActivating(window_->GetWindowHandle(), false);
  perf::Mark("window_shown");  // PERF-001 milestone (only with --veyra-perf-markers).
  InstallFrame();
  window_->Layout();
  // PRF-004: windows of other profiles get their own taskbar group.
  if (!profile_->is_default()) {
    if (const profiles::Profile* entry = profile_->entry()) {
      platform::SetWindowAppUserModelId(window_->GetWindowHandle(),
                                        "Veyra.Browser.Profile." + entry->dir);
    }
  }
  // The native container needs the top-level window handle (valid once shown).
  tab_container_ = platform::TabContainer::Create(window_->GetWindowHandle());
  if (!tab_container_) {
    LOG(ERROR) << "Native tab hosting is not available on this platform yet";
  }
  OnTabAreaLayoutChanged();
  // SES-001: a window saved with its sidebar hidden (Ctrl/Cmd+Shift+E).
  if (initial_sidebar_hidden_ && !is_private_) {
    sidebar_hidden_ = true;
    SetSidebarVisible(false);
  }
  // WIN-004: a window saved in full screen comes back in full screen: the
  // system's (macOS green button, the sidebar stays) or Veyra's own.
  if (initial_show_state_ == window::ShowState::kFullscreen && !fullscreen_) {
    if (initial_system_fullscreen_) {
      window_->SetFullscreen(true);
    } else {
      ToggleFullscreen();
    }
  }

  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  // Restored, feature-opened or moved tabs: the URLs come from Veyra itself.
  OpenInitialTabs();
  // Tests and scripts can open a page directly (no typing needed).
  std::string start_url = kNewTabUrl;
  if (!tabs_.empty()) {
    // Already populated above.
  } else if (cl->HasSwitch("veyra-start-url")) {
    const std::string resolved =
        Resolve(cl->GetSwitchValue("veyra-start-url").ToString());
    if (!resolved.empty() && !IsUiUrl(resolved)) start_url = resolved;
  }
  if (tabs_.empty()) NewTab(start_url, /*activate=*/true);
  // Extra background tabs for tests: --veyra-start-urls=url1|url2|...
  if (g_window_count == 1 && cl->HasSwitch("veyra-start-urls")) {
    const std::string list = cl->GetSwitchValue("veyra-start-urls").ToString();
    size_t pos = 0;
    while (pos <= list.size()) {
      const size_t end = std::min(list.find('|', pos), list.size());
      const std::string url = Resolve(list.substr(pos, end - pos));
      if (!url.empty() && !IsUiUrl(url)) NewTab(url, /*activate=*/false);
      pos = end + 1;
    }
  }
  // SES-001: a window restored with its tab panel hidden or in Veyra's full
  // screen keeps the panel hidden (the address field would show it again):
  // the page gets the keys there.
  if (sidebar_hidden_ || fullscreen_) {
    FocusActiveTab();
  } else {
    FocusAddressField();
  }
#if VEYRA_TEST_HOOKS
  if (cl->HasSwitch("veyra-self-test")) {
    LOG(WARNING) << "SELFTEST start";
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunSelfTestStep,
                                      CefRefPtr<VeyraWindow>(this), 0),
                       4000);
  }
  if (cl->HasSwitch(kPrivateTestSwitch) && !is_private_ && g_window_count == 1) {
    LOG(WARNING) << "PRIVATETEST start";
    // Let the normal window and the features finish their startup writes
    // (session saves are debounced by up to 5 s) before the first snapshot.
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunPrivateTestStep,
                                      CefRefPtr<VeyraWindow>(this), 0),
                       10000);
  }
  if (cl->HasSwitch(kTabsTestSwitch) && !is_private_ && g_window_count == 1) {
    LOG(WARNING) << "TABSTEST start";
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunTabsTestStep,
                                      CefRefPtr<VeyraWindow>(this), 0),
                       3000);
  }
  // Sleeping tabs (app/core/memory_selftest.cc).
  if (cl->HasSwitch("veyra-memory-test") && !is_private_ && g_window_count == 1) {
    LOG(WARNING) << "MEMTEST start";
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunMemoryTestStep,
                                      CefRefPtr<VeyraWindow>(this), 0),
                       3000);
  }
  ReportPlacement();
  if (cl->HasSwitch("veyra-window-test") && !is_private_ && g_window_count == 1) {
    window_test_phase_ = cl->GetSwitchValue("veyra-window-test").ToString();
    LOG(WARNING) << "WINDOWTEST start " << window_test_phase_;
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunWindowTestStep,
                                      CefRefPtr<VeyraWindow>(this), 0),
                       3000);
  }
  // Page full screen and minimize/restore layout (app/core/fullscreen_selftest.cc).
  if (cl->HasSwitch("veyra-fullscreen-test") && !is_private_ && g_window_count == 1) {
    LOG(WARNING) << "FSTEST start";
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunFullscreenTestStep,
                                      CefRefPtr<VeyraWindow>(this), 0),
                       3000);
  }
  if (cl->HasSwitch(kProfileTestSwitch) && !is_private_ && g_window_count == 1) {
    LOG(WARNING) << "PROFILETEST start";
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunProfileTestStep,
                                      CefRefPtr<VeyraWindow>(this), 0),
                       3000);
  }
  // Command palette tests and screenshots (app/core/palette_selftest.cc).
  const bool palette_test = cl->HasSwitch("veyra-palette-test") && !is_private_ &&
                            g_window_count == 1;
  const bool open_palette = cl->HasSwitch("veyra-open-palette") &&
                            (is_private_ || g_window_count == 1);
  if (palette_test || open_palette) {
    if (palette_test) LOG(WARNING) << "PALETTETEST start";
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunPaletteTestStep,
                                      CefRefPtr<VeyraWindow>(this),
                                      palette_test ? 0 : (is_private_ ? 101 : 100)),
                       3000);
  }
  // Bookmarks bar (app/core/bookmarks_bar_selftest.cc).
  if (cl->HasSwitch("veyra-bookmarksbar-test") && !is_private_ && g_window_count == 1) {
    bookmarks_bar_test_phase_ = cl->GetSwitchValue("veyra-bookmarksbar-test").ToString();
    LOG(WARNING) << "BARTEST start " << bookmarks_bar_test_phase_;
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunBookmarksBarTestStep,
                                      CefRefPtr<VeyraWindow>(this), 0),
                       3000);
  }
  // Sidebar menus, history menus, recently closed (app/core/sidebarnav_selftest.cc).
  if (cl->HasSwitch("veyra-sidebarnav-test") && !is_private_ && g_window_count == 1) {
    sidebarnav_test_ = true;
    LOG(WARNING) << "NAVTEST start " << cl->GetSwitchValue("veyra-sidebarnav-test").ToString();
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunSidebarNavTestStep,
                                      CefRefPtr<VeyraWindow>(this), 0),
                       3000);
  }
  // Omnibox keywords and suggestions (app/core/omnibox_selftest.cc).
  StartOmniboxTestIfRequested();
  // Page basics (app/core/basics_selftest.cc).
  if (cl->HasSwitch("veyra-basics-test") && !is_private_ && g_window_count == 1) {
    LOG(WARNING) << "BASICSTEST start";
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunBasicsTestStep,
                                      CefRefPtr<VeyraWindow>(this), 0),
                       3000);
  }
  // Reliability and diagnostics (app/core/reliability_selftest.cc).
  if (cl->HasSwitch("veyra-reliability-test") && !is_private_ && g_window_count == 1) {
    LOG(WARNING) << "RELTEST start";
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunReliabilityTestStep,
                                      CefRefPtr<VeyraWindow>(this), 0),
                       3000);
  }
  // Extension popups (app/core/extension_popup_selftest.cc).
  if (cl->HasSwitch("veyra-extpopup-test") && !is_private_ && g_window_count == 1) {
    LOG(WARNING) << "EXTPOPUPTEST start";
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunExtPopupTestStep,
                                      CefRefPtr<VeyraWindow>(this), 0),
                       3000);
  }
  // Closing the last tab / window (app/core/lasttab_selftest.cc).
  if (cl->HasSwitch("veyra-lasttab-test") && !is_private_ && g_window_count == 1) {
    LOG(WARNING) << "LASTTABTEST start";
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunLastTabTestStep,
                                      CefRefPtr<VeyraWindow>(this), 0),
                       3000);
  }
  // Closing a tab with a page popup shown (app/core/popupclose_selftest.cc).
  if (cl->HasSwitch("veyra-popupclose-test") && !is_private_ && g_window_count == 1) {
    LOG(WARNING) << "POPUPCLOSETEST start";
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunPopupCloseTestStep,
                                      CefRefPtr<VeyraWindow>(this), 0),
                       3000);
  }
  // Plain link clicks (TAB-015, app/core/linkopen_selftest.cc).
  if (cl->HasSwitch("veyra-linkopen-test") && !is_private_ && g_window_count == 1) {
    LOG(WARNING) << "LINKTEST start";
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunLinkOpenTestStep,
                                      CefRefPtr<VeyraWindow>(this), 0),
                       3000);
  }
  // Latency measurements (app/core/perf_selftest.cc).
  if (cl->HasSwitch("veyra-perf-test") && !is_private_ && g_window_count == 1) {
    LOG(WARNING) << "PERFTEST start";
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunPerfTestStep,
                                      CefRefPtr<VeyraWindow>(this), 0),
                       3000);
  }
#if defined(OS_MAC)
  // Real AppKit input routing (app/core/mac_input_selftest.cc).
  if (cl->HasSwitch("veyra-mac-input-test") && !is_private_ && g_window_count == 1) {
    LOG(WARNING) << "MACINPUTTEST start";
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunMacInputTestStep,
                                      CefRefPtr<VeyraWindow>(this), 0),
                       3000);
  }
#endif
#endif  // VEYRA_TEST_HOOKS
}

#if VEYRA_TEST_HOOKS
bool VeyraWindow::CheckTabsForSelfTest(const char* label,
                                       size_t expected_tabs) {
  size_t open = 0, visible = 0;
  bool ok = true;
  const CefSize area = tab_container_ ? tab_container_->size() : CefSize();
  for (const auto& tab : tabs_) {
    if (tab->closing) continue;
    ++open;
    const CefWindowHandle h =
        tab->browser ? tab->browser->GetHost()->GetWindowHandle() : nullptr;
    const bool shown = platform::IsTabWindowVisible(h);
    const CefSize size = platform::TabWindowSize(h);
    visible += shown ? 1 : 0;
    LOG(WARNING) << "SELFTEST " << label << " tab " << tab->id
                 << (tab->id == active_tab_id_ ? " [active]" : "")
                 << " created=" << (tab->browser ? 1 : 0)
                 << " visible=" << shown << " size=" << size.width << "x"
                 << size.height << " area=" << area.width << "x"
                 << area.height << " title=" << tab->title;
    if (!tab->browser) ok = false;
    if (shown != (tab->id == active_tab_id_)) ok = false;
    if (shown && (size.width != area.width || size.height != area.height)) {
      ok = false;
    }
  }
  if (open != expected_tabs || visible != 1) ok = false;
  // A minimized window has no real layout (tab area 0 px): report, don't judge.
  if (window_ && window_->IsMinimized()) {
    LOG(WARNING) << "SELFTEST " << label << " SKIP window minimized";
    return true;
  }
  LOG(WARNING) << "SELFTEST " << label << (ok ? " PASS" : " FAIL")
               << " open=" << open << " visible=" << visible
               << " expected_open=" << expected_tabs;
  return ok;
}

void VeyraWindow::RunSelfTestStep(int step) {
  if (!window_) return;
  int next_delay_ms = 2500;
  switch (step) {
    case 0: {  // One foreground and one background tab.
      // A real HTTP page from the loopback fixture server (TST-004: no
      // external site); wait for it to listen (it starts with the app).
      static int fixture_polls = 0;
      const std::string fixture = test_fixtures::BaseUrl();
      if (fixture.empty() && ++fixture_polls < 40) {
        CefPostDelayedTask(TID_UI,
                           base::BindOnce(&VeyraWindow::RunSelfTestStep,
                                          CefRefPtr<VeyraWindow>(this), 0),
                           250);
        return;
      }
      LOG(WARNING) << "SELFTEST fixture-server " << (fixture.empty() ? "FAIL" : "PASS") << " "
                   << fixture;
      // REL-007: --veyra-self-test=<token> (a-z0-9, 8-64) puts the token in
      // the page's URL and a cookie name; tests/privacy/selftest_offline.ps1
      // then checks that the debug log never contains it.
      std::string page = "/page?title=SelfTest";
      const std::string token =
          CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("veyra-self-test").ToString();
      if (token.size() >= 8 && token.size() <= 64 &&
          std::all_of(token.begin(), token.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
          })) {
        page += "&veyra_log_token=" + token + "&cookie=vlc_" + token;
      }
      NewTab(fixture.empty() ? std::string("about:blank") : fixture + page,
             /*activate=*/true);
      NewTab("data:text/html,<title>Third</title><h1>Third tab</h1>",
             /*activate=*/false);
      next_delay_ms = 4000;
      break;
    }
    case 1:
      CheckTabsForSelfTest("after-open", 3);
      if (!tabs_.empty()) ActivateTab(tabs_.front()->id);
      break;
    case 2:
      CheckTabsForSelfTest("after-activate-first", 3);
      CloseTab(active_tab_id_);
      break;
    case 3: {
      CheckTabsForSelfTest("after-close-active", 2);
      const CefRect b = window_->GetBounds();
      window_->SetBounds(CefRect(b.x, b.y, b.width - 200, b.height - 100));
      break;
    }
    case 4:
      CheckTabsForSelfTest("after-resize", 2);
      ToggleDevTools();  // F12 path (PG-005).
      next_delay_ms = 3000;
      break;
    case 5: {
      Tab* active = ActiveTab();
      const bool open = active && active->browser &&
                        active->browser->GetHost()->HasDevTools();
      LOG(WARNING) << "SELFTEST devtools " << (open ? "PASS" : "FAIL")
                   << " open=" << open;
      if (open) active->browser->GetHost()->CloseDevTools();
      // Main menu zoom (UI-050): in, then reset, on the active tab.
      if (active && active->browser) {
        CefRefPtr<CefBrowserHost> host = active->browser->GetHost();
        ZoomActiveTab(+1);
        const double zoomed = host->GetZoomLevel();
        ZoomActiveTab(0);
        const double reset = host->GetZoomLevel();
        const bool ok = zoomed > 0.0 && reset == 0.0;
        LOG(WARNING) << "SELFTEST zoom " << (ok ? "PASS" : "FAIL")
                     << " zoomed=" << zoomed << " reset=" << reset;
        const int find_id = cef_id_for_command_id_name("IDC_FIND");
        LOG(WARNING) << "SELFTEST find info can_execute="
                     << (find_id > 0 && host->CanExecuteChromeCommand(find_id));
      }
      break;
    }
    case 6:  // Error pages (UI-040); continues with step 7.
      RunErrorPageSelfTestStep(0, 7);
      return;
    case 7:  // Ctrl+T: the address field must keep the keys (NTP-002).
      RunCommand("tab.new");
      next_delay_ms = 3000;  // Created, loaded, and past the late refocus.
      break;
    case 8: {
#if defined(OS_WIN)
      const Tab* active = ActiveTab();
      const bool loaded = active && active->browser && !active->loading;
      const bool in_sidebar =
          ui_browser_ && platform::KeyboardFocusIsWithin(ui_browser_->GetHost()->GetWindowHandle());
      const bool in_tab =
          active && active->browser &&
          platform::KeyboardFocusIsWithin(active->browser->GetHost()->GetWindowHandle());
      // Only meaningful while this window is the foreground window (a test run
      // in the background has no keyboard focus at all): report it as info then.
      const bool foreground = in_sidebar || in_tab;
      LOG(WARNING) << "SELFTEST new-tab-address-focus "
                   << (!foreground ? "INFO (window not focused)"
                                   : (loaded && in_sidebar && !in_tab ? "PASS" : "FAIL"))
                   << " loaded=" << loaded << " sidebar=" << in_sidebar << " tab=" << in_tab;
#endif
      break;
    }
    case 9:  // The user clicked into the page: the tab's window has the keys.
      FocusActiveTab();
      next_delay_ms = 800;
      break;
    case 10:
    case 11: {
#if defined(OS_WIN)
      const Tab* active = ActiveTab();
      const bool tab_keys =
          active && active->browser &&
          platform::KeyboardFocusIsWithin(active->browser->GetHost()->GetWindowHandle());
      if (step == 10) {
        // Before ui.focus existed, a sidebar click only did this (views focus).
        LOG(WARNING) << "SELFTEST sidebar-click-focus info page_has_keys_before=" << tab_keys;
        if (ui_view_) ui_view_->RequestFocus();
        if (ui_browser_) ui_browser_->GetHost()->SetFocus(true);
        CefPostDelayedTask(TID_UI,
                           base::BindOnce(
                               [](CefRefPtr<VeyraWindow> self) {
                                 const Tab* t = self->ActiveTab();
                                 const bool still =
                                     t && t->browser &&
                                     platform::KeyboardFocusIsWithin(
                                         t->browser->GetHost()->GetWindowHandle());
                                 LOG(WARNING) << "SELFTEST sidebar-click-focus info views_only_page_keeps_keys="
                                              << still;
                                 self->FocusSidebar();  // What ui.focus does now.
                               },
                               CefRefPtr<VeyraWindow>(this)),
                           500);
        next_delay_ms = 1200;
        break;
      }
      LOG(WARNING) << "SELFTEST sidebar-click-focus " << (!tab_keys ? "PASS" : "FAIL")
                   << " page_has_keys=" << tab_keys;
#endif
      break;
    }
    case 12:
      LOG(WARNING) << "SELFTEST closing window";
      window_->Close();
      return;
    default:
      return;
  }
  CefPostDelayedTask(TID_UI,
                     base::BindOnce(&VeyraWindow::RunSelfTestStep,
                                    CefRefPtr<VeyraWindow>(this), step + 1),
                     next_delay_ms);
}

// ---------------------------------------------------------------------------
// --veyra-private-test (INC-001, INC-002, INC-003, INC-007)
//
// From the first normal window: snapshot the user data directory, open a
// private window on a page that writes a cookie, localStorage,
// sessionStorage, IndexedDB and Cache Storage under a unique token, check the
// data exists in memory and that the new tab page works in the private
// window, close it, then check that the private context is gone, that no
// file was added/changed/removed and that no file contains the token
// (history.db and session.db included). A second private window must start
// with a fresh, empty context. Result: "PRIVATETEST RESULT PASS|FAIL" in the
// debug log; tests/privacy/private_disk_diff.ps1 runs it and also scans the
// profile for the token after the app has quit.

namespace {

struct PrivateTestState {
  std::string token;
  std::filesystem::path root;  // User data root (profile dir + Local State).
  DirSnapshot before;
  FlatJson local_state_before;
  bool ok = true;
  int polls = 0;
  bool cookie_found = false;  // Written by the cookie visitor.
  bool ntp_marked = false;    // Written by the source visitor.
};

PrivateTestState& PrivateTest() {
  static PrivateTestState state;
  return state;
}

// The debug log changes during the run, so it is never diffed here;
// tests/privacy/selftest_offline.ps1 checks it for the token after exit
// (REL-007: URLs are redacted at the default level).
const std::vector<std::string>& PrivateTestExcludes() {
  static const std::vector<std::string> kExclude = {"veyra_debug.log"};
  return kExclude;
}

void PrivateTestCheck(const char* what, bool ok, const std::string& detail = {}) {
  LOG(WARNING) << "PRIVATETEST " << what << (ok ? " PASS" : " FAIL")
               << (detail.empty() ? "" : " ") << detail;
  if (!ok) PrivateTest().ok = false;
}

void FlattenJson(CefRefPtr<CefValue> value, const std::string& prefix,
                 FlatJson& out) {
  if (value->GetType() == VTYPE_DICTIONARY) {
    CefRefPtr<CefDictionaryValue> dict = value->GetDictionary();
    CefDictionaryValue::KeyList keys;
    dict->GetKeys(keys);
    for (const CefString& key : keys) {
      FlattenJson(dict->GetValue(key),
                  prefix.empty() ? key.ToString() : prefix + "." + key.ToString(),
                  out);
    }
    return;
  }
  out[prefix] = CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
}

FlatJson ReadFlatJson(const std::filesystem::path& file) {
  FlatJson out;
  std::ifstream in(file, std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(in)),
                         std::istreambuf_iterator<char>());
  if (CefRefPtr<CefValue> value = CefParseJSON(text, JSON_PARSER_RFC)) {
    FlattenJson(value, std::string(), out);
  }
  return out;
}

class TokenCookieVisitor : public CefCookieVisitor {
 public:
  bool Visit(const CefCookie& cookie, int, int, bool&) override {
    if (CefString(&cookie.name).ToString().find(PrivateTest().token) !=
        std::string::npos) {
      PrivateTest().cookie_found = true;
    }
    return true;
  }

 private:
  IMPLEMENT_REFCOUNTING(TokenCookieVisitor);
};

class PrivateMarkerVisitor : public CefStringVisitor {
 public:
  void Visit(const CefString& source) override {
    const std::string html = source.ToString();
    PrivateTest().ntp_marked = html.find("data-private") != std::string::npos &&
                               html.find("id=\"app\"") != std::string::npos;
  }

 private:
  IMPLEMENT_REFCOUNTING(PrivateMarkerVisitor);
};

}  // namespace

void VeyraWindow::RunPrivateTestStep(int step) {
  if (!window_ || closing_) return;
  PrivateTestState& t = PrivateTest();
  auto next = [this](int s, int delay_ms) {
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunPrivateTestStep,
                                      CefRefPtr<VeyraWindow>(this), s),
                       delay_ms);
  };
  auto private_window = []() -> VeyraWindow* {
    for (VeyraWindow* w : AllWindows()) {
      if (w->is_private_ && w->window_ && !w->closing_) return w;
    }
    return nullptr;
  };
  // Loopback fixture page (TST-004): real HTTP through the network stack,
  // with a Set-Cookie header and a cacheable response, so the network
  // cookie path and the HTTP cache are exercised too (INC-001).
  auto test_url = [&t]() {
    return test_fixtures::BaseUrl() + "/page?title=PrivateTest&veyra_private_test=" + t.token +
           "&cookie=vptnet_" + t.token;
  };
  auto is_fixture = [](const std::string& url) {
    const std::string base = test_fixtures::BaseUrl();
    return !base.empty() && url.rfind(base + "/", 0) == 0;
  };

  switch (step) {
    case 0: {  // Snapshot, then open the private window.
      if (test_fixtures::BaseUrl().empty() && ++t.polls < 40) {
        next(0, 250);  // The fixture server starts with the app.
        return;
      }
      PrivateTestCheck("fixture-server", !test_fixtures::BaseUrl().empty(),
                       test_fixtures::BaseUrl());
      t.polls = 0;
      std::string token = CefCommandLine::GetGlobalCommandLine()
                              ->GetSwitchValue(kPrivateTestSwitch)
                              .ToString();
      const bool valid =
          token.size() >= 8 && token.size() <= 64 &&
          std::all_of(token.begin(), token.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
          });
      if (!valid) {
        std::mt19937_64 rng(std::random_device{}());
        char buf[24];
        snprintf(buf, sizeof(buf), "vpt%016llx",
                 static_cast<unsigned long long>(rng()));
        token = buf;
      }
      t.token = token;
      if (profile_dir_.empty()) {
        PrivateTestCheck("setup", false, "no profile directory");
        next(9, 0);
        return;
      }
      t.root = veyra::PathFromUtf8(profile_dir_).parent_path();
      t.before = SnapshotDirectory(t.root, PrivateTestExcludes());
      t.local_state_before = ReadFlatJson(t.root / "Local State");
      LOG(WARNING) << "PRIVATETEST snapshot before: " << t.before.size()
                   << " files";
      PrivateTestCheck("no-context-before", !g_private_context);
      VeyraWindow::Create({test_url()}, 0, /*is_private=*/true);
      next(1, 1500);
      return;
    }
    case 1: {  // Wait for the page, then write site data.
      VeyraWindow* pw = private_window();
      Tab* tab = pw ? pw->ActiveTab() : nullptr;
      const bool loaded = tab && tab->browser && !tab->loading && is_fixture(tab->url);
      if (!loaded) {
        if (++t.polls > 60) {
          PrivateTestCheck("private-page-load", false,
                           "the fixture page did not load");
          next(3, 0);
        } else {
          next(1, 500);
        }
        return;
      }
      PrivateTestCheck("private-page-load", true);
      const TabInfo info = pw->MakeTabInfo(*tab);
      PrivateTestCheck("tab-info-private", info.is_private);
      PrivateTestCheck("private-context",
                       pw->request_context_ && IsPrivateContext(pw->request_context_) &&
                           pw->request_context_->IsSame(g_private_context) &&
                           tab->browser->GetHost()->GetRequestContext()->IsSharingWith(
                               g_private_context));
      PrivateTestCheck("color-scheme-follows-global",
                       g_private_context->GetChromeColorSchemeMode() ==
                           CefRequestContext::GetGlobalContext()->GetChromeColorSchemeMode());
      const int mode = CookieControlsMode(g_private_context);
      PrivateTestCheck("third-party-cookies-blocked", mode == 1 || mode == 2,
                       "cookie_controls_mode=" + std::to_string(mode));
      const std::string& k = t.token;
      const std::string js =
          "document.cookie='vpt_" + k + "=1; max-age=86400; path=/';"
          "try{localStorage.setItem('vpt_" + k + "','" + k + "');}catch(e){}"
          "try{sessionStorage.setItem('vpt_" + k + "','" + k + "');}catch(e){}"
          "try{const r=indexedDB.open('vpt_" + k + "',1);"
          "r.onupgradeneeded=()=>r.result.createObjectStore('s');"
          "r.onsuccess=()=>{const x=r.result.transaction('s','readwrite');"
          "x.objectStore('s').put('" + k + "','k');};}catch(e){}"
          "try{caches.open('vpt_" + k + "').then(c=>c.put('/vpt_" + k +
          "',new Response('" + k + "')));}catch(e){}"
          // A service worker registration (in memory in a private window).
          "try{navigator.serviceWorker.register('/sw.js?vpt_" + k + "=1');}catch(e){}"
          "document.title='vpt-done';";
      tab->browser->GetMainFrame()->ExecuteJavaScript(js, tab->url, 0);
      // The new tab page in the same private window (scheme handlers on the
      // private context, private marker on its HTML).
      pw->NewTab(kNewTabUrl, /*activate=*/true);
      next(2, 3000);
      return;
    }
    case 2: {  // Ask for the in-memory data.
      VeyraWindow* pw = private_window();
      if (!pw || !g_private_context) {
        PrivateTestCheck("private-window-open", false);
        next(4, 0);
        return;
      }
      g_private_context->GetCookieManager(nullptr)->VisitAllCookies(
          new TokenCookieVisitor());
      bool title_ok = false;
      for (const auto& tab : pw->tabs_) {
        if (is_fixture(tab->url)) {
          title_ok = tab->title == "vpt-done";
        } else if (tab->url == kNewTabUrl && tab->browser) {
          tab->browser->GetMainFrame()->GetSource(new PrivateMarkerVisitor());
        }
      }
      PrivateTestCheck("script-ran", title_ok);
      next(3, 1500);
      return;
    }
    case 3: {  // Verify, then close the private window.
      PrivateTestCheck("cookie-in-memory", t.cookie_found);
      PrivateTestCheck("newtab-in-private", t.ntp_marked);
      if (VeyraWindow* pw = private_window()) {
        LOG(WARNING) << "PRIVATETEST closing private window";
        pw->window_->Close();
      }
      next(4, 8000);
      return;
    }
    case 4: {  // INC-002 + INC-001 disk checks.
      PrivateTestCheck("context-destroyed",
                       !g_private_context && g_private_window_count == 0);
      const DirSnapshot after = SnapshotDirectory(t.root, PrivateTestExcludes());
      const SnapshotDiff diff = DiffSnapshots(t.before, after);
      // Every change must be explained: a write the idle normal profile makes
      // on its own (IsKnownIdleWrite), or Local State counters. Anything
      // else fails the test.
      int unexplained = 0;
      auto report = [&](const char* kind, const std::string& path) {
        std::string why;
        const bool tmp = path.size() > 4 && path.substr(path.size() - 4) == ".tmp";
        if (IsKnownIdleWrite(path)) {
          why = "(normal profile idle write, allowed)";
        } else if (tmp && std::string(kind) == "removed") {
          // An atomic write that was in flight at the first snapshot; the
          // file it replaced is diffed on its own.
          why = "(atomic-write temp file, allowed)";
        } else if (path == "Local State" && std::string(kind) == "modified") {
          bool allowed = true;
          for (const std::string& key :
               ChangedKeys(t.local_state_before, ReadFlatJson(t.root / path))) {
            allowed = allowed && IsAllowedLocalStateChange(key);
            why += " " + key + (IsAllowedLocalStateChange(key) ? "" : "(!)");
          }
          why = (allowed ? "(counters only, allowed):" : "(UNEXPECTED keys):") + why;
          if (!allowed) ++unexplained;
        } else {
          why = "(UNEXPECTED)";
          ++unexplained;
        }
        LOG(WARNING) << "PRIVATETEST " << kind << " " << path << " " << why;
      };
      for (const auto& p : diff.added) report("added", p);
      for (const auto& p : diff.modified) report("modified", p);
      for (const auto& p : diff.removed) report("removed", p);
      PrivateTestCheck("disk-diff", unexplained == 0,
                       "added=" + std::to_string(diff.added.size()) +
                           " modified=" + std::to_string(diff.modified.size()) +
                           " removed=" + std::to_string(diff.removed.size()) +
                           " unexplained=" + std::to_string(unexplained));
      const std::vector<std::string> hits =
          FindToken(t.root, t.token, PrivateTestExcludes());
      for (const auto& p : hits) LOG(WARNING) << "PRIVATETEST token found in " << p;
      PrivateTestCheck("token-not-on-disk", hits.empty());
      // The feature databases explicitly (also covered by the scan above).
      for (const char* db : {"Default/Veyra/history.db", "Default/Veyra/session.db"}) {
        const std::filesystem::path p = t.root / db;
        std::error_code ec;
        const bool exists = std::filesystem::exists(p, ec);
        PrivateTestCheck(db, exists && !FileContainsToken(p, t.token) &&
                                 !FileContainsToken(p.string() + "-wal", t.token),
                         exists ? "" : "missing");
      }
      // A new private window must start from an empty, fresh context.
      t.cookie_found = false;
      VeyraWindow::Create({test_fixtures::BaseUrl() + "/page?title=Fresh"}, 0,
                          /*is_private=*/true);
      next(5, 5000);
      return;
    }
    case 5:
      if (g_private_context) {
        g_private_context->GetCookieManager(nullptr)->VisitAllCookies(
            new TokenCookieVisitor());
      }
      next(6, 1500);
      return;
    case 6:
      PrivateTestCheck("fresh-context", g_private_context && !t.cookie_found);
      if (VeyraWindow* pw = private_window()) pw->window_->Close();
      next(9, 4000);
      return;
    case 9:
    default:
      LOG(WARNING) << "PRIVATETEST RESULT " << (t.ok ? "PASS" : "FAIL");
      window_->Close();
      return;
  }
}
#endif  // VEYRA_TEST_HOOKS

bool VeyraWindow::OnConsoleMessage(CefRefPtr<CefBrowser> browser,
                                   cef_log_severity_t level,
                                   const CefString& message,
                                   const CefString& source,
                                   int line) {
  // Perf runs: "VEYRAPERF" lines from Veyra's pages (app/core/perf_markers.h).
  if (perf::OnConsoleMessage(message.ToString())) return false;
#if VEYRA_TEST_HOOKS
  OnTestConsoleMessage(browser, message.ToString());
#endif
  return false;  // Chromium's default handling.
}

void VeyraWindow::OnWindowDestroyed(CefRefPtr<CefWindow> window) {
  // Browsers moved to another window still talk to this window's router
  // (their CefClient); it forwards to their new window (TAB-002).
  if (moved_out_browsers_.empty()) router_->RemoveHandler(this);
  // Tabs that never got a browser (lazy, MEM-006) close with the window.
  while (!tabs_.empty()) EraseTab(tabs_.front()->id);
  auto& live = LiveWindows();
  live.erase(std::remove(live.begin(), live.end(), this), live.end());
  for (VeyraWindow* w : live) w->undo_.ForgetWindow(window_id_);  // TAB-016: nothing to move back.
  if (g_active_window == this) g_active_window = nullptr;
  auto& open = OpenWindows();
  open.erase(std::remove_if(open.begin(), open.end(),
                            [&](const auto& w) { return w->IsSame(window); }),
             open.end());
  events_callback_ = nullptr;
  find_bar_ = nullptr;  // Closed in CanClose (FindBar::TryClose).
  link_preview_ = nullptr;  // WS-001: closed in CanClose (TryCloseLinkPreviews).
  link_previews_closing_.clear();
  tab_container_.reset();
  frame_.reset();
  strip_title_ = strip_lead_ = minimize_button_ = maximize_button_ = close_button_ = nullptr;
  bookmarks_bar_.reset();
  title_strip_ = content_ = nullptr;
  ui_view_ = nullptr;
  ui_view_delegate_ = nullptr;
  tab_area_ = nullptr;
  window_ = nullptr;
  page_subscriptions_.clear();
  auto& all = AllWindows();
  all.erase(std::remove(all.begin(), all.end(), this), all.end());
  if (!g_active_window) {
    // Until another window is activated, features target the most recently
    // active remaining window.
    for (VeyraWindow* w : all) {
      if (!g_active_window || w->last_active_seq_ > g_active_window->last_active_seq_) {
        g_active_window = w;
      }
    }
  }
  if (is_private_) {
    request_context_ = nullptr;
    ReleasePrivateContext();  // INC-002 when this was the last private window.
  }
  // A profile's context must not outlive its windows (the profile unloads).
  request_context_ = nullptr;
  download_handler_ = nullptr;
  const bool last = --g_window_count == 0;
  // The profile's last window: its features keep it in the profile's session
  // and shut down (writes finished) before its context is released.
  ProfileHub& hub = ProfileHub::Get();
  const bool profile_last = hub.OnWindowClosed(profile_, is_private_, last);
  NotifyFeatures([&](Feature& f) { f.OnWindowClosed(window_id_, profile_last); });
  if (profile_last) hub.Unload(profile_);
  if (last) QuitIfIdle();
}

bool VeyraWindow::WaitForPagePopupsBeforeClose() {
  if (closing_ || !window_) return false;  // Browsers are already closing.
  if (skip_popup_wait_once_) {
    skip_popup_wait_once_ = false;
    return false;
  }
  if (popup_close_wait_) return true;  // Already waiting.
  const CefWindowHandle top_level = window_->GetWindowHandle();
  if (!platform::PagePopupsOpen(top_level)) return false;
  // A Chromium dropdown popup of a page is open (or fading out): closing the
  // tabs now would free their widgets under it (app/platform/tab_host.h).
  // Hide the active tab (the popup closes), then close the window again.
  popup_close_wait_ = true;
  if (const Tab* tab = FindTabById(active_tab_id_); tab && tab->browser) {
    platform::HideTabWindowForClose(tab->browser->GetHost()->GetWindowHandle());
  }
  PollPopupsBeforeClose(0);
  return true;
}

void VeyraWindow::PollPopupsBeforeClose(int waited_ms) {
  if (!window_) return;
  if (waited_ms < platform::kPagePopupWaitLimitMs &&
      platform::PagePopupsOpen(window_->GetWindowHandle())) {
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::PollPopupsBeforeClose,
                                      CefRefPtr<VeyraWindow>(this),
                                      waited_ms + platform::kPagePopupPollMs),
                       platform::kPagePopupPollMs);
    return;
  }
  popup_close_wait_ = false;
  skip_popup_wait_once_ = true;  // The next CanClose goes ahead.
  window_->Close();
}

bool VeyraWindow::CanClose(CefRefPtr<CefWindow> window) {
  // Page popups close first (2026-11-26 crash); this asks again afterwards.
  if (WaitForPagePopupsBeforeClose()) return false;
  // WIN-004: the next new window of the profile opens where this one was.
  if (!closing_) SaveLastPlacement();
  // Standard CEF close flow: ask every browser to close (running unload
  // handlers); the window closes once all of them are gone.
  closing_ = true;
  ExtensionPopup::CloseForOpener(window_id_);
  PaletteWindow::CloseForOpener(window_id_);
  wheel::Overlay::Get().CancelForWindow(window_id_);
  pending_tab_ids_.clear();
  bool all_closed = creating_tab_id_ == 0;  // Wait for an in-flight creation.
  // Browsers of tabs put to sleep that are still closing (MEM-001).
  if (!sleeping_browsers_.empty()) all_closed = false;
  for (const auto& tab : tabs_) {
    if (tab->browser && !tab->browser->GetHost()->TryCloseBrowser()) {
      all_closed = false;
    }
  }
  if (ui_browser_ && !ui_browser_->GetHost()->TryCloseBrowser()) {
    all_closed = false;
  }
  if (find_bar_ && !find_bar_->TryClose()) all_closed = false;
  if (!TryCloseLinkPreviews()) all_closed = false;  // WS-001
  if (extension_agent_ && !extension_agent_->TryClose()) all_closed = false;
  return all_closed;
}

void VeyraWindow::RetryWindowClose() {
  // Child-window tabs that close asynchronously (e.g. a PDF tab) do not make
  // CEF ask CanClose again, so the window re-requests its own close.
  if (closing_ && window_) window_->Close();
}

cef_runtime_style_t VeyraWindow::GetWindowRuntimeStyle() {
  // The window hosts only the Alloy sidebar BrowserView; Chrome-style tabs
  // are native child windows, so the window itself can stay Alloy.
  return CEF_RUNTIME_STYLE_ALLOY;
}

// ---------------------------------------------------------------------------
// Tab area / native tab windows

void VeyraWindow::OnTabAreaLayoutChanged() {
  if (!tab_container_ || !tab_area_) return;
  // Minimized, Views lays the window out at a 0 x 0 client area (the tab
  // area comes out 0 x 0 or ~200 x 570, the sidebar's minimum), and does so
  // again for the first layouts of a restore, before the client area has
  // its size back. The page keeps its size meanwhile: resized, it reflowed
  // to that sliver and showed it for a moment after the restore. The
  // layout once the size is back is the one from before (no resize).
  if (window_ &&
      (window_->IsMinimized() || window_->GetClientAreaBoundsInScreen().IsEmpty())) {
    return;
  }
  tab_container_->SetBounds(ClientRectPx(tab_area_));
  if (LayoutSplitPanes()) {  // WS-001: the active tab's split view.
    LayoutLinkPreview();
    UpdateFindBar(/*focus=*/false);
    return;
  }
  if (Tab* active = ActiveTab(); active && active->browser && !active->closing) {
    platform::SetTabWindowVisible(active->browser->GetHost()->GetWindowHandle(),
                                  true, TabWindowSize(), -TabOverlayPx());
  }
  LayoutLinkPreview();  // WS-001: the link preview card follows the page area.
  UpdateFindBar(/*focus=*/false);  // Its place follows the page area.
}

void VeyraWindow::ApplyTabVisibility() {
  if (!tab_container_) return;
  if (LayoutSplitPanes()) {  // WS-001: the active tab's pair, the other tabs hidden.
    UpdateNoticeBar();
    UpdateFindBar(/*focus=*/false);
    LayoutLinkPreview();
    return;
  }
  const CefSize size = TabWindowSize();
  const int offset = -TabOverlayPx();
  for (const auto& tab : tabs_) {
    if (!tab->browser || tab->closing) continue;
    platform::SetTabWindowVisible(tab->browser->GetHost()->GetWindowHandle(),
                                  tab->id == active_tab_id_, size, offset);
  }
  UpdateNoticeBar();  // A tab's own notice follows the active tab (SES-006).
  UpdateFindBar(/*focus=*/false);  // So does the find bar (PG-002, Alloy tabs).
  LayoutLinkPreview();  // WS-001: the link preview (it closes when another tab shows).
}

// ---------------------------------------------------------------------------
// Tabs

void VeyraWindow::NewTab(const std::string& url, bool activate) {
  NewTabOptions options;  // At the end (TAB-010 later).
  options.activate = activate;
  options.check_duplicate = activate;  // TAB-012 (http(s) / file pages only).
  InsertNewTab(url, options);
}

// static
int VeyraWindow::AllocateTabId() { return g_next_tab_id++; }

void VeyraWindow::StartNextTabCreation() {
  if (creating_tab_id_ != 0 || !tab_container_) return;
  // Feature::ReadyForTabCreation: data every tab gets at creation is still
  // loading (Shields' engine on a fresh profile's first start). A tab created
  // now would lack it for its whole life (each site it visits would load
  // once more for Shields), so wait for it, polling, at most
  // kTabCreationWaitMs per window.
  constexpr int kTabCreationWaitMs = 2000;
  constexpr int kTabCreationPollMs = 20;
  if (!pending_tab_ids_.empty() && tab_creation_waited_ms_ < kTabCreationWaitMs) {
    bool ready = true;
    Features().ForEach([&](Feature& f) { ready = ready && f.ReadyForTabCreation(); });
    if (!ready) {
      if (!tab_creation_wait_posted_) {
        tab_creation_wait_posted_ = true;
        CefPostDelayedTask(TID_UI,
                           base::BindOnce(
                               [](CefRefPtr<VeyraWindow> self) {
                                 self->tab_creation_wait_posted_ = false;
                                 self->tab_creation_waited_ms_ += kTabCreationPollMs;
                                 self->StartNextTabCreation();
                               },
                               CefRefPtr<VeyraWindow>(this)),
                           kTabCreationPollMs);
      }
      return;
    }
    if (tab_creation_waited_ms_ > 0) {
      LOG(WARNING) << "window: tab creation waited " << tab_creation_waited_ms_
                   << " ms for tab data (Shields engine)";
    }
    tab_creation_waited_ms_ = kTabCreationWaitMs;  // Ready: no more checks here.
  }
  while (!pending_tab_ids_.empty()) {
    const int id = pending_tab_ids_.front();
    pending_tab_ids_.pop_front();
    Tab* tab = FindTabById(id);
    if (!tab || tab->closing) continue;  // Closed before it was created.

    tab->created_url = tab->url;
    creating_tab_id_ = id;
    VLOG(1) << "CreateBrowser tab " << id << " url=" << tab->url;
    // Private windows: every tab in the shared in-memory context (INC-001).
    // Popups and links opened from a tab become tabs of this same window
    // (OnBeforePopup), so they get the same context.
    // Per-tab data for the renderer processes (Feature::AddTabExtraInfo,
    // e.g. Shields' scriptlet rules, SHLD-006).
    CefRefPtr<CefDictionaryValue> extra_info = CefDictionaryValue::Create();
    Features().ForEach([&](Feature& f) { f.AddTabExtraInfo(is_private_, extra_info); });
#if defined(OS_MAC)
    if (!alloy_tabs_) extra_info->SetBool(kChromeTabKey, true);  // PRIV-023 (media_devices_renderer.h).
#endif
    extra_info->SetString(kLinkPreviewModeKey, LinkPreviewMode());  // WS-001 (link_preview_renderer.h)
    TabBrowserParams params;
    params.window = window_;
    params.container = tab_container_.get();
    params.visible = id == active_tab_id_;
    params.style = alloy_tabs_ ? CEF_RUNTIME_STYLE_ALLOY : CEF_RUNTIME_STYLE_CHROME;
    params.client = this;
    params.url = tab->url;
    params.extra_info = extra_info->GetSize() > 0 ? extra_info : nullptr;
    params.context = request_context_;
    // macOS: the tab's own window took or lost the keys (tab_browser.h).
    params.on_activation = [self = CefRefPtr<VeyraWindow>(this)](bool) {
      CefPostTask(TID_UI, base::BindOnce(&VeyraWindow::OnFamilyActivationChanged, self));
    };
    if (CreateTabBrowser(std::move(params))) {
      return;  // Continues in OnAfterCreated.
    }
    LOG(ERROR) << "CreateBrowser failed for tab " << id;
    creating_tab_id_ = 0;
  }
}

void VeyraWindow::ActivateTab(int id) {
  Tab* target = FindTabById(id);
  if (!target || target->closing) return;
  // WS-002: a tab of another space shows with its space (palette tab search, undo, a reopened tab).
  if (target->space != active_space_ && !strip_.Contains(id)) {
    SwitchSpace(target->space, id);
    return;
  }
  // Another tab: the page in full screen leaves it first (WIN-005).
  if (page_fullscreen_tab_ && page_fullscreen_tab_ != id) ExitPageFullscreen();
  // TAB-008: the tab being left, still on screen, gets a picture for its
  // hover card unless it has a recent one.
  if (active_tab_id_ != id && active_tab_id_) {
    CaptureThumbnail(active_tab_id_, tabs::kThumbnailSwitchMinAgeMs);
  }
  PrepareActivation(target);  // Expand its group, create a lazy browser.
  const bool changed = active_tab_id_ != id || !target->activated_once;
  target->activated_once = true;
  if (active_tab_id_ != id) TouchGhostTab(active_tab_id_);  // TAB-017: used until now.
  if (active_tab_id_ != id) NoteTabUsed(active_tab_id_);     // TAB-013: so is the tab left.
  NoteTabUsed(id);
  active_tab_id_ = id;
  NoteTabShown(id);  // TAB-019: the order a close goes back in.
  TouchGhostTab(id);
  NoteLinkActivation(id);  // TAB-015: another tab forgets the link opener.
  ApplyTabVisibility();
  FocusActiveTab();
  if (changed) {
    const TabInfo info = MakeTabInfo(*target);
    NotifyFeatures([&](Feature& f) { f.OnTabActivated(info); });
    ScheduleThumbnail(id, tabs::kThumbnailAfterActivateMs);  // TAB-008.
  }
  UpdateWindowTitle();
  PushState();
}

void VeyraWindow::UpdateWindowTitle() {
  if (!window_) return;
  const Tab* tab = ActiveTab();
  // TAB-014: a renamed tab gives the window (taskbar) its name too.
  std::string title = WindowTitle(tab ? tab->display_title() : std::string(), is_private_);
  // AGT: the agent's window says so ("Claude · page - Veyra").
  const std::string badge = window_badge_.empty() ? std::string() : window_badge_ + " \xC2\xB7 ";
  title = badge + title;
  // PRF-003: which profile the window belongs to, once there are several.
  const profiles::Profile* entry = profile_->entry();
  if (entry && ProfileHub::Get().store().profiles().size() > 1) {
    title += " - " + entry->name;
  }
  window_->SetTitle(title);
  // The strip shows the page title only (the taskbar has the full title).
  SetStripTitle(badge + (tab ? tab->display_title() : std::string()));
}

void VeyraWindow::ZoomActiveTab(int delta) {
  Tab* tab = ActiveTab();
  if (!tab || !tab->browser) return;
  CefRefPtr<CefBrowserHost> host = tab->browser->GetHost();
  // Chrome's zoom steps (25 % ... 500 %), like Ctrl+= / Ctrl+- / Ctrl+0.
  const cef_zoom_command_t command = delta < 0   ? CEF_ZOOM_COMMAND_OUT
                                     : delta > 0 ? CEF_ZOOM_COMMAND_IN
                                                 : CEF_ZOOM_COMMAND_RESET;
  if (host->CanZoom(command)) {
    host->Zoom(command);
  } else if (delta == 0) {
    host->SetZoomLevel(0.0);
  }
}

bool VeyraWindow::PrintActiveTab() {
  Tab* tab = ActiveTab();
  if (!tab || !tab->browser) return false;
  tab->browser->GetHost()->Print();  // Chrome print preview (PG-004).
  return true;
}

bool VeyraWindow::FindInActiveTab() {
  // Chrome-style tabs have Chrome's own find bar (also on Ctrl+F); Alloy
  // tabs (macOS) get Veyra's (app/core/veyra_window_find.cc; none on
  // Windows test runs with --veyra-alloy-tabs).
  Tab* tab = ActiveTab();
  if (!tab || !tab->browser) return false;
  if (alloy_tabs_) return OpenFindBar();
  static const int kFindCommand = cef_id_for_command_id_name("IDC_FIND");
  CefRefPtr<CefBrowserHost> host = tab->browser->GetHost();
  if (kFindCommand <= 0 || !host->CanExecuteChromeCommand(kFindCommand)) {
    return false;
  }
  host->SetFocus(true);
  host->ExecuteChromeCommand(kFindCommand, CEF_WOD_CURRENT_TAB);
  return true;
}

void VeyraWindow::RefocusAddressLater(int tab_id) {
  CefPostDelayedTask(TID_UI,
                     base::BindOnce(
                         [](CefRefPtr<VeyraWindow> self, int id) {
                           if (self->focus_address_for_tab_ != id ||
                               self->active_tab_id_ != id) {
                             return;
                           }
                           self->focus_address_for_tab_ = 0;
                           self->FocusAddressField();
                         },
                         CefRefPtr<VeyraWindow>(this), tab_id),
                     300);
}

void VeyraWindow::FocusActiveTab() {
  focus_address_for_tab_ = 0;  // The page gets the keys now.
  if (sidebar_field_open_) {
    // TAB-014: the tab's name field is open (a double-click activated this
    // tab on its way): the keys stay in the sidebar until the field closes.
    FocusSidebar();
    return;
  }
  Tab* tab = ActiveTab();
  // AGT: a window opened for an agent behind the user's window: focusing its page would activate it.
  if (in_background_ && window_ && !WindowIsActive()) return;
  if (tab && tab->browser && window_ && window_->IsVisible()) {
    tab->browser->GetHost()->SetFocus(true);
    platform::FocusTabWindow(tab->browser->GetHost()->GetWindowHandle());  // macOS own tab windows.
  }
}

void VeyraWindow::EraseTab(int id) {
  if (id == page_fullscreen_tab_) RestoreFromPageFullscreen();  // Its page is gone.
  if (const Tab* tab = FindTabById(id)) {
    const TabInfo info = MakeTabInfo(*tab);
    // A tab closed on its own (CloseTab: tab->closing) is a single close even
    // when the window starts closing before its browser is gone (closing the
    // other tabs and then the last one in quick succession): it leaves the
    // session and is listed as a closed tab, the rest close with the window.
    const bool window_closing = closing_ && !tab->closing;
    NotifyFeatures([&](Feature& f) { f.OnTabClosed(info, window_closing); });
  }
  page_subscriptions_.erase(id);
  dialog_guards_.erase(id);
  std::erase(recent_tabs_, id);  // TAB-019.
  find_.Erase(id);  // PG-002: the tab's find state goes with it.
  EndSplitOf(id);  // WS-001: its split view ends.
  if (tabs::TabStripModel* strip = StripOfTab(id)) strip->Remove(id);  // WS-002: maybe another space's.
  tabs_.erase(std::remove_if(tabs_.begin(), tabs_.end(),
                             [id](const auto& t) { return t->id == id; }),
              tabs_.end());
  const size_t notices = notices_.size();
  notices_.erase(std::remove_if(notices_.begin(), notices_.end(),
                                [id](const WindowNotice& n) { return n.tab_id == id; }),
                 notices_.end());
  if (notices_.size() != notices) UpdateNoticeBar();
}

void VeyraWindow::Navigate(const std::string& text, bool force_search) {
  const std::string url = Resolve(text, force_search);
  if (url.empty()) return;
  focus_address_for_tab_ = 0;  // The page gets the keys once it loads.
  Tab* tab = ActiveTab();
  if (!tab) {
    NewTab(url, true);
    return;
  }
  // TAB-012: the page the user asked for is checked against the other tabs;
  // a new tab page counts as a tab opened for it.
  tab->dup_check = true;
  tab->dup_fresh = IsNewTabPageUrl(tab->url) && !tab->can_go_back;
  tab->url = url;
  if (tab->browser) {
    tab->browser->GetMainFrame()->LoadURL(url);
    FocusActiveTab();
  }  // Otherwise OnAfterCreated loads tab->url.
  PushState();
}

void VeyraWindow::FocusAddressField() {
  ExitPageFullscreen();  // The address field is in the sidebar (no-op if none).
  // Take keyboard focus away from the native tab window first.
  Tab* active = ActiveTab();
  if (active && active->browser) {
    active->browser->GetHost()->SetFocus(false);
  }
  // A tab still being created or loading takes the focus back on its own;
  // remember to undo that (see focus_address_for_tab_).
  focus_address_for_tab_ =
      active && (!active->browser || active->loading || !active->main_frame_loaded)
          ? active->id
          : 0;
  // The address field lives in the sidebar: show it if Ctrl+Shift+E or full
  // screen hid it (it stays until full screen ends or the user hides it).
  if (sidebar_hidden_ || fullscreen_) {
    sidebar_hidden_ = false;
    SetSidebarVisible(true);
  }
  FocusSidebar();
  PushEvent("focusAddress", CefDictionaryValue::Create());
}

void VeyraWindow::FocusSidebar() {
  // The OS keyboard focus may sit on a tab's native child window (the user
  // clicked into the page). Moving focus between views does not change that,
  // so the window itself takes the OS focus first; then the sidebar view.
  refocus_page_tab_ = 0;  // Not back to a page that just left full screen.
  // AGT: a window opened for an agent behind the user's window: taking the focus would activate it.
  if (in_background_ && window_ && !WindowIsActive()) return;
  if (window_) platform::FocusNativeWindow(window_->GetWindowHandle());
  if (ui_view_) ui_view_->RequestFocus();
  if (ui_browser_) ui_browser_->GetHost()->SetFocus(true);
}

void VeyraWindow::ToggleDevTools() {
  Tab* tab = ActiveTab();
  if (!tab || !tab->browser) return;
  CefRefPtr<CefBrowserHost> host = tab->browser->GetHost();
  if (host->HasDevTools()) {
    host->CloseDevTools();
  } else {
    host->ShowDevTools(CefWindowInfo(), nullptr, CefBrowserSettings(),
                       CefPoint());
  }
}

VeyraWindow::Tab* VeyraWindow::ActiveTab() {
  return FindTabById(active_tab_id_);
}

VeyraWindow::Tab* VeyraWindow::FindTabByBrowser(CefRefPtr<CefBrowser> browser) {
  if (!browser) return nullptr;
  for (auto& tab : tabs_) {
    if (tab->browser && tab->browser->IsSame(browser)) return tab.get();
  }
  return nullptr;
}

VeyraWindow::Tab* VeyraWindow::FindTabById(int id) {
  for (auto& tab : tabs_) {
    if (tab->id == id) return tab.get();
  }
  return nullptr;
}

bool VeyraWindow::IsUiBrowser(CefRefPtr<CefBrowser> browser) const {
  return ui_browser_ && browser && ui_browser_->IsSame(browser);
}

// ---------------------------------------------------------------------------
// CefClient / handlers

bool VeyraWindow::OnProcessMessageReceived(
    CefRefPtr<CefBrowser> browser,
    CefRefPtr<CefFrame> frame,
    CefProcessId source_process,
    CefRefPtr<CefProcessMessage> message) {
  // MEM-007: a renderer's process id for the task manager (tabs and sidebars).
  if (source_process == PID_RENDERER && process_report::HandleReply(browser, frame, message)) return true;
  // TAB-005: a frame of a tab started or stopped playing audible media
  // (app/core/tab_audio_renderer.cc).
  if (message->GetName() == tabs::kAudioMessage) {
    CefRefPtr<CefListValue> args = message->GetArgumentList();
    if (source_process == PID_RENDERER && frame && args && args->GetType(0) == VTYPE_BOOL) {
      OnAudioReport(browser, frame->GetIdentifier().ToString(), args->GetBool(0));
    }
    return true;
  }
  // TAB-016: whether an editable element has the focus (Ctrl/Cmd+Z).
  if (message->GetName() == tabs::kEditFocusMessage) {
    if (VeyraWindow* owner = MovedTabOwner(browser)) {
      return owner->OnProcessMessageReceived(browser, frame, source_process, message);
    }
    CefRefPtr<CefListValue> args = message->GetArgumentList();
    if (source_process == PID_RENDERER && args && args->GetType(0) == VTYPE_BOOL) {
      OnEditableFocus(browser, args->GetBool(0));
    }
    return true;
  }
  // TAB-015: a plain click on a link in a tab's top frame
  // (app/core/link_click_renderer.cc, veyra_window_links.cc).
  if (message->GetName() == link_open::kLinkClickMessage) {
    if (VeyraWindow* owner = MovedTabOwner(browser)) {
      return owner->OnProcessMessageReceived(browser, frame, source_process, message);
    }
    if (source_process == PID_RENDERER) OnLinkClickReport(browser, frame, message);
    return true;
  }
  // WS-001: an Alt+click / long press on a link (app/core/link_preview_renderer.cc).
  if (message->GetName() == kLinkPreviewMessage) {
    if (VeyraWindow* owner = MovedTabOwner(browser)) {
      return owner->OnProcessMessageReceived(browser, frame, source_process, message);
    }
    if (source_process == PID_RENDERER && frame && frame->IsMain()) OnLinkPreviewReport(browser, message);
    return true;
  }
  // Renderer-side feature code (Feature::OnFrameMessage), tabs only.
  if (source_process == PID_RENDERER && frame &&
      message->GetName().ToString().rfind("veyra.", 0) == 0) {
    if (VeyraWindow* owner = MovedTabOwner(browser)) {
      return owner->OnProcessMessageReceived(browser, frame, source_process, message);
    }
    Tab* tab = FindTabByBrowser(browser);
    if (!tab || tab->closing) return true;
    const TabInfo info = MakeTabInfo(*tab);
    bool handled = false;
    NotifyFeatures([&](Feature& f) {
      if (!handled) handled = f.OnFrameMessage(info, frame, message);
    });
    return true;
  }
  return router_->OnProcessMessageReceived(browser, frame, source_process,
                                           message);
}

void VeyraWindow::OnAddressChange(CefRefPtr<CefBrowser> browser,
                                  CefRefPtr<CefFrame> frame,
                                  const CefString& url) {
  if (VeyraWindow* owner = MovedTabOwner(browser)) {
    return owner->OnAddressChange(browser, frame, url);
  }
  if (!frame->IsMain()) return;
  if (Tab* tab = FindTabByBrowser(browser)) {
    // An error page reports the URL that failed (UI-040).
    tab->url = ErrorPageDisplayUrl(url.ToString());
    NotePageOrigin(tab->id, tab->url);  // UI-032 dialog blocks.
    PushState();
  }
}

void VeyraWindow::OnTitleChange(CefRefPtr<CefBrowser> browser,
                                const CefString& title) {
  if (VeyraWindow* owner = MovedTabOwner(browser)) {
    return owner->OnTitleChange(browser, title);
  }
  if (Tab* tab = FindTabByBrowser(browser)) {
    tab->title = title.ToString();
    if (tab->url == kNewTabUrl || tab->title == kNewTabUrl) tab->title = "New Tab";
    if (tab->id == active_tab_id_) UpdateWindowTitle();
    PushState();
    // The error page's title is not the failed page's title (history).
    if (ShowsErrorPage(browser)) return;
    const TabInfo info = MakeTabInfo(*tab);
    NotifyFeatures([&](Feature& f) { f.OnTabTitleChanged(info); });
  }
}

bool VeyraWindow::OnBeforePopup(CefRefPtr<CefBrowser> browser,
                                CefRefPtr<CefFrame> frame,
                                int popup_id,
                                const CefString& target_url,
                                const CefString& target_frame_name,
                                CefLifeSpanHandler::WindowOpenDisposition target_disposition,
                                bool user_gesture,
                                const CefPopupFeatures& popup_features,
                                CefWindowInfo& window_info,
                                CefRefPtr<CefClient>& client,
                                CefBrowserSettings& settings,
                                CefRefPtr<CefDictionaryValue>& extra_info,
                                bool* no_javascript_access) {
  // The UI never opens popups. Web popups open as tabs in Phase 1 (no opener
  // relationship yet — known limitation for OAuth-style popups). They open in
  // this window, so a private tab's popups and middle-clicks stay private.
  if (IsUiBrowser(browser)) return true;
  if (VeyraWindow* owner = MovedTabOwner(browser)) {
    return owner->OnBeforePopup(browser, frame, popup_id, target_url,
                                target_frame_name, target_disposition,
                                user_gesture, popup_features, window_info,
                                client, settings, extra_info,
                                no_javascript_access);
  }
  std::string url = target_url.ToString();
  // SEC-023: the Shields pop-up guard may block it (or open the link the
  // user really clicked instead).
  if (const Tab* opener = FindTabByBrowser(browser); opener && !opener->closing) {
    const TabInfo info = MakeTabInfo(*opener);
    bool blocked = false;
    std::string instead;
    NotifyFeatures([&](Feature& f) {
      if (!blocked) blocked = f.BlockPopup(info, frame, url, user_gesture, &instead);
    });
    if (blocked) {
      if (instead.empty()) return true;
      url = instead;
    }
  }
  if (!url.empty() && !IsVeyraUrl(url)) {
    const bool background =
        target_disposition == CEF_WOD_NEW_BACKGROUND_TAB;
    // Below the page that opened it (TAB-010).
    const Tab* from = FindTabByBrowser(browser);
    OpenChildTab(from ? from->id : 0, url, !background);
  }
  return true;  // Cancel the native popup.
}

void VeyraWindow::OnAfterCreated(CefRefPtr<CefBrowser> browser) {
  CEF_REQUIRE_UI_THREAD();
  VLOG(1) << "OnAfterCreated id=" << browser->GetIdentifier()
          << " has_view=" << browser->GetHost()->HasView()
          << " creating_tab=" << creating_tab_id_;
  // The sidebar (note: Chrome-style child browsers also report HasView()).
  if (IsUiBrowser(browser) ||
      (ui_view_ && ui_view_->GetBrowser() && ui_view_->GetBrowser()->IsSame(browser))) {
    return;
  }
  if (!tab_container_ ||
      !tab_container_->Contains(browser->GetHost()->GetWindowHandle())) {
    VLOG(1) << "OnAfterCreated: not in tab container (hwnd "
            << browser->GetHost()->GetWindowHandle() << ")";
    return;  // Not a tab (e.g. a DevTools window).
  }
  Tab* tab = FindTabById(creating_tab_id_);
  creating_tab_id_ = 0;
  if (!tab) {
    browser->GetHost()->CloseBrowser(true);
  } else {
    tab->browser = browser;
    OnTabBrowserCreated(tab);
    if (tab->closing || closing_) {
      browser->GetHost()->CloseBrowser(true);
    } else if (tab->url != tab->created_url) {
      browser->GetMainFrame()->LoadURL(tab->url);  // Navigated while pending.
    }
    ApplyTabVisibility();
    if (tab->id == active_tab_id_) {
      // Ctrl+T / "New tab": the address field keeps the keys.
      if (focus_address_for_tab_ == tab->id) {
        FocusAddressField();
      } else {
        FocusActiveTab();
      }
    }
    // CEF shows a Chrome-style child window right after this call returns,
    // also one created hidden (a background tab; it stays below the active
    // tab, platform::ConfigureTabWindow). Hide it again (and raise the active
    // tab) once CEF is done, and once more later.
    CefPostTask(TID_UI, base::BindOnce(&VeyraWindow::ApplyTabVisibility,
                                       CefRefPtr<VeyraWindow>(this)));
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::ApplyTabVisibility,
                                      CefRefPtr<VeyraWindow>(this)),
                       500);
  }
  if (closing_) {
    RetryWindowClose();
    return;
  }
  StartNextTabCreation();
}

bool VeyraWindow::DoClose(CefRefPtr<CefBrowser> browser) {
  if (VeyraWindow* owner = MovedTabOwner(browser)) return owner->DoClose(browser);
  if (closing_) return false;  // Window close in progress: standard flow.
  if (FindTabByBrowser(browser) || IsSleepingBrowser(browser)) {
    // Single-tab close (or a tab put to sleep, MEM-001). Returning false
    // would send a close request to the top-level window (closing every
    // tab), so destroy the tab's own native window instead; CEF then calls
    // OnBeforeClose.
    CefPostTask(TID_UI, base::BindOnce(&platform::DestroyTabWindow,
                                       browser->GetHost()->GetWindowHandle()));
    return true;
  }
  return false;
}

void VeyraWindow::OnBeforeClose(CefRefPtr<CefBrowser> browser) {
  router_->OnBeforeClose(browser);
  if (VeyraWindow* owner = MovedTabOwner(browser)) {
    moved_out_browsers_.erase(browser->GetIdentifier());
    owner->OnBeforeClose(browser);
    return;
  }
  if (IsSleepingBrowser(browser)) {
    // A tab put to sleep (MEM-001): it is a placeholder already.
    sleeping_browsers_.erase(browser->GetIdentifier());
  } else if (IsUiBrowser(browser)) {
    ui_browser_ = nullptr;
    ui_browser_id_ = 0;
    events_callback_ = nullptr;
  } else if (Tab* tab = FindTabByBrowser(browser)) {
    if (!tab->closing && !closing_) {
      LOG(ERROR) << "Unexpected close of tab " << tab->id << " (" << diagnostics::RedactUrl(tab->url)
                 << ")";
    }
    const int gone = tab->id;
    const bool was_active = gone == active_tab_id_ && !tab->closing;
    // The page closed itself (window.close()) or its browser went away on
    // its own: the tab used before it is shown (TAB-019), and the last tab
    // leaves a new tab page, never an empty window (TAB-001).
    if (was_active && !closing_ && window_) {
      if (const int next = CloseSuccessor(gone, {})) {
        ActivateTab(next);
      } else {
        KeepWindowOpenFor({gone});
      }
    }
    EraseTab(gone);
    PushState();
    if (!closing_ && window_ && strip_.empty() &&
        std::none_of(tabs_.begin(), tabs_.end(),
                     [this](const auto& t) { return !t->closing && t->space == active_space_; })) {
      NewTab(kNewTabPageUrl, /*activate=*/true);
    }
  }
  if (closing_) {
    CefPostTask(TID_UI, base::BindOnce(&VeyraWindow::RetryWindowClose,
                                       CefRefPtr<VeyraWindow>(this)));
  }
}

void VeyraWindow::OnLoadStart(CefRefPtr<CefBrowser> browser,
                              CefRefPtr<CefFrame> frame,
                              TransitionType transition_type) {
  if (VeyraWindow* owner = MovedTabOwner(browser)) {
    return owner->OnLoadStart(browser, frame, transition_type);
  }
  Tab* tab = FindTabByBrowser(browser);
  if (!tab || tab->closing) return;
  if (!frame->IsMain()) {
    const TabInfo info = MakeTabInfo(*tab);
    NotifyFeatures([&](Feature& f) { f.OnFrameLoadStart(info, frame); });
    return;
  }
  tab->main_frame_loaded = false;
  tab->typed = false;  // A new document (MEM-002).
  NoteFindNewPage(tab);  // PG-002: the find results of the old page are gone.
  NoteMainFrameLoadStart(tab);  // Favicon of the new page (TAB-004).
  const std::string frame_url = frame->GetURL().ToString();
  NoteLinkTabLoadStart(tab, frame_url);  // TAB-015: a link tab shows a page.
  tab->url = ErrorPageDisplayUrl(frame_url);
  // Features already saw the failed navigation; the error page that replaces
  // it is not a new visit (UI-040).
  if (IsErrorPageUrl(frame_url)) {
    tab->dup_check = false;  // TAB-012: no notice for a page that failed.
    return;
  }
  if (tab->dup_check) CheckDuplicate(tab);  // TAB-012 (veyra_window_tabsplus.cc).
  const unsigned tt = static_cast<unsigned>(transition_type);
  NavigationKind kind = NavigationKind::kOther;
  if (tt & TT_FORWARD_BACK_FLAG) {
    kind = NavigationKind::kBackForward;
  } else {
    switch (tt & TT_SOURCE_MASK) {
      case TT_EXPLICIT:
      case TT_AUTO_BOOKMARK:
      case TT_KEYWORD:
        kind = NavigationKind::kTyped;
        break;
      case TT_LINK:
      case TT_FORM_SUBMIT:
        kind = NavigationKind::kLink;
        break;
      case TT_RELOAD:
        kind = NavigationKind::kReload;
        break;
      default:
        break;
    }
  }
  const TabInfo info = MakeTabInfo(*tab);
  NotifyFeatures([&](Feature& f) { f.OnTabNavigated(info, kind); });
  NotifyFeatures([&](Feature& f) { f.OnFrameLoadStart(info, frame); });
}

void VeyraWindow::OnLoadingStateChange(CefRefPtr<CefBrowser> browser,
                                       bool is_loading,
                                       bool can_go_back,
                                       bool can_go_forward) {
  if (VeyraWindow* owner = MovedTabOwner(browser)) {
    return owner->OnLoadingStateChange(browser, is_loading, can_go_back,
                                       can_go_forward);
  }
  if (Tab* tab = FindTabByBrowser(browser)) {
    tab->loading = is_loading;
    if (!is_loading) NoteLoadFinished(tab);
    // TAB-008: the hover card's picture once the page on screen is ready.
    if (!is_loading && tab->id == active_tab_id_) {
      ScheduleThumbnail(tab->id, tabs::kThumbnailAfterLoadMs);
    }
    if (!is_loading) perf::OnTabLoaded(browser, tab->url);  // Perf runs only.
    if (!is_loading && focus_address_for_tab_ == tab->id && tab->id == active_tab_id_) {
      FocusAddressField();          // The first load committed: take the keys back,
      focus_address_for_tab_ = tab->id;
      RefocusAddressLater(tab->id);  // and once more right after.
    } else if (!is_loading && sidebar_field_open_ && tab->id == active_tab_id_) {
      FocusSidebar();  // TAB-014: a name field is open; the first load must not take the keys.
    }
    tab->can_go_back = can_go_back;
    tab->can_go_forward = can_go_forward;
    ApplyTabVisibility();
    PushState();
    if (!is_loading) {
      RefreshExtensions(/*force=*/false);
      // Chromium writes extension changes to disk in batches (~10 s), so look
      // again after pages where installs/removals happen.
      if (tab->url.rfind("https://chromewebstore.google.com/", 0) == 0 ||
          tab->url.rfind("chrome://extensions", 0) == 0) {
        ScheduleExtensionRescan();
      }
    }
    NoteLinkTabLoading(tab, is_loading);  // TAB-015: a link that was a download.
  }
}

bool VeyraWindow::OnPreKeyEvent(CefRefPtr<CefBrowser> browser,
                                const CefKeyEvent& event,
                                CefEventHandle os_event,
                                bool* is_keyboard_shortcut) {
  // A tab moved to another window (TAB-002): its shortcuts act there.
  if (VeyraWindow* owner = MovedTabOwner(browser)) {
    return owner->OnPreKeyEvent(browser, event, os_event, is_keyboard_shortcut);
  }
  NoteKeyInput(browser, event);  // Sleeping tabs (MEM-002).
  // Typing into the page itself: the user chose the page, so a late load end
  // must not move the keys back to the address field.
  if (focus_address_for_tab_ != 0 && !IsUiBrowser(browser)) focus_address_for_tab_ = 0;
  if (sidebar_field_open_ && !IsUiBrowser(browser)) sidebar_field_open_ = false;
  if (autohide_hold_ && !IsUiBrowser(browser)) autohide_hold_ = false;  // VT-006: the page has the keys.
  // Esc while the page has the keys and a sidebar menu is still open closes
  // the menu (and only that, like a menu that holds the focus).
  if (sidebar_popup_open_ && !IsUiBrowser(browser) && event.type == KEYEVENT_RAWKEYDOWN &&
      event.windows_key_code == 0x1B /* VK_ESCAPE */) {
    DismissSidebarPopups("escape");
    return true;
  }
  // KEY-002: Settings > Keyboard shortcuts records a new key combination.
  if (RecordShortcutKey(browser, event)) return true;
  // Every shortcut goes through the command registry (ARC-006, KEY-001):
  // app/core/veyra_window_commands.cc.
  return HandleShortcut(event, /*pre=*/true, is_keyboard_shortcut);
}

bool VeyraWindow::OnBeforeBrowse(CefRefPtr<CefBrowser> browser,
                                 CefRefPtr<CefFrame> frame,
                                 CefRefPtr<CefRequest> request,
                                 bool user_gesture,
                                 bool is_redirect) {
  bool cancel = BeforeBrowseCancels(browser, frame, request, user_gesture, is_redirect);
  // DL-010: the downloads feature tells downloads the user asked for from drive-by downloads; SAFE-001: the
  // safebrowsing feature cancels frames of dangerous sites (tabs only; a moved tab belongs to its new window).
  VeyraWindow* nav_owner = MovedTabOwner(browser);
  if (!nav_owner) nav_owner = this;
  if (!cancel && !IsUiBrowser(browser) && nav_owner->FindTabByBrowser(browser)) {
    const std::string url = request->GetURL().ToString();
    const int browser_id = browser->GetIdentifier();
    const bool main_frame = frame->IsMain();
    const uint32_t transition = static_cast<uint32_t>(request->GetTransitionType());
    nav_owner->Features().ForEach([&](Feature& f) {
      if (!cancel) cancel = f.OnNavigationStarting(browser_id, main_frame, url, user_gesture, transition, is_redirect);
    });
  }
  // The frame's open bridge queries (an internal page's event subscription) end with its document, so only when
  // it really navigates: a refused navigation leaves the page as it was, still subscribed. Ending them first made
  // a page that asked for a blocked navigation deaf to every event (no error on its side).
  if (!cancel) router_->OnBeforeBrowse(browser, frame);
  return cancel;
}

bool VeyraWindow::BeforeBrowseCancels(CefRefPtr<CefBrowser> browser,
                                      CefRefPtr<CefFrame> frame,
                                      CefRefPtr<CefRequest> request,
                                      bool user_gesture,
                                      bool is_redirect) {
  if (VeyraWindow* owner = MovedTabOwner(browser)) {
    return owner->OnBeforeBrowse(browser, frame, request, user_gesture,
                                 is_redirect);
  }
  const std::string url = request->GetURL().ToString();
  if (IsUiBrowser(browser)) {
    // The sidebar may only ever show the internal UI.
    return !IsUiUrl(url);
  }
  // LIC-002: Chromium's settings, history, bookmarks, downloads and new tab
  // pages (branded "Chromium") are replaced by Veyra's, however they are
  // reached (links inside chrome://extensions, DevTools, restored tabs).
  if (frame->IsMain()) {
    const std::string page = VeyraPageForChromeUrl(url);
    if (!page.empty()) {
      CefRefPtr<CefBrowser> target = browser;
      CefPostTask(TID_UI, base::BindOnce(
                              [](CefRefPtr<CefBrowser> b, std::string u) {
                                b->GetMainFrame()->LoadURL(u);
                              },
                              target, page));
      return true;
    }
  }
  // Error pages (UI-040): only the exact veyra://error URL Veyra created for
  // this tab, back/forward to it, and Reload (= Retry the failed URL).
  if (frame->IsMain()) {
    if (Tab* tab = FindTabByBrowser(browser)) {
      bool cancel = false;
      if (HandleErrorPageNavigation(
              tab, url, static_cast<unsigned>(request->GetTransitionType()),
              is_redirect, &cancel)) {
        return cancel;
      }
      // TAB-015: a plain link click may open in a new tab instead
      // (app/core/veyra_window_links.cc).
      if (MaybeOpenLinkInNewTab(tab, frame, request, user_gesture, is_redirect)) return true;
      // SEC-020: a feature may hold the navigation (app/features/httpsonly: https first, else its warning page).
      if (!IsVeyraUrl(url)) {
        const TabInfo info = MakeTabInfo(*tab);
        // InterceptOrder first (SAFE-001: the dangerous-site warning before HTTPS-only), then name order.
        std::vector<Feature*> order;
        Features().ForEach([&](Feature& f) { order.push_back(&f); });
        std::stable_sort(order.begin(), order.end(),
                         [](const Feature* a, const Feature* b) { return a->InterceptOrder() < b->InterceptOrder(); });
        for (Feature* f : order) {
          if (f->InterceptMainFrameNavigation(info, browser, request, is_redirect)) return true;
        }
      }
    }
  }
  // Web content may never load internal pages (SEC-006): only Veyra-initiated
  // main-frame loads, reloads and back/forward reach veyra://<page>/.
  if (IsVeyraUrl(url)) {
    const unsigned tt = static_cast<unsigned>(request->GetTransitionType());
    // The command palette page lives only in its overlay window (KEY-003).
    const std::string host = InternalPageHost(url);
    if (frame->IsMain() && !is_redirect && !host.empty() && !IsOverlayOnlyPage(host) &&
        !IsErrorPageUrl(url) && IsTrustedInternalNavigation(tt)) {
      return false;
    }
    // An internal page reloading itself (location.reload(): reported as a client redirect from the page) loads its
    // own address again, nothing a web page can reach: the document asking is that very veyra:// page.
    if (frame->IsMain() && !is_redirect && !host.empty() && !IsOverlayOnlyPage(host) && !IsErrorPageUrl(url) &&
        frame->GetURL().ToString() == url) {
      return false;
    }
    // Veyra Vault's file viewer (veyra://vault-file/, VAULT_SPEC 11.5): opened by Veyra only (vault.open).
    if (frame->IsMain() && !is_redirect && IsVaultFileUrl(url) && !is_private_ && IsTrustedInternalNavigation(tt)) {
      return false;
    }
    LOG(WARNING) << "Blocked navigation to " << diagnostics::RedactUrl(url) << " (transition 0x"
                 << std::hex << tt << ")";
    return true;
  }
  return false;
}

CefRefPtr<CefResourceRequestHandler> VeyraWindow::GetResourceRequestHandler(
    CefRefPtr<CefBrowser> browser,
    CefRefPtr<CefFrame> frame,
    CefRefPtr<CefRequest> request,
    bool is_navigation,
    bool is_download,
    const CefString& request_initiator,
    bool& disable_default_handling) {
  // IO thread. The sidebar's own requests are never filtered.
  if (!browser || browser->GetIdentifier() == ui_browser_id_.load()) return nullptr;
  // Web pages never load veyra:// subresources (SEC-006; 2026-11-25 audit F2).
  if (CefRefPtr<CefResourceRequestHandler> block =
          BlockForeignInternalLoad(request, is_navigation, request_initiator)) {
    return block;
  }
  // TAB-015: a link navigation waiting for the page's click report.
  if (is_navigation && frame && frame->IsMain()) {
    if (CefRefPtr<CefResourceRequestHandler> held =
            TakeLinkCheck(browser, request, resource_request_handler_)) {
      return held;
    }
  }
  return resource_request_handler_;
}

void VeyraWindow::OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser,
                                            TerminationStatus status,
                                            int error_code,
                                            const CefString& error_string) {
  router_->OnRenderProcessTerminated(browser);
  if (VeyraWindow* owner = MovedTabOwner(browser)) {
    return owner->OnRenderProcessTerminated(browser, status, error_code,
                                            error_string);
  }
  if (IsUiBrowser(browser)) {
    LOG(ERROR) << "UI renderer terminated; reloading sidebar";
    browser->Reload();
    return;
  }
  if (Tab* tab = FindTabByBrowser(browser)) {
    tab->hang_callback = nullptr;  // SES-006: nothing left to wait for.
    ResetTabAudio(tab);            // TAB-005: no page, no sound.
    HideNotice("hung:" + std::to_string(tab->id));
    tab->title = "Page crashed - reload to try again";
    tab->loading = false;
    PushState();
    ShowCrashedPage(tab, status, error_code);  // UI-040 (same title).
  }
}

bool VeyraWindow::OnBeforeDownload(
    CefRefPtr<CefBrowser> browser,
    CefRefPtr<CefDownloadItem> download_item,
    const CefString& suggested_name,
    CefRefPtr<CefBeforeDownloadCallback> callback) {
  std::string path;  // Empty = Chromium's default Downloads folder.
#if VEYRA_TEST_HOOKS
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  if (cl->HasSwitch("veyra-download-dir")) {
    constexpr char kSep = '/';  // Accepted by Chromium on Windows too.
    path = cl->GetSwitchValue("veyra-download-dir").ToString() + kSep +
           suggested_name.ToString();
  }
#endif
  callback->Continue(path, /*show_dialog=*/false);
  return true;
}

bool VeyraWindow::OnRequestMediaAccessPermission(
    CefRefPtr<CefBrowser> browser,
    CefRefPtr<CefFrame> frame,
    const CefString& requesting_origin,
    uint32_t requested_permissions,
    CefRefPtr<CefMediaAccessCallback> callback) {
  if (!alloy_tabs_) return false;  // Chrome-style tabs: Chrome's own UI.
  LOG(WARNING) << "Denied media access for " << diagnostics::RedactUrl(requesting_origin.ToString())
               << " (no permission UI yet)";
  callback->Cancel();
  return true;
}

bool VeyraWindow::OnShowPermissionPrompt(
    CefRefPtr<CefBrowser> browser,
    uint64_t prompt_id,
    const CefString& requesting_origin,
    uint32_t requested_permissions,
    CefRefPtr<CefPermissionPromptCallback> callback) {
  // --veyra-basics-test answers prompts itself (no bubble waits for a
  // click; app/core/basics_selftest.h).
#if VEYRA_TEST_HOOKS
  if (BasicsTest().active) {
    BasicsTest().permission_prompts.push_back(requesting_origin.ToString() + "|" +
                                              std::to_string(requested_permissions));
    callback->Continue(CEF_PERMISSION_RESULT_DENY);  // Nothing is ever shown.
    return true;
  }
#endif
  // A feature may answer it (DL-010: "download multiple files"), in both tab styles (a moved tab belongs to its
  // new window).
  VeyraWindow* prompt_owner = MovedTabOwner(browser);
  if (!prompt_owner) prompt_owner = this;
  if (Tab* tab = prompt_owner->FindTabByBrowser(browser)) {
    const TabInfo info = prompt_owner->MakeTabInfo(*tab);
    const std::string origin = requesting_origin.ToString();
    bool handled = false;
    prompt_owner->Features().ForEach([&](Feature& f) {
      if (!handled) handled = f.OnPermissionPrompt(info, origin, requested_permissions, callback);
    });
    if (handled) return true;
  }
  if (!alloy_tabs_) return false;  // Chrome-style tabs: Chrome's bubble.
  LOG(WARNING) << "Denied permission request 0x" << std::hex
               << requested_permissions << " for "
               << diagnostics::RedactUrl(requesting_origin.ToString()) << " (no permission UI yet)";
  callback->Continue(CEF_PERMISSION_RESULT_DENY);
  return true;
}

// ---------------------------------------------------------------------------
// UI bridge (see ui/BRIDGE.md)

bool VeyraWindow::OnQuery(CefRefPtr<CefBrowser> browser,
                          CefRefPtr<CefFrame> frame,
                          int64_t query_id,
                          const CefString& request,
                          bool persistent,
                          CefRefPtr<Callback> callback) {
  // A page in a tab moved to another window: that window answers.
  if (VeyraWindow* owner = MovedTabOwner(browser)) {
    return owner->OnQuery(browser, frame, query_id, request, persistent,
                          callback);
  }
  // Who is calling: the sidebar's main frame on veyra://ui/ (full access) or
  // the main frame of a tab showing an internal page (restricted).
  std::string page_host;
  Tab* calling_tab = nullptr;
  const std::string frame_url = frame->GetURL().ToString();
  if (IsUiBrowser(browser)) {
    if (frame->IsMain() && IsUiUrl(frame_url)) page_host = kUiHost;
  } else if (Tab* tab = FindTabByBrowser(browser);
             tab && !tab->closing && frame->IsMain()) {
    page_host = InternalPageHost(frame_url);
    calling_tab = tab;
    // Overlay-only pages never get their bridge host in a tab.
    if (IsOverlayOnlyPage(page_host)) page_host.clear();
  }
  if (page_host.empty()) {
    callback->Failure(403, "forbidden");
    return true;
  }
  const std::string raw = request.ToString();
  // WRK-001: a workspace document (up to 8 MiB of JSON, docs/bridge/workspace.md) is saved in one query.
  if (raw.size() > (IsWorkspaceHost(page_host) ? kMaxWorkspaceQueryBytes : kMaxQueryBytes)) {
    callback->Failure(413, "request too large");
    return true;
  }
  CefRefPtr<CefValue> value = CefParseJSON(raw, JSON_PARSER_RFC);
  if (!value || value->GetType() != VTYPE_DICTIONARY) {
    callback->Failure(400, "invalid json");
    return true;
  }
  CefRefPtr<CefDictionaryValue> msg = value->GetDictionary();
  if (msg->GetType("v") != VTYPE_INT || msg->GetInt("v") != 1 ||
      msg->GetType("cmd") != VTYPE_STRING) {
    callback->Failure(400, "invalid message");
    return true;
  }
  const std::string cmd = msg->GetString("cmd").ToString();
  CefRefPtr<CefDictionaryValue> args =
      msg->GetType("args") == VTYPE_DICTIONARY ? msg->GetDictionary("args")
                                               : CefDictionaryValue::Create();

  if (HandleCoreCommand(cmd, args, page_host, calling_tab, query_id, persistent,
                        callback)) {
    return true;
  }

  // The process-wide profile list (docs/bridge/profiles.md).
  if (cmd.rfind("profiles.", 0) == 0) {
    if (persistent || (page_host != kUiHost &&
                       !ProfileHub::AllowCommandFromPage(page_host, cmd))) {
      callback->Failure(403, "forbidden");
      return true;
    }
    ProfileHub::Get().HandleCommand(cmd, args, profile_, callback);
    return true;
  }

  // Feature commands ("history.search", ...) go to this window's profile.
  Feature* feature = Features().FindForCommand(cmd);
  if (!feature) {
    callback->Failure(404, "unknown command");
    return true;
  }
  if (page_host != kUiHost && !feature->AllowCommandFromPage(page_host, cmd)) {
    LOG(WARNING) << "Page veyra://" << page_host << "/ may not call " << cmd;
    callback->Failure(403, "forbidden");
    return true;
  }
  if (persistent) {
    callback->Failure(400, "only events.subscribe may be persistent");
    return true;
  }
  BridgeRequest req;
  req.cmd = cmd;
  req.args = args;
  req.page_host = page_host;
  req.window_id = window_id_;
  req.tab_id = calling_tab ? calling_tab->id : 0;
  req.is_private = is_private_;
  feature->HandleCommand(req, callback);
  return true;
}

bool VeyraWindow::HandleCoreCommand(const std::string& cmd,
                                    CefRefPtr<CefDictionaryValue> args,
                                    const std::string& page_host,
                                    Tab* calling_tab,
                                    int64_t query_id,
                                    bool persistent,
                                    CefRefPtr<Callback> callback) {
  auto int_arg = [&](const char* key, int fallback) {
    return args->GetType(key) == VTYPE_INT ? args->GetInt(key) : fallback;
  };
  auto string_arg = [&](const char* key) {
    return args->GetType(key) == VTYPE_STRING ? args->GetString(key).ToString()
                                              : std::string();
  };

#if VEYRA_TEST_HOOKS
  // --veyra-wheel-test (UI-060): the Quick Wheel's test commands, sidebar only.
  if (page_host == "ui" && cmd.rfind("wheel.test", 0) == 0 && HandleWheelTestCommand(cmd, args, callback)) {
    return true;
  }
#endif

  if (cmd == "events.subscribe") {
    if (!persistent) {
      callback->Failure(400, "events.subscribe must be persistent");
      return true;
    }
    if (calling_tab) {
      page_subscriptions_[calling_tab->id] = {callback, query_id, page_host};
      return true;  // Kept open; feature events only.
    }
    events_callback_ = callback;
    events_query_id_ = query_id;
    PushState();
    PushLayout();
    PushExtensions();
    RefreshExtensions(/*force=*/true);
    return true;  // Kept open; Success() is called once per event.
  }

  // KEY-002: Settings > Keyboard shortcuts (app/core/veyra_window_shortcuts.cc); it replies.
  if (calling_tab && page_host == "settings" && cmd.rfind("shortcuts.", 0) == 0) {
    return HandleShortcutsBridge(cmd, args, calling_tab->id, callback);
  }
  // Internal pages: only these core commands, acting on their own tab.
  if (calling_tab) {
    if (cmd == "nav.go") {
      // Navigates the calling tab (e.g. the new tab page's search box).
      const std::string text = string_arg("text");
      const std::string url = text.size() <= 8192 ? Resolve(text) : std::string();
      // A workspace document (WRK-001) is the one internal page a page may open here (history entries).
      if (url.empty() || !IsTabPageOpenableUrl(url) || (IsVeyraUrl(url) && !IsWorkspaceDocUrl(url)) ||
          !calling_tab->browser) {
        callback->Failure(400, "invalid url");
        return true;
      }
      calling_tab->url = url;
      calling_tab->browser->GetMainFrame()->LoadURL(url);
      PushState();
    } else if (cmd == "tabs.new") {
      const std::string url = Resolve(string_arg("url"));
      if (url.empty() || IsUiUrl(url) || !IsTabPageOpenableUrl(url)) {
        callback->Failure(400, "invalid url");
        return true;
      }
      NewTab(url, /*activate=*/args->GetType("background") != VTYPE_BOOL ||
                      !args->GetBool("background"));
    } else if (cmd == "nav.reload" && page_host == kErrorPageHost) {
      // The error page's Retry button (docs/bridge/error.md).
      RetryErrorPage(calling_tab->id);
    } else if (cmd == "nav.reload" && IsWorkspaceHost(page_host)) {
      // The error page standing in for a workspace page this bundle lacks (app/core/ui_scheme.cc): Retry.
      if (calling_tab->browser) calling_tab->browser->Reload();
    } else if (cmd == "commands.runPage" && page_host == "settings") {
      // UI-023 intent search: the few commands Settings may run (they open a
      // page or set the theme; ui/src/lib/intent/lexicon.ts SETTINGS_ACTIONS).
      static const std::set<std::string> kSettingsActions = {
          "downloads.open",     "history.open",       "bookmarks.manager",  "extensions.manage",
          "vault.open",         "settings.themeDark", "settings.themeLight", "settings.themeSystem"};
      const std::string id = string_arg("id");
      if (!kSettingsActions.contains(id) || !RunCommand(id)) {
        callback->Failure(404, "unknown action");
        return true;
      }
    } else {
      return false;  // Maybe a feature command.
    }
    callback->Success("{\"ok\":true}");
    return true;
  }

  // Sidebar (full access).
  // TAB-016/017 (app/core/veyra_window_undo.cc, veyra_window_ghost.cc): their
  // own commands, and an undo record for the undoable commands below.
  if (HandleTabsPlus2Command(cmd, args, callback)) return true;
  if (HandleSpacesCommand(cmd, args, callback)) return true;  // WS-002 / TAB-013 (veyra_window_spaces.cc).
  UndoScope undo_scope(this, UndoKindOf(cmd, args));
  Tab* active = ActiveTab();
  if (cmd == "ui.ready") {
    sidebar_field_open_ = false;  // A reloaded sidebar has no open field.
    PushState();
    NotifyFeatures([this](Feature& f) { f.OnSidebarReady(window_id_); });
    // A "focusAddress" sent before the sidebar was listening (a new window
    // focuses its address field right away) was lost: send it again now
    // instead of waiting for the tab to finish creating or loading (PERF-002).
    if (active && focus_address_for_tab_ == active->id) FocusAddressField();
    perf::OnSidebarReady(ui_browser_);  // PERF-001 milestones (perf runs only).
  } else if (cmd == "ui.focus") {
    // The user clicked the sidebar or focused one of its fields: make sure the
    // keys really go there (a tab's child window may still hold the OS focus,
    // which a click on the sidebar's view does not take away).
    // {field: true}: a tab's name field opened and keeps the keys until
    // {field: false} (TAB-014, sidebar_field_open_).
    if (args->GetType("field") == VTYPE_BOOL) sidebar_field_open_ = args->GetBool("field");
    if (args->GetType("field") != VTYPE_BOOL || sidebar_field_open_) FocusSidebar();
  } else if (cmd == "nav.go") {
    const std::string text = string_arg("text");
    if (text.size() > 8192) {
      callback->Failure(400, "text too long");
      return true;
    }
    // "search": true (a search suggestion row): always a default-engine search.
    Navigate(text, args->GetType("search") == VTYPE_BOOL && args->GetBool("search"));
  } else if (cmd == "nav.back") {
    if (active && active->browser) active->browser->GoBack();
  } else if (cmd == "nav.forward") {
    if (active && active->browser) active->browser->GoForward();
  } else if (cmd == "nav.history" || cmd == "nav.goToOffset") {
    // Back / Forward history menus (PG-001, app/core/veyra_window_nav.cc).
    return HandleNavHistoryCommand(cmd, args, callback);
  } else if (cmd == "nav.reload") {
    if (active && active->browser) active->browser->Reload();
  } else if (cmd == "nav.stop") {
    if (active && active->browser) active->browser->StopLoad();
  } else if (cmd == "tabs.new") {
    const std::string url = string_arg("url");
    const bool search = args->GetType("search") == VTYPE_BOOL && args->GetBool("search");
    const std::string resolved = url.empty() ? kNewTabUrl : Resolve(url, search);
    NewTab(resolved.empty() || IsUiUrl(resolved) ? kNewTabUrl : resolved, true);
    if (url.empty()) FocusAddressField();
  } else if (cmd == "tabs.activate") {
    ActivateTab(int_arg("id", 0));
  } else if (cmd == "tabs.close") {
    CloseTab(int_arg("id", 0));
  } else if (cmd == "window.new" || cmd == "window.newPrivate") {
    // In a fresh task: the reply goes out first (WIN-001, INC-001).
    const bool is_private = cmd == "window.newPrivate";
    CefPostTask(TID_UI, base::BindOnce(
                            [](bool p, int64_t profile) {
                              VeyraWindow::Create({}, 0, p, profile);
                            },
                            is_private, profile_->id()));
  } else if (cmd == "tabs.zoom") {
    // {"delta": -1|1} zooms out/in one Chrome step, {"reset": true} resets.
    const bool reset = args->GetType("reset") == VTYPE_BOOL && args->GetBool("reset");
    const int delta = int_arg("delta", 0);
    if (!reset && delta != 1 && delta != -1) {
      callback->Failure(400, "expected {delta: -1|1} or {reset: true}");
      return true;
    }
    ZoomActiveTab(reset ? 0 : delta);
  } else if (cmd == "tabs.print") {
    if (!PrintActiveTab()) {
      callback->Failure(409, "no active tab");
      return true;
    }
  } else if (cmd == "tabs.find") {
    if (!FindInActiveTab()) {
      callback->Failure(409, "find is not available for this tab");
      return true;
    }
  } else if (cmd == "app.quit") {
    // Closes every window through the normal close path (unload handlers,
    // session save); the app exits after the last one.
    CefPostTask(TID_UI, base::BindOnce(&VeyraWindow::CloseAll));
  } else if (cmd == "extensions.open") {
    const std::string id = string_arg("id");
    if (is_private_) {
      // INC-004: extensions do not run in private windows (Chromium keeps
      // them off in off-the-record profiles unless allowed).
      callback->Failure(409, "extensions are off in private windows");
      return true;
    }
    auto it = std::find_if(extensions_.begin(), extensions_.end(),
                           [&](const ExtensionInfo& e) { return e.id == id; });
    if (it == extensions_.end() || !it->enabled) {
      callback->Failure(404, "unknown extension");
      return true;
    }
    if (it->popup_url.empty()) {
      callback->Failure(409, "extension has no popup");
      return true;
    }
    // Where the button is (EXT-009): the popup floats next to it.
    std::optional<CefRect> button;
    if (args->GetType("anchor") == VTYPE_DICTIONARY) {
      CefRefPtr<CefDictionaryValue> a = args->GetDictionary("anchor");
      auto num = [&](const char* key) {
        if (a->GetType(key) == VTYPE_INT) return static_cast<double>(a->GetInt(key));
        if (a->GetType(key) == VTYPE_DOUBLE) return a->GetDouble(key);
        return -1.0;
      };
      const double x = num("x"), y = num("y"), w = num("width"), h = num("height");
      if (x >= 0 && y >= 0 && w > 0 && h > 0 && w < 4096 && h < 4096 && x < 8192 && y < 8192) {
        button = CefRect(static_cast<int>(std::lround(x)), static_cast<int>(std::lround(y)),
                         static_cast<int>(std::lround(w)), static_cast<int>(std::lround(h)));
      }
    }
    OpenExtensionPopup(id, button);
  } else if (cmd == "extensions.manage" || cmd == "extensions.options" || cmd == "extensions.siteAccess" ||
             cmd == "extensions.setSiteAccess" || cmd == "extensions.remove") {
    // EXT-011 (app/core/veyra_window_extensions.cc); they reply.
    return HandleExtensionMenuCommand(cmd, args, callback);
  } else if (cmd == "extensions.refresh") {
    RefreshExtensions(/*force=*/true);
  } else if (cmd.rfind("commands.", 0) == 0 || cmd == "palette.open") {  // OMN-011: commands.list, ...
    return HandleCommandBridge(cmd, args, callback);
  } else if (cmd.rfind("sidebar.", 0) == 0 || cmd == "frame.colors" || cmd == "window.stateTest" ||
             cmd == "window.noticeTest" || cmd == "window.macInputTest" || cmd == "window.macTabWindowsTest" ||
             cmd == "window.focusTest") {
    // Tab panel and title area (app/core/veyra_window_frame.cc); they reply.
    return HandleFrameCommand(cmd, args, callback);
  } else if (cmd.rfind("split.", 0) == 0 || cmd.rfind("linkPreview.", 0) == 0) {
    // WS-001 split view and link preview (app/core/veyra_window_split.cc, veyra_window_preview.cc).
    return HandleSplitCommand(cmd, args, callback) || HandlePreviewCommand(cmd, args, callback);
  } else if (cmd.rfind("tabs.", 0) == 0 || cmd.rfind("groups.", 0) == 0) {
    // Tab strip commands (app/core/veyra_window_tabs.cc); they reply.
    if (HandleTabStripCommand(cmd, args, callback)) return true;
    // Tabs pack (app/core/veyra_window_tabsplus.cc).
    if (HandleTabsPlusCommand(cmd, args, callback)) return true;
    return false;
  } else {
    return false;  // Maybe a feature command.
  }
  callback->Success("{\"ok\":true}");
  return true;
}

void VeyraWindow::OnQueryCanceled(CefRefPtr<CefBrowser> browser,
                                  CefRefPtr<CefFrame> frame,
                                  int64_t query_id) {
  if (VeyraWindow* owner = MovedTabOwner(browser)) {
    return owner->OnQueryCanceled(browser, frame, query_id);
  }
  // Query ids are unique per router only, and a moved tab's queries come
  // from another window's router: match the browser too.
  if (IsUiBrowser(browser) && query_id == events_query_id_) {
    events_callback_ = nullptr;
    events_query_id_ = 0;
  }
  if (const Tab* tab = FindTabByBrowser(browser)) {
    auto it = page_subscriptions_.find(tab->id);
    if (it != page_subscriptions_.end() && it->second.query_id == query_id) {
      page_subscriptions_.erase(it);
    }
  }
}

void VeyraWindow::BroadcastEvent(const std::string& name,
                                 CefRefPtr<CefDictionaryValue> data) {
  CefRefPtr<CefDictionaryValue> event = CefDictionaryValue::Create();
  event->SetString("event", name);
  // Copy: SetDictionary takes ownership of an unowned value and invalidates
  // it, and the same |data| goes to every window.
  event->SetDictionary("data", data ? data->Copy(false) : CefDictionaryValue::Create());
  CefRefPtr<CefValue> value = CefValue::Create();
  value->SetDictionary(event);
  const std::string json = CefWriteJSON(value, JSON_WRITER_DEFAULT);
  if (events_callback_) events_callback_->Success(json);
  // Tab pages get only their own features' events (internal_pages.h, PageEventDeliveryFor).
  std::string signal_json;
  for (const auto& [tab_id, sub] : page_subscriptions_) {
    if (!sub.callback) continue;
    switch (PageEventDeliveryFor(sub.page_host, name)) {
      case PageEventDelivery::kFull:
        sub.callback->Success(json);
        break;
      case PageEventDelivery::kSignal:
        if (signal_json.empty()) {
          CefRefPtr<CefDictionaryValue> signal = CefDictionaryValue::Create();
          signal->SetString("event", name);
          signal->SetDictionary("data", CefDictionaryValue::Create());
          CefRefPtr<CefValue> signal_value = CefValue::Create();
          signal_value->SetDictionary(signal);
          signal_json = CefWriteJSON(signal_value, JSON_WRITER_DEFAULT);
        }
        sub.callback->Success(signal_json);
        break;
      case PageEventDelivery::kNone:
        break;
    }
  }
}

void VeyraWindow::SendEventToTab(int tab_id, const std::string& name,
                                 CefRefPtr<CefDictionaryValue> data) {
  auto it = page_subscriptions_.find(tab_id);
  if (it == page_subscriptions_.end() || !it->second.callback) return;
  CefRefPtr<CefDictionaryValue> event = CefDictionaryValue::Create();
  event->SetString("event", name);
  event->SetDictionary("data", data ? data->Copy(false) : CefDictionaryValue::Create());
  CefRefPtr<CefValue> value = CefValue::Create();
  value->SetDictionary(event);
  it->second.callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT));
}

TabInfo VeyraWindow::MakeTabInfo(const Tab& tab) const {
  TabInfo info;
  info.window_id = window_id_;
  info.tab_id = tab.id;
  info.url = tab.url;
  info.title = tab.title;
  info.custom_title = tab.custom_title;
  info.active = tab.id == active_tab_id_;
  info.pinned = tab.pinned;
  info.group_id = tab.group;
  info.favicon = tab.favicon;
  info.is_private = is_private_;
  info.browser_id = tab.browser ? tab.browser->GetIdentifier() : 0;
  info.sleeping = tab.lazy && !tab.browser;
  info.capturing = tab.capturing;
  info.audible = tab.audible.shown();
  info.muted = tab.muted;
  info.keep_awake = tab.keep_awake;  // MEM-009.
  FillSplitInfo(info);  // WS-001: its split view pair (session).
  info.mirror_id = tab.mirror_id;
  info.space = tab.space;  // WS-002.
  info.last_used_ms = tab.last_used_ms;  // TAB-013.
  info.ghost = tab.ghost;  // TAB-017.
  info.ghost_minutes = tab.ghost_minutes;
  if (tab.ghost) info.ghost_last_used_ms = tab.ghost_clock.LastUsedWallMs(GhostSteadyMs(), GhostWallMs());
  int index = 0;
  for (const auto& t : tabs_) {
    if (t.get() == &tab) break;
    if (!t->closing) ++index;
  }
  info.index = index;
  return info;
}

// ---------------------------------------------------------------------------
// FeatureHost (app/features/feature.h)

// One per profile: everything is scoped to the windows of |profile_|
// (private windows opened from it included).
class WindowFeatureHost : public FeatureHost {
 public:
  explicit WindowFeatureHost(BrowserProfile* profile) : profile_(profile) {
    // TB-004: the bookmarks bar pref (Ctrl+Shift+B, the settings page) shows
    // or hides the bar in every window of the profile.
    // KEY-002: the profile's custom shortcuts (synced per platform; read by
    // every window's command registry, veyra_window_shortcuts.cc).
    profile_->prefs().Register(commands::kShortcutsWinPref, std::string());
    profile_->prefs().Register(commands::kShortcutsMacPref, std::string());
    prefs_observer_ = profile_->prefs().AddObserver([this](const std::string& key) {
      if (key == commands::kShortcutsWinPref || key == commands::kShortcutsMacPref) {
        for (VeyraWindow* w : Windows()) w->OnShortcutsChanged();
        return;
      }
      // TAB-008: hover cards / thumbnails turned off drop the pictures.
      if (key == settings::kHoverCardsKey || key == settings::kHoverThumbnailsKey) {
        for (VeyraWindow* w : Windows()) w->OnHoverPrefsChanged();
        return;
      }
      // VT-006: the auto-hiding panel and its timings, in every window.
      if (key.rfind("appearance.autoHide", 0) == 0) {
        for (VeyraWindow* w : Windows()) w->ApplyAutoHidePrefs();
        return;
      }
      // TAB-017 / TAB-018: the tab list shows the new titles / closing times.
      if (key == settings::kShortTitlesKey || key == settings::kGhostDurationKey) {
        for (VeyraWindow* w : Windows()) w->PushState();
        return;
      }
      // WS-001: the pages learn how a link opens in the link preview.
      if (key == settings::kLinkPreviewKey) {
        for (VeyraWindow* w : Windows()) w->OnLinkPreviewPrefChanged();
        return;
      }
      // WS-002: the list of spaces changed (here, in another window, or by sync); TAB-013: the automatic cleanup.
      if (key == spaces::kListPref) {
        for (VeyraWindow* w : Windows()) w->OnSpaceListChanged();
        return;
      }
      if (key == spaces::kAutoClosePref) {
        for (VeyraWindow* w : Windows()) w->ScheduleAutoClose();
        return;
      }
      if (key != bookmarks_bar::kShowBarPref) return;
      for (VeyraWindow* w : Windows()) w->ApplyBookmarksBarVisibility();
    });
  }
  ~WindowFeatureHost() override { profile_->prefs().RemoveObserver(prefs_observer_); }

  void SetBookmarksBar(std::vector<bookmarks_bar::Item> items) override {
    CEF_REQUIRE_UI_THREAD();
    profile_->set_bookmarks_bar(std::move(items));
    for (VeyraWindow* w : Windows()) w->OnBookmarksBarChanged();
  }

  prefs::Prefs& Prefs() override { return profile_->prefs(); }

  CefRefPtr<CefRequestContext> RequestContext() const override {
    return profile_->context();
  }

  void SetSearchTemplate(const std::string& search_template) override {
    profile_->set_search_template(search_template);
  }

  void SetSearchKeywords(const std::string& source,
                         std::vector<SearchKeyword> keywords) override {
    profile_->set_search_keywords(source, std::move(keywords));
  }

  std::vector<SearchKeyword> SearchKeywords() const override {
    return profile_->search().keywords;
  }

  CefRefPtr<CefRequestContext> PrivateRequestContext() const override {
    return g_private_context;
  }

  CefRefPtr<CefResourceRequestHandler> RequestHandlers() override {
    CEF_REQUIRE_UI_THREAD();
    // Not cached: a profile that is unloaded and opened again has new
    // feature instances.
    std::vector<CefRefPtr<CefResourceRequestHandler>> handlers;
    profile_->features().ForEach(
        [&handlers](Feature& f) { handlers.push_back(f.GetResourceRequestHandler()); });
    return CombineResourceRequestHandlers(std::move(handlers));
  }

  std::string DataDir() const override {
    const std::string dir = profile_->data_dir();
    if (dir.empty()) return {};
    std::error_code ec;
    std::filesystem::create_directories(veyra::PathFromUtf8(dir), ec);
    // REL-007: no path (it names the Windows user).
    if (ec) LOG(ERROR) << "Cannot create the profile data folder: " << ec.message();
    return dir;
  }

  void Broadcast(const std::string& event,
                 CefRefPtr<CefDictionaryValue> data) override {
    CEF_REQUIRE_UI_THREAD();
    for (VeyraWindow* win : Windows()) win->BroadcastEvent(event, data);
  }

  void SendToWindow(int window_id, const std::string& event,
                    CefRefPtr<CefDictionaryValue> data) override {
    CEF_REQUIRE_UI_THREAD();
    for (VeyraWindow* win : Windows()) {
      if (win->window_id_ == window_id) win->BroadcastEvent(event, data);
    }
  }

  void SendToTab(int tab_id, const std::string& event,
                 CefRefPtr<CefDictionaryValue> data) override {
    CEF_REQUIRE_UI_THREAD();
    for (VeyraWindow* win : Windows()) {
      if (win->FindTabById(tab_id)) {
        win->SendEventToTab(tab_id, event, data);
        return;
      }
    }
  }

  void Cue(std::string_view cue, bool is_private) override {
    CEF_REQUIRE_UI_THREAD();
    profile_->features().ForEach([&](Feature& f) { f.OnCue(cue, is_private); });
  }

  void OpenUrl(const std::string& url, OpenDisposition disposition,
               int tab_id) override {
    CEF_REQUIRE_UI_THREAD();
    if (url.empty() || IsUiUrl(url)) return;
    // A URL opened for a tab acts in that tab's window: links from a private
    // tab stay in its private window (INC-001).
    VeyraWindow* tab_window = nullptr;
    VeyraWindow::Tab* tab = nullptr;
    for (VeyraWindow* w : Windows()) {
      if (VeyraWindow::Tab* t = tab_id ? w->FindTabById(tab_id) : nullptr) {
        tab_window = w;
        tab = t;
        break;
      }
    }
    if (tab_window && (!tab_window->window_ || tab_window->closing_)) {
      tab_window = nullptr;
    }
    if (disposition == OpenDisposition::kNewWindow) {
      VeyraWindow::Create({url}, 0, tab_window && tab_window->is_private_,
                          profile_->id());
      return;
    }
    // Otherwise the profile's most recently active window.
    VeyraWindow* win = tab_window;
    if (!win) {
      for (VeyraWindow* w : Windows()) {
        if (!w->window_ || w->closing_) continue;
        if (!win || w->last_active_seq_ > win->last_active_seq_) win = w;
      }
    }
    if (!win || !win->window_) {
      VeyraWindow::Create({url}, 0, false, profile_->id());
      return;
    }
    if (disposition == OpenDisposition::kCurrentTab) {
      if (tab_window && tab->browser && !tab->closing) {
        tab->url = url;
        tab->browser->GetMainFrame()->LoadURL(url);
        win->PushState();
        return;
      }
      if (VeyraWindow::Tab* active = win->ActiveTab();
          active && active->browser && tab_id == 0) {
        active->url = url;
        active->browser->GetMainFrame()->LoadURL(url);
        win->PushState();
        return;
      }
    }
    win->NewTab(url, disposition != OpenDisposition::kBackgroundTab);
  }

  void OpenWindow(const std::vector<std::string>& urls, int active_index,
                  bool is_private) override {
    CEF_REQUIRE_UI_THREAD();
    VeyraWindow::Create(urls, active_index, is_private, profile_->id());
  }

  void RestoreWindow(const RestoredWindow& window) override {
    CEF_REQUIRE_UI_THREAD();
    VeyraWindow::CreateRestored(window, /*is_private=*/false, profile_->id());
  }

  void RestoreTab(const RestoredTab& tab, const TabGroupInfo* group) override {
    CEF_REQUIRE_UI_THREAD();
    VeyraWindow* win = VeyraWindow::NormalWindowOf(profile_);
    if (!win) {
      RestoredWindow window;
      window.tabs.push_back(tab);
      window.tabs.back().group_id = group ? group->id : 0;
      if (group) window.groups.push_back(*group);
      VeyraWindow::CreateRestored(window, false, profile_->id());
      return;
    }
    win->RestoreTabHere(tab, group);
  }

  void CloseAllWindows() override {
    CEF_REQUIRE_UI_THREAD();
    VeyraWindow::CloseAll();
  }

  void CloseTab(int tab_id) override {
    CEF_REQUIRE_UI_THREAD();
    for (VeyraWindow* win : Windows()) {
      if (win->FindTabById(tab_id)) {
        win->CloseTab(tab_id);
        return;
      }
    }
  }

  void ActivateTab(int tab_id) override {
    CEF_REQUIRE_UI_THREAD();
    for (VeyraWindow* win : Windows()) {
      if (win->FindTabById(tab_id)) {
        win->ActivateTab(tab_id);
        if (win->window_) win->window_->Activate();
        return;
      }
    }
  }

  bool FindTabByBrowserId(int browser_id, TabInfo* out) const override {
    CEF_REQUIRE_UI_THREAD();
    for (VeyraWindow* win : Windows()) {
      for (const auto& tab : win->tabs_) {
        if (tab->browser && tab->browser->GetIdentifier() == browser_id) {
          if (out) *out = win->MakeTabInfo(*tab);
          return true;
        }
      }
    }
    return false;
  }

  bool ShowNotice(const Notice& notice) override {
    CEF_REQUIRE_UI_THREAD();
    VeyraWindow* win = VeyraWindow::NormalWindowOf(profile_);
    if (!win || !win->window_) return false;
    // One window shows it: drop copies an earlier window may still show.
    for (VeyraWindow* w : Windows()) {
      if (w != win) w->HideNotice(notice.id);
    }
    win->ShowNotice({notice.id, notice.text, notice.actions, 0, notice.style});
    return true;
  }

  void HideNotice(const std::string& id) override {
    CEF_REQUIRE_UI_THREAD();
    for (VeyraWindow* win : Windows()) win->HideNotice(id);
  }

  bool ShowTabNotice(int tab_id, const Notice& notice) override {
    CEF_REQUIRE_UI_THREAD();
    for (VeyraWindow* win : Windows()) {
      VeyraWindow::Tab* tab = win->FindTabById(tab_id);
      if (!tab) continue;
      if (tab->closing || !win->window_ || win->closing_) return false;
      // The bar is hidden while the page covers the screen: it leaves first.
      if (win->page_fullscreen_tab_ == tab_id) win->ExitPageFullscreen();
      win->ShowNotice({notice.id, notice.text, notice.actions, tab_id, notice.style});
      return true;
    }
    return false;
  }

  bool FocusedPageTab(TabInfo* out) const override {
    CEF_REQUIRE_UI_THREAD();
    if (!VeyraWindow::HasActiveWindow()) return false;
    VeyraWindow* win = g_active_window;
    if (win->profile_ != profile_) return false;
    VeyraWindow::Tab* tab = win->ActiveTab();
    if (!tab || tab->closing || tab->lazy || !tab->browser) return false;
    if (tab->browser->GetIdentifier() != win->last_focused_browser_id_) return false;
    if (out) *out = win->MakeTabInfo(*tab);
    return true;
  }

  void LeavePage(int tab_id) override {
    CEF_REQUIRE_UI_THREAD();
    for (VeyraWindow* win : Windows()) {
      VeyraWindow::Tab* tab = win->FindTabById(tab_id);
      if (!tab) continue;
      if (tab->closing || !tab->browser) return;
      if (tab->browser->CanGoBack()) {
        tab->browser->GoBack();
      } else {
        tab->url = kNewTabPageUrl;
        tab->browser->GetMainFrame()->LoadURL(kNewTabPageUrl);
        win->PushState();
      }
      return;
    }
  }

  void RunSaveDialog(int window_id, const std::string& title, const std::string& default_path,
                     const std::vector<std::string>& accept,
                     std::function<void(std::string)> done) override {
    CEF_REQUIRE_UI_THREAD();
    VeyraWindow* win = nullptr;
    for (VeyraWindow* w : Windows()) {
      if (w->window_id_ == window_id) win = w;
    }
    if (!win) win = VeyraWindow::NormalWindowOf(profile_);
    CefRefPtr<CefBrowser> browser;
    if (win) {
      // The active page's browser (as the passwords export does), else the sidebar's.
      if (VeyraWindow::Tab* tab = win->ActiveTab(); tab && tab->browser && !tab->closing) {
        browser = tab->browser;
      } else {
        browser = win->ui_browser_;
      }
    }
    if (!browser) return done(std::string());
    class Callback : public CefRunFileDialogCallback {
     public:
      explicit Callback(std::function<void(std::string)> done) : done_(std::move(done)) {}
      void OnFileDialogDismissed(const std::vector<CefString>& paths) override {
        if (done_) done_(paths.empty() ? std::string() : paths[0].ToString());
        done_ = nullptr;
      }

     private:
      std::function<void(std::string)> done_;
      IMPLEMENT_REFCOUNTING(Callback);
    };
    std::vector<CefString> filters(accept.begin(), accept.end());
    browser->GetHost()->RunFileDialog(FILE_DIALOG_SAVE, title, default_path, filters,
                                      new Callback(std::move(done)));
  }

  int ActiveWindowId() const override {
    CEF_REQUIRE_UI_THREAD();
    VeyraWindow* win = VeyraWindow::NormalWindowOf(profile_);
    return win ? win->window_id_ : 0;
  }

  void SleepTab(int tab_id, std::function<void(tabs::SleepOutcome)> done) override {
    CEF_REQUIRE_UI_THREAD();
    for (VeyraWindow* win : Windows()) {
      if (win->FindTabById(tab_id)) {
        win->SleepTab(tab_id, /*manual_single=*/false, std::move(done));
        return;
      }
    }
    if (done) done(tabs::SleepOutcome::kUnknownTab);
  }

  std::vector<TabInfo> AllTabs() const override {
    std::vector<TabInfo> out;
    for (VeyraWindow* win : Windows()) {
      for (const auto& tab : win->tabs_) {
        if (!tab->closing) out.push_back(win->MakeTabInfo(*tab));
      }
    }
    return out;
  }

  // ---- Mirrored tab groups (app/core/veyra_window_mirror.cc).
  std::vector<TabGroupInfo> AllGroups() const override {
    std::vector<TabGroupInfo> out;
    for (VeyraWindow* win : MirrorWindows()) {
      for (TabGroupInfo g : win->GroupInfos()) {
        g.window_id = win->window_id_;
        out.push_back(std::move(g));
      }
    }
    return out;
  }
  void SetGroupMirrorId(int group_id, const std::string& mirror_id) override {
    for (VeyraWindow* win : MirrorWindows()) {
      if (win->SetGroupMirrorId(group_id, mirror_id)) return;
    }
  }
  void SetTabMirrorId(int tab_id, const std::string& mirror_id) override {
    for (VeyraWindow* win : MirrorWindows()) {
      if (win->SetTabMirrorId(tab_id, mirror_id)) return;
    }
  }
  int OpenGroup(const TabGroupInfo& group, const std::vector<RestoredTab>& tabs) override {
    VeyraWindow* win = VeyraWindow::NormalWindowOf(profile_);
    return win && win->window_ && !win->closing_ ? win->OpenMirrorGroup(group, tabs) : 0;
  }
  int OpenTabInGroup(int group_id, int index, const RestoredTab& tab) override {
    VeyraWindow* win = WindowOfGroup(group_id);
    return win ? win->OpenMirrorTab(group_id, index, tab) : 0;
  }
  bool MoveTabToGroup(int tab_id, int group_id, int index) override {
    VeyraWindow* to = WindowOfGroup(group_id);
    VeyraWindow* from = nullptr;
    for (VeyraWindow* win : MirrorWindows()) {
      if (win->FindTabById(tab_id)) from = win;
    }
    if (!to || !from) return false;
    if (from == to) return to->MoveTabIntoGroup(tab_id, group_id, index);
    // Another window: reopened there (asleep) with the same mirror ID, closed here.
    const VeyraWindow::Tab* tab = from->FindTabById(tab_id);
    RestoredTab t;
    t.url = tab->url;
    t.title = tab->title;
    t.custom_title = tab->custom_title;
    t.favicon = tab->favicon;
    t.mirror_id = tab->mirror_id;
    from->SetTabMirrorId(tab_id, "");
    if (!to->OpenMirrorTab(group_id, index, t)) return false;
    from->CloseTabKeepWindow(tab_id);
    return true;
  }
  bool RetargetSleepingTab(int tab_id, const RestoredTab& tab) override {
    for (VeyraWindow* win : MirrorWindows()) {
      if (win->FindTabById(tab_id)) return win->RetargetSleepingTab(tab_id, tab);
    }
    return false;
  }
  bool SetGroupLook(int group_id, const std::string& title, const std::string& color) override {
    VeyraWindow* win = WindowOfGroup(group_id);
    return win && win->UpdateGroup(group_id, title, color, std::nullopt);
  }
  void UngroupTabs(const std::vector<int>& tab_ids) override {
    for (VeyraWindow* win : MirrorWindows()) {
      std::vector<int> here;
      for (int id : tab_ids) {
        if (win->FindTabById(id)) here.push_back(id);
      }
      if (!here.empty()) win->RemoveTabsFromGroup(here);
    }
  }
  void CloseTabKeepWindow(int tab_id) override {
    for (VeyraWindow* win : MirrorWindows()) {
      if (win->FindTabById(tab_id)) return win->CloseTabKeepWindow(tab_id);
    }
  }

  // ---- Pinned tabs in sync (SYNC-050, app/core/veyra_window_mirror.cc).
  int OpenPinnedTab(int index, const RestoredTab& tab) override {
    VeyraWindow* win = VeyraWindow::NormalWindowOf(profile_);
    return win && win->window_ && !win->closing_ ? win->OpenPinnedMirrorTab(index, tab) : 0;
  }
  bool MovePinnedTab(int tab_id, int index) override {
    for (VeyraWindow* win : MirrorWindows()) {
      if (win->FindTabById(tab_id)) return win->MovePinnedMirrorTab(tab_id, index);
    }
    return false;
  }
  bool SetTabPinned(int tab_id, bool pinned) override {
    for (VeyraWindow* win : MirrorWindows()) {
      if (win->FindTabById(tab_id)) return win->PinTab(tab_id, pinned);
    }
    return false;
  }

  // ---- Agent connector (AGT-004, app/features/agent).
  Feature* FeatureForCommand(std::string_view cmd) const override {
    CEF_REQUIRE_UI_THREAD();
    return profile_->features().FindForCommand(cmd);
  }
  bool RunWindowCommand(int window_id, const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                        BridgeCallback callback) override {
    CEF_REQUIRE_UI_THREAD();
    for (VeyraWindow* win : MirrorWindows()) {  // Open normal windows only (never private ones).
      if (win->window_id_ != window_id) continue;
      // As the sidebar (no calling tab); the agent feature allowed |cmd| already.
      if (!win->HandleCoreCommand(cmd, args ? args : CefDictionaryValue::Create(), "agent", nullptr, 0,
                                  /*persistent=*/false, callback)) {
        callback->Failure(404, "unknown command");
      }
      return true;
    }
    return false;
  }
  CefRefPtr<CefBrowser> TabBrowser(int tab_id) const override {
    CEF_REQUIRE_UI_THREAD();
    for (VeyraWindow* win : MirrorWindows()) {
      if (VeyraWindow::Tab* tab = win->FindTabById(tab_id); tab && !tab->closing) return tab->browser;
    }
    return nullptr;
  }
  int OpenBackgroundWindow(const std::string& url, bool keep_focus) override {
    CEF_REQUIRE_UI_THREAD();
    if (url.empty() || IsUiUrl(url)) return 0;
    VeyraWindow* front = keep_focus ? VeyraWindow::NormalWindowOf(profile_) : nullptr;
    RestoredWindow window;
    RestoredTab tab;
    tab.url = url;
    window.tabs.push_back(tab);
    const int id = VeyraWindow::CreateRestored(window, /*is_private=*/false, profile_->id(), 0,
                                               /*in_background=*/keep_focus);
    // The new window is shown without taking the focus (Windows: in_background). Where the OS activates it
    // anyway (macOS), the owner's window goes back in front, also once the new one has shown (activation arrives
    // asynchronously). Only then: Veyra never pulls itself in front of another app here.
    if (front && front->window_ && !front->closing_) {
      const int front_id = front->window_id_;
      BrowserProfile* profile = profile_;
      for (int delay : {0, 150, 600, 1500}) {
        CefPostDelayedTask(TID_UI,
                           base::BindOnce(
                               [](int front_id, int new_id, BrowserProfile* profile) {
                                 VeyraWindow* f = VeyraWindow::FromId(front_id);
                                 VeyraWindow* active = VeyraWindow::NormalWindowOf(profile);
                                 if (!f || !f->window_ || f->closing_ || !active || active->window_id_ != new_id) {
                                   return;
                                 }
                                 f->window_->Activate();
                               },
                               front_id, id, profile),
                           delay);
      }
    }
    return id;
  }
  int OpenTabInWindow(int window_id, const std::string& url, bool activate) override {
    CEF_REQUIRE_UI_THREAD();
    if (url.empty() || IsUiUrl(url)) return 0;
    for (VeyraWindow* win : MirrorWindows()) {
      if (win->window_id_ != window_id) continue;
      VeyraWindow::NewTabOptions options;  // At the end.
      options.activate = activate;
      const int id = win->InsertNewTab(url, options);
      win->PushState();
      return id;
    }
    return 0;
  }
  bool WakeTab(int tab_id) override {
    CEF_REQUIRE_UI_THREAD();
    for (VeyraWindow* win : MirrorWindows()) {
      VeyraWindow::Tab* tab = win->FindTabById(tab_id);
      if (!tab) continue;
      if (tab->closing) return false;
      win->EnsureTabCreated(tab);  // No-op when it is awake.
      return true;
    }
    return false;
  }
  void SetWindowBadge(int window_id, const std::string& badge) override {
    CEF_REQUIRE_UI_THREAD();
    for (VeyraWindow* win : MirrorWindows()) {
      if (win->window_id_ != window_id || win->window_badge_ == badge) continue;
      win->window_badge_ = badge;
      win->UpdateWindowTitle();
    }
  }
  bool NavigateTab(int tab_id, const std::string& url) override {
    CEF_REQUIRE_UI_THREAD();
    if (url.empty() || IsUiUrl(url)) return false;
    for (VeyraWindow* win : MirrorWindows()) {
      VeyraWindow::Tab* tab = win->FindTabById(tab_id);
      if (!tab) continue;
      if (tab->closing) return false;
      tab->url = url;
      if (tab->browser) {
        tab->browser->GetMainFrame()->LoadURL(url);
      } else {
        win->EnsureTabCreated(tab);  // A sleeping tab wakes on |url|.
      }
      win->PushState();
      return true;
    }
    return false;
  }

 private:
  // Normal windows of this profile that are open (mirrored groups never live
  // in private windows).
  std::vector<VeyraWindow*> MirrorWindows() const {
    std::vector<VeyraWindow*> out;
    for (VeyraWindow* w : Windows()) {
      if (!w->is_private_ && w->window_ && !w->closing_) out.push_back(w);
    }
    return out;
  }
  VeyraWindow* WindowOfGroup(int group_id) const {
    for (VeyraWindow* w : MirrorWindows()) {
      if (w->StripOfGroup(group_id)) return w;  // WS-002: in any of its spaces.
    }
    return nullptr;
  }

  // This profile's windows, in creation order.
  std::vector<VeyraWindow*> Windows() const {
    std::vector<VeyraWindow*> out;
    for (VeyraWindow* w : AllWindows()) {
      if (w->profile_ == profile_) out.push_back(w);
    }
    return out;
  }

  BrowserProfile* const profile_;
  int prefs_observer_ = 0;
};

// static
std::unique_ptr<FeatureHost> VeyraWindow::CreateFeatureHost(BrowserProfile* profile) {
  return std::make_unique<WindowFeatureHost>(profile);
}

void VeyraWindow::PushEvent(const std::string& name,
                            CefRefPtr<CefDictionaryValue> data) {
  if (!events_callback_) return;
  CefRefPtr<CefDictionaryValue> event = CefDictionaryValue::Create();
  event->SetString("event", name);
  event->SetDictionary("data", data);
  CefRefPtr<CefValue> value = CefValue::Create();
  value->SetDictionary(event);
  events_callback_->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT));
}

void VeyraWindow::PushState() {
  if (!events_callback_) return;
  PushEvent("state", StateData());
}

CefRefPtr<CefDictionaryValue> VeyraWindow::StateData() {
  CefRefPtr<CefListValue> list = CefListValue::Create();
  size_t i = 0;
  for (const auto& tab : tabs_) {
    if (tab->closing || tab->space != active_space_) continue;  // WS-002: the shown space's tabs.
    CefRefPtr<CefDictionaryValue> t = CefDictionaryValue::Create();
    t->SetInt("id", tab->id);
    // TAB-014: |title| is what the sidebar shows (the tab's name if it has
    // one); |pageTitle| the page's own, |renamed| whether they differ by name.
    t->SetString("title", tab->display_title());
    t->SetString("pageTitle", tab->title);
    t->SetBool("renamed", !tab->custom_title.empty());
    t->SetString("url", tab->url);
    t->SetBool("loading", tab->loading);
    FillTabState(t, *tab);  // favicon, pinned, group, audio, sleeping.
    list->SetDictionary(i++, t);
  }
  CefRefPtr<CefDictionaryValue> nav = CefDictionaryValue::Create();
  const Tab* active = ActiveTab();
  nav->SetBool("canGoBack", active && active->can_go_back);
  nav->SetBool("canGoForward", active && active->can_go_forward);
  nav->SetBool("loading", active && active->loading);
  const std::string url = active ? active->url : std::string();
  nav->SetString("url", url == kNewTabUrl ? std::string() : url);
  // No lock while an error page stands in for the URL (UI-040).
  const bool error_page = active && ShowsErrorPage(active->browser);
  nav->SetBool("secure", IsSecureUrl(url) && !error_page);

  CefRefPtr<CefDictionaryValue> data = CefDictionaryValue::Create();
  data->SetList("tabs", list);
  data->SetList("groups", GroupsState());  // GRP-001, in strip order.
  if (active) {
    data->SetInt("activeId", active->id);
  } else {
    data->SetNull("activeId");
  }
  data->SetDictionary("nav", nav);
  // Private windows (INC-003): the sidebar shows the private tint and label.
  data->SetBool("private", is_private_);
  // PRF-003: the window's profile (avatar button, tint) and how many exist.
  ProfileHub& hub = ProfileHub::Get();
  if (CefRefPtr<CefDictionaryValue> profile = hub.StateFor(profile_)) {
    data->SetDictionary("profile", profile);
  }
  data->SetInt("profileCount", static_cast<int>(hub.store().profiles().size()));
  return data;
}

// ---------------------------------------------------------------------------
// Extensions (EXT-003)

void VeyraWindow::RefreshExtensions(bool force) {
  if (profile_dir_.empty() || extension_scan_running_ || closing_) return;
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch())
                          .count();
  if (!force && now - last_extension_scan_ms_ < 3000) return;
  last_extension_scan_ms_ = now;
  extension_scan_running_ = true;
  // Disk reads happen on a file thread; the result comes back on the UI thread.
  CefPostTask(TID_FILE_USER_VISIBLE,
              base::BindOnce(
                  [](CefRefPtr<VeyraWindow> self, std::string dir) {
                    std::vector<ExtensionInfo> list = ScanInstalledExtensions(dir);
                    CefPostTask(TID_UI,
                                base::BindOnce(&VeyraWindow::OnExtensionsScanned,
                                               self, std::move(list)));
                  },
                  CefRefPtr<VeyraWindow>(this), profile_dir_));
}

void VeyraWindow::ScheduleExtensionRescan() {
  CefPostDelayedTask(TID_UI,
                     base::BindOnce(&VeyraWindow::RefreshExtensions,
                                    CefRefPtr<VeyraWindow>(this), true),
                     12000);
}

void VeyraWindow::OnExtensionsScanned(std::vector<ExtensionInfo> extensions) {
  extension_scan_running_ = false;
  // EXT-011: removed here but maybe still in the profile file; forgotten once gone.
  for (auto it = removed_extensions_.begin(); it != removed_extensions_.end();) {
    const std::string& id = *it;
    const size_t before = extensions.size();
    std::erase_if(extensions, [&](const ExtensionInfo& e) { return e.id == id; });
    it = extensions.size() == before ? removed_extensions_.erase(it) : std::next(it);
  }
  if (extensions == extensions_) return;
  extensions_ = std::move(extensions);
  PushExtensions();
#if VEYRA_TEST_HOOKS
  // Tests: --veyra-open-extension=<id> opens that popup once it is known.
  static bool test_popup_opened = false;
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  if (!test_popup_opened && cl->HasSwitch("veyra-open-extension")) {
    test_popup_opened = true;
    LOG(WARNING) << "Extensions found: " << extensions_.size();
    // Wait until startup focus changes are over, like a real click would.
    CefPostDelayedTask(
        TID_UI,
        base::BindOnce(&VeyraWindow::OpenExtensionPopup,
                       CefRefPtr<VeyraWindow>(this),
                       cl->GetSwitchValue("veyra-open-extension").ToString(),
                       std::optional<CefRect>()),
        4000);
  }
#endif
}

void VeyraWindow::PushExtensions() {
  if (!events_callback_) return;
  CefRefPtr<CefListValue> items = CefListValue::Create();
  size_t i = 0;
  for (const auto& ext : extensions_) {
    CefRefPtr<CefDictionaryValue> item = CefDictionaryValue::Create();
    item->SetString("id", ext.id);
    item->SetString("name", ext.name);
    if (ext.icon_data_url.empty()) {
      item->SetNull("icon");
    } else {
      item->SetString("icon", ext.icon_data_url);
    }
    item->SetBool("hasPopup", !ext.popup_url.empty());
    item->SetBool("hasOptions", !ext.options_url.empty());
    item->SetBool("enabled", ext.enabled);
    items->SetDictionary(i++, item);
  }
  CefRefPtr<CefDictionaryValue> data = CefDictionaryValue::Create();
  data->SetList("items", items);
  PushEvent("extensions", data);
}

void VeyraWindow::OpenExtensionPopup(const std::string& id, std::optional<CefRect> button) {
  auto it = std::find_if(extensions_.begin(), extensions_.end(),
                         [&](const ExtensionInfo& e) { return e.id == id; });
  if (it == extensions_.end() || it->popup_url.empty() || !ui_view_ || !window_) return;
  ExtensionPopup::Params p;
  p.extension_id = id;
  p.name = it->name;
  p.url = it->popup_url;
  // Anchor (EXT-009): the button, in screen DIP; the popup floats to the
  // right of the sidebar, top-aligned with it. Without a rect: the row's
  // usual place under the address field.
  const CefRect sidebar = ui_view_->GetBoundsInScreen();
  const CefRect local = button.value_or(CefRect(8, 84, 32, 32));
  p.anchor = CefRect(sidebar.x + local.x, sidebar.y + local.y, local.width, local.height);
  p.sidebar_right = sidebar.x + sidebar.width;
  Tab* active = ActiveTab();
  if (active && active->browser) {
    p.owner_url = active->browser->GetMainFrame()->GetURL().ToString();
  }
  // The extension lives in this window's profile (its own extension set).
  p.context = request_context_;
  p.opener = window_;
  p.opener_window_id = window_id_;
  // Theme: the sidebar's reported colors, so themes and tints follow.
  p.SetThemeColors(chrome_bg_, chrome_text_);
  // The sidebar shows the button pressed while its popup is open.
  p.on_state = [self = CefRefPtr<VeyraWindow>(this), id](bool open) {
    CefRefPtr<CefDictionaryValue> data = CefDictionaryValue::Create();
    data->SetString("id", id);
    data->SetBool("open", open);
    self->PushEvent("extensions.popup", data);
  };
  ExtensionPopup::Toggle(p);
}

}  // namespace veyra
