#include "app/core/veyra_window.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>

#include "app/core/extension_popup.h"
#include "app/core/internal_pages.h"
#include "app/core/ui_scheme.h"
#include "app/core/url_input.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_logging.h"
#include "include/cef_app.h"
#include "include/cef_command_line.h"
#include "include/cef_image.h"
#include "include/cef_parser.h"
#include "include/cef_request_context.h"
#include "include/views/cef_box_layout.h"
#include "include/views/cef_display.h"
#include "include/views/cef_fill_layout.h"
#include "include/base/cef_callback.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

constexpr int kSidebarWidth = 264;
constexpr size_t kMaxQueryBytes = 64 * 1024;
constexpr const char* kNewTabUrl = kNewTabPageUrl;

#if defined(OS_MAC)
constexpr uint32_t kPrimaryModifier = EVENTFLAG_COMMAND_DOWN;
#else
constexpr uint32_t kPrimaryModifier = EVENTFLAG_CONTROL_DOWN;
#endif

// Windows virtual-key codes (CEF reports these on every platform).
constexpr int kVkTab = 0x09;
constexpr int kVkLeft = 0x25;
constexpr int kVkRight = 0x27;
constexpr int kVkF5 = 0x74;
constexpr int kVkF6 = 0x75;
constexpr int kVkF12 = 0x7B;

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

constexpr char kAlloyTabsSwitch[] = "veyra-alloy-tabs";

// Delegate for the sidebar view only: Alloy style (lighter), fixed width.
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
    return CefSize(kSidebarWidth, 600);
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
void VeyraWindow::Create(std::vector<std::string> urls, int active_index) {
  CEF_REQUIRE_UI_THREAD();
  CefWindow::CreateTopLevelWindow(new VeyraWindow(std::move(urls), active_index));
}

// static
void VeyraWindow::CloseAll() {
  CEF_REQUIRE_UI_THREAD();
  // Every window closes now: features keep the whole session, not just the
  // last window to close.
  FeatureRegistry::Get().ForEach([](Feature& f) { f.OnQuitRequested(); });
  const auto windows = OpenWindows();  // Copy: Close() mutates the list.
  for (const auto& window : windows) window->Close();
}

// static
bool VeyraWindow::OpenUrlInActiveWindow(const std::string& url) {
  CEF_REQUIRE_UI_THREAD();
  VeyraWindow* win = g_active_window;
  if (!win || !win->window_ || win->closing_ || url.empty() || IsVeyraUrl(url)) {
    return false;
  }
  win->NewTab(url, /*activate=*/true);
  win->window_->Activate();
  // Extensions open pages like this right after being installed.
  win->ScheduleExtensionRescan();
  return true;
}

void VeyraWindow::OnWindowActivationChanged(CefRefPtr<CefWindow> window,
                                            bool active) {
  if (active) {
    g_active_window = this;
    RefreshExtensions(/*force=*/false);
  }
}

VeyraWindow::VeyraWindow(std::vector<std::string> urls, int active_index)
    : window_id_(g_next_window_id++),
      initial_urls_(std::move(urls)),
      initial_active_index_(active_index) {
  router_ = CefMessageRouterBrowserSide::Create(UiBridgeConfig());
  router_->AddHandler(this, /*first=*/true);
  alloy_tabs_ =
      CefCommandLine::GetGlobalCommandLine()->HasSwitch(kAlloyTabsSwitch);
  FeatureRegistry::Get().ForEach([this](Feature& f) {
    if (!download_handler_) download_handler_ = f.GetDownloadHandler();
  });
}

CefRefPtr<CefDownloadHandler> VeyraWindow::GetDownloadHandler() {
  if (download_handler_) return download_handler_;
  return this;
}

// ---------------------------------------------------------------------------
// Window

void VeyraWindow::OnWindowCreated(CefRefPtr<CefWindow> window) {
  window_ = window;
  g_active_window = this;
  ++g_window_count;
  AllWindows().push_back(this);
  OpenWindows().push_back(window);
  window_->SetTitle("Veyra");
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
  if (CefRefPtr<CefRequestContext> context =
          CefRequestContext::GetGlobalContext()) {
    profile_dir_ = context->GetCachePath().ToString();
  }

  CefBoxLayoutSettings box;
  box.horizontal = true;
  CefRefPtr<CefBoxLayout> layout = window_->SetToBoxLayout(box);
  window_->AddChildView(ui_view_);
  window_->AddChildView(tab_area_);
  layout->SetFlexForView(ui_view_, 0);
  layout->SetFlexForView(tab_area_, 1);

  window_->Show();
  window_->Layout();
  // The native container needs the top-level window handle (valid once shown).
  tab_container_ = platform::TabContainer::Create(window_->GetWindowHandle());
  if (!tab_container_) {
    LOG(ERROR) << "Native tab hosting is not available on this platform yet";
  }
  OnTabAreaLayoutChanged();

  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  if (!initial_urls_.empty()) {
    // Restored or feature-opened window: the URLs come from Veyra itself.
    const int active = std::clamp(initial_active_index_, 0,
                                  static_cast<int>(initial_urls_.size()) - 1);
    for (size_t i = 0; i < initial_urls_.size(); ++i) {
      const std::string& url = initial_urls_[i];
      NewTab(url.empty() || IsUiUrl(url) ? std::string(kNewTabUrl) : url,
             static_cast<int>(i) == active);
    }
    initial_urls_.clear();
  }
  // Tests and scripts can open a page directly (no typing needed).
  std::string start_url = kNewTabUrl;
  if (!tabs_.empty()) {
    // Already populated above.
  } else if (cl->HasSwitch("veyra-start-url")) {
    const std::string resolved =
        ResolveNavigationInput(cl->GetSwitchValue("veyra-start-url").ToString());
    if (!resolved.empty() && !IsUiUrl(resolved)) start_url = resolved;
  }
  if (tabs_.empty()) NewTab(start_url, /*activate=*/true);
  // Extra background tabs for tests: --veyra-start-urls=url1|url2|...
  if (g_window_count == 1 && cl->HasSwitch("veyra-start-urls")) {
    const std::string list = cl->GetSwitchValue("veyra-start-urls").ToString();
    size_t pos = 0;
    while (pos <= list.size()) {
      const size_t end = std::min(list.find('|', pos), list.size());
      const std::string url = ResolveNavigationInput(list.substr(pos, end - pos));
      if (!url.empty() && !IsUiUrl(url)) NewTab(url, /*activate=*/false);
      pos = end + 1;
    }
  }
  FocusAddressField();
  if (cl->HasSwitch("veyra-self-test")) {
    LOG(WARNING) << "SELFTEST start";
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunSelfTestStep,
                                      CefRefPtr<VeyraWindow>(this), 0),
                       4000);
  }
}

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
    case 0:  // One foreground and one background tab.
      NewTab("https://example.com", /*activate=*/true);
      NewTab("data:text/html,<title>Third</title><h1>Third tab</h1>",
             /*activate=*/false);
      next_delay_ms = 4000;
      break;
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
      break;
    }
    case 6:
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

void VeyraWindow::OnWindowDestroyed(CefRefPtr<CefWindow> window) {
  router_->RemoveHandler(this);
  if (g_active_window == this) g_active_window = nullptr;
  auto& open = OpenWindows();
  open.erase(std::remove_if(open.begin(), open.end(),
                            [&](const auto& w) { return w->IsSame(window); }),
             open.end());
  events_callback_ = nullptr;
  tab_container_.reset();
  ui_view_ = nullptr;
  ui_view_delegate_ = nullptr;
  tab_area_ = nullptr;
  window_ = nullptr;
  page_subscriptions_.clear();
  auto& all = AllWindows();
  all.erase(std::remove(all.begin(), all.end(), this), all.end());
  const bool last = --g_window_count == 0;
  NotifyFeatures([&](Feature& f) { f.OnWindowClosed(window_id_, last); });
  if (last) {
    // Features finish their writes before CEF shuts down.
    FeatureRegistry::Get().ShutdownAll();
    prefs::Prefs::Get().Shutdown();
    CefQuitMessageLoop();
  }
}

bool VeyraWindow::CanClose(CefRefPtr<CefWindow> window) {
  // Standard CEF close flow: ask every browser to close (running unload
  // handlers); the window closes once all of them are gone.
  closing_ = true;
  ExtensionPopup::CloseCurrent();
  pending_tab_ids_.clear();
  bool all_closed = creating_tab_id_ == 0;  // Wait for an in-flight creation.
  for (const auto& tab : tabs_) {
    if (tab->browser && !tab->browser->GetHost()->TryCloseBrowser()) {
      all_closed = false;
    }
  }
  if (ui_browser_ && !ui_browser_->GetHost()->TryCloseBrowser()) {
    all_closed = false;
  }
  return all_closed;
}

void VeyraWindow::RetryWindowClose() {
  // Child-window tabs that close asynchronously (e.g. a PDF tab) do not make
  // CEF ask CanClose again, so the window re-requests its own close.
  if (closing_ && window_) window_->Close();
}

CefRect VeyraWindow::GetInitialBounds(CefRefPtr<CefWindow> window) {
  CefRefPtr<CefDisplay> display = CefDisplay::GetPrimaryDisplay();
  const CefRect area = display ? display->GetWorkArea() : CefRect(0, 0, 1366, 768);
  const int width = std::min(1320, area.width - 40);
  const int height = std::min(860, area.height - 40);
  return CefRect(area.x + (area.width - width) / 2,
                 area.y + (area.height - height) / 2, width, height);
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
  tab_container_->SetBounds(tab_area_->GetBoundsInScreen());
  if (Tab* active = ActiveTab(); active && active->browser && !active->closing) {
    platform::SetTabWindowVisible(active->browser->GetHost()->GetWindowHandle(),
                                  true, tab_container_->size());
  }
}

void VeyraWindow::ApplyTabVisibility() {
  if (!tab_container_) return;
  const CefSize size = tab_container_->size();
  for (const auto& tab : tabs_) {
    if (!tab->browser || tab->closing) continue;
    platform::SetTabWindowVisible(tab->browser->GetHost()->GetWindowHandle(),
                                  tab->id == active_tab_id_, size);
  }
}

// ---------------------------------------------------------------------------
// Tabs

void VeyraWindow::NewTab(const std::string& url, bool activate) {
  if (closing_) return;
  auto tab = std::make_unique<Tab>();
  tab->id = g_next_tab_id++;
  tab->url = url;
  tab->title = "New Tab";
  const int id = tab->id;
  tabs_.push_back(std::move(tab));
  pending_tab_ids_.push_back(id);
  if (activate || active_tab_id_ == 0) active_tab_id_ = id;
  if (const Tab* created = FindTabById(id)) {
    const TabInfo info = MakeTabInfo(*created);
    NotifyFeatures([&](Feature& f) { f.OnTabCreated(info); });
  }
  StartNextTabCreation();
  ActivateTab(active_tab_id_);
}

void VeyraWindow::StartNextTabCreation() {
  if (creating_tab_id_ != 0 || !tab_container_) return;
  while (!pending_tab_ids_.empty()) {
    const int id = pending_tab_ids_.front();
    pending_tab_ids_.pop_front();
    Tab* tab = FindTabById(id);
    if (!tab || tab->closing) continue;  // Closed before it was created.

    CefWindowInfo info;
    platform::ConfigureTabWindow(info, *tab_container_, id == active_tab_id_);
    info.runtime_style =
        alloy_tabs_ ? CEF_RUNTIME_STYLE_ALLOY : CEF_RUNTIME_STYLE_CHROME;
    tab->created_url = tab->url;
    creating_tab_id_ = id;
    VLOG(1) << "CreateBrowser tab " << id << " url=" << tab->url;
    if (CefBrowserHost::CreateBrowser(info, this, tab->url, CefBrowserSettings(),
                                      nullptr, nullptr)) {
      return;  // Continues in OnAfterCreated.
    }
    LOG(ERROR) << "CreateBrowser failed for tab " << id;
    creating_tab_id_ = 0;
  }
}

void VeyraWindow::ActivateTab(int id) {
  Tab* target = FindTabById(id);
  if (!target || target->closing) return;
  const bool changed = active_tab_id_ != id || !target->activated_once;
  target->activated_once = true;
  active_tab_id_ = id;
  ApplyTabVisibility();
  FocusActiveTab();
  if (changed) {
    const TabInfo info = MakeTabInfo(*target);
    NotifyFeatures([&](Feature& f) { f.OnTabActivated(info); });
  }
  if (window_) {
    window_->SetTitle(target->title.empty() ? "Veyra"
                                            : target->title + " - Veyra");
  }
  PushState();
}

void VeyraWindow::FocusActiveTab() {
  Tab* tab = ActiveTab();
  if (tab && tab->browser && window_ && window_->IsVisible()) {
    tab->browser->GetHost()->SetFocus(true);
  }
}

void VeyraWindow::CloseTab(int id) {
  Tab* tab = FindTabById(id);
  if (!tab || tab->closing) return;
  int open_tabs = 0;
  for (const auto& t : tabs_) open_tabs += t->closing ? 0 : 1;
  if (open_tabs <= 1) {
    // Closing the last tab closes the window.
    if (window_) window_->Close();
    return;
  }
  if (id == active_tab_id_) {
    // Activate the neighbour (next, else previous) that is not closing.
    auto it = std::find_if(tabs_.begin(), tabs_.end(),
                           [id](const auto& t) { return t->id == id; });
    int next_id = 0;
    for (auto n = it + 1; n != tabs_.end() && !next_id; ++n) {
      if (!(*n)->closing) next_id = (*n)->id;
    }
    for (auto p = it; p != tabs_.begin() && !next_id;) {
      --p;
      if (!(*p)->closing) next_id = (*p)->id;
    }
    if (next_id) ActivateTab(next_id);
  }
  tab->closing = true;
  if (tab->browser) {
    // Runs unload handlers; DoClose/OnBeforeClose finish the job.
    tab->browser->GetHost()->CloseBrowser(/*force_close=*/false);
  } else if (tab->id != creating_tab_id_) {
    EraseTab(id);  // Never created.
  }
  PushState();
}

void VeyraWindow::EraseTab(int id) {
  if (const Tab* tab = FindTabById(id)) {
    const TabInfo info = MakeTabInfo(*tab);
    const bool window_closing = closing_;
    NotifyFeatures([&](Feature& f) { f.OnTabClosed(info, window_closing); });
  }
  page_subscriptions_.erase(id);
  tabs_.erase(std::remove_if(tabs_.begin(), tabs_.end(),
                             [id](const auto& t) { return t->id == id; }),
              tabs_.end());
}

void VeyraWindow::Navigate(const std::string& text) {
  const std::string url = ResolveNavigationInput(text);
  if (url.empty()) return;
  Tab* tab = ActiveTab();
  if (!tab) {
    NewTab(url, true);
    return;
  }
  tab->url = url;
  if (tab->browser) {
    tab->browser->GetMainFrame()->LoadURL(url);
    FocusActiveTab();
  }  // Otherwise OnAfterCreated loads tab->url.
  PushState();
}

void VeyraWindow::FocusAddressField() {
  // Take keyboard focus away from the native tab window first.
  if (Tab* tab = ActiveTab(); tab && tab->browser) {
    tab->browser->GetHost()->SetFocus(false);
  }
  if (ui_view_) ui_view_->RequestFocus();
  if (ui_browser_) ui_browser_->GetHost()->SetFocus(true);
  PushEvent("focusAddress", CefDictionaryValue::Create());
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
  return router_->OnProcessMessageReceived(browser, frame, source_process,
                                           message);
}

void VeyraWindow::OnAddressChange(CefRefPtr<CefBrowser> browser,
                                  CefRefPtr<CefFrame> frame,
                                  const CefString& url) {
  if (!frame->IsMain()) return;
  if (Tab* tab = FindTabByBrowser(browser)) {
    tab->url = url.ToString();
    PushState();
  }
}

void VeyraWindow::OnTitleChange(CefRefPtr<CefBrowser> browser,
                                const CefString& title) {
  if (Tab* tab = FindTabByBrowser(browser)) {
    tab->title = title.ToString();
    if (tab->url == kNewTabUrl || tab->title == kNewTabUrl) tab->title = "New Tab";
    if (tab->id == active_tab_id_ && window_) {
      window_->SetTitle(tab->title + " - Veyra");
    }
    PushState();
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
  // relationship yet — known limitation for OAuth-style popups).
  if (IsUiBrowser(browser)) return true;
  const std::string url = target_url.ToString();
  if (!url.empty() && !IsVeyraUrl(url)) {
    const bool background =
        target_disposition == CEF_WOD_NEW_BACKGROUND_TAB;
    NewTab(url, !background);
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
    if (tab->closing || closing_) {
      browser->GetHost()->CloseBrowser(true);
    } else if (tab->url != tab->created_url) {
      browser->GetMainFrame()->LoadURL(tab->url);  // Navigated while pending.
    }
    ApplyTabVisibility();
    if (tab->id == active_tab_id_) FocusActiveTab();
    // CEF can re-show a just-created hidden child window once; re-assert.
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
  if (closing_) return false;  // Window close in progress: standard flow.
  if (FindTabByBrowser(browser)) {
    // Single-tab close. Returning false would send a close request to the
    // top-level window (closing every tab), so destroy the tab's own native
    // window instead; CEF then calls OnBeforeClose.
    CefPostTask(TID_UI, base::BindOnce(&platform::DestroyTabWindow,
                                       browser->GetHost()->GetWindowHandle()));
    return true;
  }
  return false;
}

void VeyraWindow::OnBeforeClose(CefRefPtr<CefBrowser> browser) {
  router_->OnBeforeClose(browser);
  if (IsUiBrowser(browser)) {
    ui_browser_ = nullptr;
    events_callback_ = nullptr;
  } else if (Tab* tab = FindTabByBrowser(browser)) {
    if (!tab->closing && !closing_) {
      LOG(ERROR) << "Unexpected close of tab " << tab->id << " (" << tab->url
                 << ")";
    }
    EraseTab(tab->id);
    PushState();
  }
  if (closing_) {
    CefPostTask(TID_UI, base::BindOnce(&VeyraWindow::RetryWindowClose,
                                       CefRefPtr<VeyraWindow>(this)));
  }
}

void VeyraWindow::OnLoadStart(CefRefPtr<CefBrowser> browser,
                              CefRefPtr<CefFrame> frame,
                              TransitionType transition_type) {
  if (!frame->IsMain()) return;
  Tab* tab = FindTabByBrowser(browser);
  if (!tab || tab->closing) return;
  tab->url = frame->GetURL().ToString();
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
}

void VeyraWindow::OnLoadingStateChange(CefRefPtr<CefBrowser> browser,
                                       bool is_loading,
                                       bool can_go_back,
                                       bool can_go_forward) {
  if (Tab* tab = FindTabByBrowser(browser)) {
    tab->loading = is_loading;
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
  }
}

bool VeyraWindow::OnPreKeyEvent(CefRefPtr<CefBrowser> browser,
                                const CefKeyEvent& event,
                                CefEventHandle os_event,
                                bool* is_keyboard_shortcut) {
  if (event.type != KEYEVENT_RAWKEYDOWN) return false;
  const bool primary = (event.modifiers & kPrimaryModifier) != 0;
  const bool shift = (event.modifiers & EVENTFLAG_SHIFT_DOWN) != 0;
  const bool alt = (event.modifiers & EVENTFLAG_ALT_DOWN) != 0;
  const int key = event.windows_key_code;

  // KEY-001 subset for the spike.
  if (primary && !alt) {
    switch (key) {
      case 'T':
        if (shift) break;  // Ctrl+Shift+T: reopen closed tab (session feature).
        NewTab(kNewTabUrl, true);
        FocusAddressField();
        return true;
      case 'W': CloseTab(active_tab_id_); return true;
      case 'L': FocusAddressField(); return true;
      case 'R':
        if (Tab* tab = ActiveTab(); tab && tab->browser) {
          shift ? tab->browser->ReloadIgnoreCache() : tab->browser->Reload();
        }
        return true;
      case kVkTab: {
        if (tabs_.size() < 2) return true;
        auto it = std::find_if(tabs_.begin(), tabs_.end(), [&](const auto& t) {
          return t->id == active_tab_id_;
        });
        const long idx = it - tabs_.begin();
        const long n = static_cast<long>(tabs_.size());
        const long next = (idx + (shift ? n - 1 : 1)) % n;
        ActivateTab(tabs_[static_cast<size_t>(next)]->id);
        return true;
      }
      default: break;
    }
    if (shift && key == 'I') { ToggleDevTools(); return true; }
  }
  // Alt+D / F6 also focus the address field (KEY-001, Windows convention).
  if ((alt && !primary && key == 'D') || (!primary && !alt && key == kVkF6)) {
    FocusAddressField();
    return true;
  }
  if (alt && !primary && (key == kVkLeft || key == kVkRight)) {
    if (Tab* tab = ActiveTab(); tab && tab->browser) {
      key == kVkLeft ? tab->browser->GoBack() : tab->browser->GoForward();
    }
    return true;
  }
  if (!primary && !alt && key == kVkF5) {
    if (Tab* tab = ActiveTab(); tab && tab->browser) tab->browser->Reload();
    return true;
  }
  if (key == kVkF12) { ToggleDevTools(); return true; }
  if (primary || alt) {
    TabInfo info;
    info.window_id = window_id_;
    if (const Tab* tab = ActiveTab()) info = MakeTabInfo(*tab);
    bool handled = false;
    NotifyFeatures([&](Feature& f) {
      if (!handled) handled = f.OnShortcut(info, key, primary, shift, alt);
    });
    if (handled) return true;
  }
  return false;
}

bool VeyraWindow::OnBeforeBrowse(CefRefPtr<CefBrowser> browser,
                                 CefRefPtr<CefFrame> frame,
                                 CefRefPtr<CefRequest> request,
                                 bool user_gesture,
                                 bool is_redirect) {
  router_->OnBeforeBrowse(browser, frame);
  const std::string url = request->GetURL().ToString();
  if (IsUiBrowser(browser)) {
    // The sidebar may only ever show the internal UI.
    return !IsUiUrl(url);
  }
  // Web content may never load internal pages (SEC-006): only Veyra-initiated
  // main-frame loads, reloads and back/forward reach veyra://<page>/.
  if (IsVeyraUrl(url)) {
    const unsigned tt = static_cast<unsigned>(request->GetTransitionType());
    if (frame->IsMain() && !is_redirect && !InternalPageHost(url).empty() &&
        IsTrustedInternalNavigation(tt)) {
      return false;
    }
    LOG(WARNING) << "Blocked navigation to " << url << " (transition 0x"
                 << std::hex << tt << ")";
    return true;
  }
  return false;
}

void VeyraWindow::OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser,
                                            TerminationStatus status,
                                            int error_code,
                                            const CefString& error_string) {
  router_->OnRenderProcessTerminated(browser);
  if (IsUiBrowser(browser)) {
    LOG(ERROR) << "UI renderer terminated; reloading sidebar";
    browser->Reload();
    return;
  }
  if (Tab* tab = FindTabByBrowser(browser)) {
    tab->title = "Page crashed - reload to try again";
    tab->loading = false;
    PushState();
  }
}

bool VeyraWindow::OnBeforeDownload(
    CefRefPtr<CefBrowser> browser,
    CefRefPtr<CefDownloadItem> download_item,
    const CefString& suggested_name,
    CefRefPtr<CefBeforeDownloadCallback> callback) {
  std::string path;  // Empty = Chromium's default Downloads folder.
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  if (cl->HasSwitch("veyra-download-dir")) {
    constexpr char kSep = '/';  // Accepted by Chromium on Windows too.
    path = cl->GetSwitchValue("veyra-download-dir").ToString() + kSep +
           suggested_name.ToString();
  }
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
  LOG(WARNING) << "Denied media access for " << requesting_origin.ToString()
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
  if (!alloy_tabs_) return false;  // Chrome-style tabs: Chrome's bubble.
  LOG(WARNING) << "Denied permission request 0x" << std::hex
               << requested_permissions << " for "
               << requesting_origin.ToString() << " (no permission UI yet)";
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
  }
  if (page_host.empty()) {
    callback->Failure(403, "forbidden");
    return true;
  }
  const std::string raw = request.ToString();
  if (raw.size() > kMaxQueryBytes) {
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

  // Feature commands ("history.search", ...).
  Feature* feature = FeatureRegistry::Get().FindForCommand(cmd);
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

  if (cmd == "events.subscribe") {
    if (!persistent) {
      callback->Failure(400, "events.subscribe must be persistent");
      return true;
    }
    if (calling_tab) {
      page_subscriptions_[calling_tab->id] = {callback, query_id};
      return true;  // Kept open; feature events only.
    }
    events_callback_ = callback;
    events_query_id_ = query_id;
    PushState();
    PushExtensions();
    RefreshExtensions(/*force=*/true);
    return true;  // Kept open; Success() is called once per event.
  }

  // Internal pages: only these core commands, acting on their own tab.
  if (calling_tab) {
    if (cmd == "nav.go") {
      // Navigates the calling tab (e.g. the new tab page's search box).
      const std::string text = string_arg("text");
      const std::string url = text.size() <= 8192 ? ResolveNavigationInput(text)
                                                  : std::string();
      if (url.empty() || IsVeyraUrl(url) || !calling_tab->browser) {
        callback->Failure(400, "invalid url");
        return true;
      }
      calling_tab->url = url;
      calling_tab->browser->GetMainFrame()->LoadURL(url);
      PushState();
    } else if (cmd == "tabs.new") {
      const std::string url = ResolveNavigationInput(string_arg("url"));
      if (url.empty() || IsUiUrl(url)) {
        callback->Failure(400, "invalid url");
        return true;
      }
      NewTab(url, /*activate=*/args->GetType("background") != VTYPE_BOOL ||
                      !args->GetBool("background"));
    } else {
      return false;  // Maybe a feature command.
    }
    callback->Success("{\"ok\":true}");
    return true;
  }

  // Sidebar (full access).
  Tab* active = ActiveTab();
  if (cmd == "ui.ready") {
    PushState();
  } else if (cmd == "nav.go") {
    const std::string text = string_arg("text");
    if (text.size() > 8192) {
      callback->Failure(400, "text too long");
      return true;
    }
    Navigate(text);
  } else if (cmd == "nav.back") {
    if (active && active->browser) active->browser->GoBack();
  } else if (cmd == "nav.forward") {
    if (active && active->browser) active->browser->GoForward();
  } else if (cmd == "nav.reload") {
    if (active && active->browser) active->browser->Reload();
  } else if (cmd == "nav.stop") {
    if (active && active->browser) active->browser->StopLoad();
  } else if (cmd == "tabs.new") {
    const std::string url = string_arg("url");
    const std::string resolved = url.empty() ? kNewTabUrl : ResolveNavigationInput(url);
    NewTab(resolved.empty() || IsUiUrl(resolved) ? kNewTabUrl : resolved, true);
    if (url.empty()) FocusAddressField();
  } else if (cmd == "tabs.activate") {
    ActivateTab(int_arg("id", 0));
  } else if (cmd == "tabs.close") {
    CloseTab(int_arg("id", 0));
  } else if (cmd == "extensions.open") {
    const std::string id = string_arg("id");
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
    OpenExtensionPopup(id);
  } else if (cmd == "extensions.manage") {
    NewTab("chrome://extensions/", /*activate=*/true);
  } else if (cmd == "extensions.refresh") {
    RefreshExtensions(/*force=*/true);
  } else {
    return false;  // Maybe a feature command.
  }
  callback->Success("{\"ok\":true}");
  return true;
}

void VeyraWindow::OnQueryCanceled(CefRefPtr<CefBrowser> browser,
                                  CefRefPtr<CefFrame> frame,
                                  int64_t query_id) {
  if (query_id == events_query_id_) {
    events_callback_ = nullptr;
    events_query_id_ = 0;
  }
  for (auto it = page_subscriptions_.begin(); it != page_subscriptions_.end();) {
    it = it->second.query_id == query_id ? page_subscriptions_.erase(it)
                                         : std::next(it);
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
  for (const auto& [tab_id, sub] : page_subscriptions_) {
    if (sub.callback) sub.callback->Success(json);
  }
}

TabInfo VeyraWindow::MakeTabInfo(const Tab& tab) const {
  TabInfo info;
  info.window_id = window_id_;
  info.tab_id = tab.id;
  info.url = tab.url;
  info.title = tab.title;
  info.active = tab.id == active_tab_id_;
  info.is_private = is_private_;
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

class WindowFeatureHost : public FeatureHost {
 public:
  std::string DataDir() const override {
    std::string dir;
    if (CefRefPtr<CefRequestContext> context =
            CefRequestContext::GetGlobalContext()) {
      dir = context->GetCachePath().ToString();
    }
    if (dir.empty()) return {};
    dir += "/Veyra";
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::u8path(dir), ec);
    if (ec) LOG(ERROR) << "Cannot create " << dir << ": " << ec.message();
    return dir;
  }

  void Broadcast(const std::string& event,
                 CefRefPtr<CefDictionaryValue> data) override {
    CEF_REQUIRE_UI_THREAD();
    for (VeyraWindow* win : AllWindows()) win->BroadcastEvent(event, data);
  }

  void OpenUrl(const std::string& url, OpenDisposition disposition,
               int tab_id) override {
    CEF_REQUIRE_UI_THREAD();
    if (url.empty() || IsUiUrl(url)) return;
    if (disposition == OpenDisposition::kNewWindow || !g_active_window ||
        !g_active_window->window_) {
      VeyraWindow::Create({url}, 0);
      return;
    }
    VeyraWindow* win = g_active_window;
    if (disposition == OpenDisposition::kCurrentTab) {
      for (VeyraWindow* w : AllWindows()) {
        if (VeyraWindow::Tab* tab = tab_id ? w->FindTabById(tab_id) : nullptr) {
          win = w;
          if (tab->browser && !tab->closing) {
            tab->url = url;
            tab->browser->GetMainFrame()->LoadURL(url);
            win->PushState();
            return;
          }
        }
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

  void OpenWindow(const std::vector<std::string>& urls,
                  int active_index) override {
    CEF_REQUIRE_UI_THREAD();
    VeyraWindow::Create(urls, active_index);
  }

  void CloseTab(int tab_id) override {
    CEF_REQUIRE_UI_THREAD();
    for (VeyraWindow* win : AllWindows()) {
      if (win->FindTabById(tab_id)) {
        win->CloseTab(tab_id);
        return;
      }
    }
  }

  void ActivateTab(int tab_id) override {
    CEF_REQUIRE_UI_THREAD();
    for (VeyraWindow* win : AllWindows()) {
      if (win->FindTabById(tab_id)) {
        win->ActivateTab(tab_id);
        if (win->window_) win->window_->Activate();
        return;
      }
    }
  }

  bool FindTabByBrowserId(int browser_id, TabInfo* out) const override {
    CEF_REQUIRE_UI_THREAD();
    for (VeyraWindow* win : AllWindows()) {
      for (const auto& tab : win->tabs_) {
        if (tab->browser && tab->browser->GetIdentifier() == browser_id) {
          if (out) *out = win->MakeTabInfo(*tab);
          return true;
        }
      }
    }
    return false;
  }

  std::vector<TabInfo> AllTabs() const override {
    std::vector<TabInfo> out;
    for (VeyraWindow* win : AllWindows()) {
      for (const auto& tab : win->tabs_) {
        if (!tab->closing) out.push_back(win->MakeTabInfo(*tab));
      }
    }
    return out;
  }
};

// static
FeatureHost& VeyraWindow::GetFeatureHost() {
  static WindowFeatureHost host;
  return host;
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
  CefRefPtr<CefListValue> list = CefListValue::Create();
  size_t i = 0;
  for (const auto& tab : tabs_) {
    if (tab->closing) continue;
    CefRefPtr<CefDictionaryValue> t = CefDictionaryValue::Create();
    t->SetInt("id", tab->id);
    t->SetString("title", tab->title);
    t->SetString("url", tab->url);
    t->SetBool("loading", tab->loading);
    t->SetNull("favicon");
    list->SetDictionary(i++, t);
  }
  CefRefPtr<CefDictionaryValue> nav = CefDictionaryValue::Create();
  const Tab* active = ActiveTab();
  nav->SetBool("canGoBack", active && active->can_go_back);
  nav->SetBool("canGoForward", active && active->can_go_forward);
  nav->SetBool("loading", active && active->loading);
  const std::string url = active ? active->url : std::string();
  nav->SetString("url", url == kNewTabUrl ? std::string() : url);
  nav->SetBool("secure", IsSecureUrl(url));

  CefRefPtr<CefDictionaryValue> data = CefDictionaryValue::Create();
  data->SetList("tabs", list);
  if (active) {
    data->SetInt("activeId", active->id);
  } else {
    data->SetNull("activeId");
  }
  data->SetDictionary("nav", nav);
  PushEvent("state", data);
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
  if (extensions == extensions_) return;
  extensions_ = std::move(extensions);
  PushExtensions();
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
                       cl->GetSwitchValue("veyra-open-extension").ToString()),
        4000);
  }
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
    item->SetBool("enabled", ext.enabled);
    items->SetDictionary(i++, item);
  }
  CefRefPtr<CefDictionaryValue> data = CefDictionaryValue::Create();
  data->SetList("items", items);
  PushEvent("extensions", data);
}

void VeyraWindow::OpenExtensionPopup(const std::string& id) {
  auto it = std::find_if(extensions_.begin(), extensions_.end(),
                         [&](const ExtensionInfo& e) { return e.id == id; });
  if (it == extensions_.end() || it->popup_url.empty() || !ui_view_) return;
  // Anchor: the extension row under the address field (top of the sidebar).
  const CefRect sidebar = ui_view_->GetBoundsInScreen();
  const CefRect anchor(sidebar.x, sidebar.y + 84, sidebar.width, 36);
  Tab* active = ActiveTab();
  std::string owner_url;
  if (active && active->browser) {
    owner_url = active->browser->GetMainFrame()->GetURL().ToString();
  }
  ExtensionPopup::Show(it->popup_url, anchor, owner_url);
}

}  // namespace veyra
