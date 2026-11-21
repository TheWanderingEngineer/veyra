#include "app/core/veyra_window.h"

#include <algorithm>

#include "app/core/ui_scheme.h"
#include "app/core/url_input.h"
#include "include/base/cef_logging.h"
#include "include/cef_app.h"
#include "include/cef_parser.h"
#include "include/views/cef_box_layout.h"
#include "include/views/cef_display.h"
#include "include/views/cef_fill_layout.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

constexpr int kSidebarWidth = 264;
constexpr size_t kMaxQueryBytes = 64 * 1024;
constexpr char kNewTabUrl[] = "about:blank";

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
std::vector<CefRefPtr<CefWindow>>& OpenWindows() {
  static std::vector<CefRefPtr<CefWindow>> windows;
  return windows;
}

bool IsSecureUrl(const std::string& url) {
  return url.rfind("https://", 0) == 0 || url.rfind("veyra://", 0) == 0;
}

}  // namespace

// static
void VeyraWindow::Create() {
  CEF_REQUIRE_UI_THREAD();
  CefWindow::CreateTopLevelWindow(new VeyraWindow());
}

// static
void VeyraWindow::CloseAll() {
  CEF_REQUIRE_UI_THREAD();
  const auto windows = OpenWindows();  // Copy: Close() mutates the list.
  for (const auto& window : windows) window->Close();
}

VeyraWindow::VeyraWindow() {
  router_ = CefMessageRouterBrowserSide::Create(UiBridgeConfig());
  router_->AddHandler(this, /*first=*/true);
}

// ---------------------------------------------------------------------------
// Window

void VeyraWindow::OnWindowCreated(CefRefPtr<CefWindow> window) {
  window_ = window;
  ++g_window_count;
  OpenWindows().push_back(window);
  window_->SetTitle("Veyra");

  CefBrowserSettings settings;
  ui_view_ = CefBrowserView::CreateBrowserView(this, kUiStartUrl, settings,
                                               nullptr, nullptr, this);
  content_panel_ = CefPanel::CreatePanel(nullptr);
  content_panel_->SetToFillLayout();

  CefBoxLayoutSettings box;
  box.horizontal = true;
  CefRefPtr<CefBoxLayout> layout = window_->SetToBoxLayout(box);
  window_->AddChildView(ui_view_);
  window_->AddChildView(content_panel_);
  layout->SetFlexForView(ui_view_, 0);
  layout->SetFlexForView(content_panel_, 1);

  NewTab(kNewTabUrl, /*activate=*/true);
  window_->Show();
  FocusAddressField();
}

void VeyraWindow::OnWindowDestroyed(CefRefPtr<CefWindow> window) {
  router_->RemoveHandler(this);
  auto& open = OpenWindows();
  open.erase(std::remove_if(open.begin(), open.end(),
                            [&](const auto& w) { return w->IsSame(window); }),
             open.end());
  events_callback_ = nullptr;
  ui_view_ = nullptr;
  content_panel_ = nullptr;
  window_ = nullptr;
  if (--g_window_count == 0) CefQuitMessageLoop();
}

bool VeyraWindow::CanClose(CefRefPtr<CefWindow> window) {
  // Standard CEF close flow: ask every browser to close (running unload
  // handlers); the window closes once all of them are gone.
  closing_ = true;
  bool all_closed = true;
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

CefRect VeyraWindow::GetInitialBounds(CefRefPtr<CefWindow> window) {
  CefRefPtr<CefDisplay> display = CefDisplay::GetPrimaryDisplay();
  const CefRect area = display ? display->GetWorkArea() : CefRect(0, 0, 1366, 768);
  const int width = std::min(1320, area.width - 40);
  const int height = std::min(860, area.height - 40);
  return CefRect(area.x + (area.width - width) / 2,
                 area.y + (area.height - height) / 2, width, height);
}

cef_runtime_style_t VeyraWindow::GetWindowRuntimeStyle() {
  // Phase 1 spike: a Chrome-style window may host only ONE Chrome-style
  // BrowserView, so multi-tab windows start with Alloy style (ADR-002).
  return CEF_RUNTIME_STYLE_ALLOY;
}

// ---------------------------------------------------------------------------
// Browser views

void VeyraWindow::OnBrowserCreated(CefRefPtr<CefBrowserView> browser_view,
                                   CefRefPtr<CefBrowser> browser) {
  if (ui_view_ && browser_view->IsSame(ui_view_)) {
    ui_browser_ = browser;
    return;
  }
  for (auto& tab : tabs_) {
    if (tab->view && tab->view->IsSame(browser_view)) {
      tab->browser = browser;
      break;
    }
  }
}

cef_runtime_style_t VeyraWindow::GetBrowserRuntimeStyle() {
  return CEF_RUNTIME_STYLE_ALLOY;
}

CefSize VeyraWindow::GetPreferredSize(CefRefPtr<CefView> view) {
  // Height must be non-zero: CEF ignores "empty" sizes. The box layout
  // stretches the sidebar to the window height anyway.
  if (ui_view_ && view->IsSame(ui_view_)) return CefSize(kSidebarWidth, 600);
  return CefSize();
}

// ---------------------------------------------------------------------------
// Tabs

void VeyraWindow::NewTab(const std::string& url, bool activate) {
  if (!content_panel_) return;
  auto tab = std::make_unique<Tab>();
  tab->id = next_tab_id_++;
  tab->url = url;
  tab->title = "New Tab";
  CefBrowserSettings settings;
  tab->view = CefBrowserView::CreateBrowserView(this, url, settings, nullptr,
                                                nullptr, this);
  tab->view->SetVisible(false);
  CefRefPtr<CefBrowserView> view = tab->view;
  const int id = tab->id;
  // Register the tab first: OnBrowserCreated can fire synchronously while the
  // view is being added to the window.
  tabs_.push_back(std::move(tab));
  content_panel_->AddChildView(view);
  if (activate || active_tab_id_ == 0) {
    ActivateTab(id);
  } else {
    PushState();
  }
}

void VeyraWindow::ActivateTab(int id) {
  Tab* target = FindTabById(id);
  if (!target) return;
  for (auto& tab : tabs_) {
    if (tab->view) tab->view->SetVisible(tab->id == id);
  }
  active_tab_id_ = id;
  content_panel_->Layout();
  target->view->RequestFocus();
  window_->SetTitle(target->title.empty() ? "Veyra" : target->title + " - Veyra");
  PushState();
}

void VeyraWindow::CloseTab(int id) {
  Tab* tab = FindTabById(id);
  if (!tab) return;
  if (tabs_.size() == 1) {
    // Closing the last tab closes the window.
    window_->Close();
    return;
  }
  if (id == active_tab_id_) {
    // Activate the neighbour (next, else previous).
    auto it = std::find_if(tabs_.begin(), tabs_.end(),
                           [id](const auto& t) { return t->id == id; });
    const auto next = (it + 1 != tabs_.end()) ? it + 1 : it - 1;
    ActivateTab((*next)->id);
  }
  if (tab->browser) {
    tab->browser->GetHost()->CloseBrowser(/*force_close=*/false);
  } else {
    // Not created yet: just drop the view.
    content_panel_->RemoveChildView(tab->view);
    tabs_.erase(std::remove_if(tabs_.begin(), tabs_.end(),
                               [id](const auto& t) { return t->id == id; }),
                tabs_.end());
    PushState();
  }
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
    tab->view->RequestFocus();
  }
  PushState();
}

void VeyraWindow::FocusAddressField() {
  if (ui_view_) ui_view_->RequestFocus();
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
    if (tab->id == active_tab_id_ && window_) {
      window_->SetTitle(tab->title + " - Veyra");
    }
    PushState();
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
  if (!url.empty() && !IsUiUrl(url)) {
    const bool background =
        target_disposition == CEF_WOD_NEW_BACKGROUND_TAB;
    NewTab(url, !background);
  }
  return true;  // Cancel the native popup.
}

bool VeyraWindow::DoClose(CefRefPtr<CefBrowser> browser) {
  if (closing_) return false;  // Window close in progress: standard flow.
  // Single-tab close: detach its view; the browser is destroyed with it.
  if (Tab* tab = FindTabByBrowser(browser)) {
    if (tab->view && content_panel_) {
      content_panel_->RemoveChildView(tab->view);
      tab->view = nullptr;
    }
    return true;
  }
  return false;
}

void VeyraWindow::OnBeforeClose(CefRefPtr<CefBrowser> browser) {
  router_->OnBeforeClose(browser);
  if (IsUiBrowser(browser)) {
    ui_browser_ = nullptr;
    events_callback_ = nullptr;
    return;
  }
  const int before = static_cast<int>(tabs_.size());
  tabs_.erase(std::remove_if(tabs_.begin(), tabs_.end(),
                             [&](const auto& t) {
                               return t->browser && t->browser->IsSame(browser);
                             }),
              tabs_.end());
  if (static_cast<int>(tabs_.size()) != before) PushState();
}

void VeyraWindow::OnLoadingStateChange(CefRefPtr<CefBrowser> browser,
                                       bool is_loading,
                                       bool can_go_back,
                                       bool can_go_forward) {
  if (Tab* tab = FindTabByBrowser(browser)) {
    tab->loading = is_loading;
    tab->can_go_back = can_go_back;
    tab->can_go_forward = can_go_forward;
    PushState();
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
      case 'T': NewTab(kNewTabUrl, true); FocusAddressField(); return true;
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
  // Web content may never load internal UI pages (SEC-006).
  if (url.rfind("veyra:", 0) == 0) {
    LOG(WARNING) << "Blocked navigation to internal page from web content";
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

// ---------------------------------------------------------------------------
// UI bridge (see ui/BRIDGE.md)

bool VeyraWindow::OnQuery(CefRefPtr<CefBrowser> browser,
                          CefRefPtr<CefFrame> frame,
                          int64_t query_id,
                          const CefString& request,
                          bool persistent,
                          CefRefPtr<Callback> callback) {
  // Only the sidebar's own main frame on the UI origin may use the bridge.
  if (!IsUiBrowser(browser) || !frame->IsMain() ||
      !IsUiUrl(frame->GetURL().ToString())) {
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
    events_callback_ = callback;
    events_query_id_ = query_id;
    PushState();
    return true;  // Kept open; Success() is called once per event.
  }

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
    NewTab(resolved.empty() ? kNewTabUrl : resolved, true);
    if (url.empty()) FocusAddressField();
  } else if (cmd == "tabs.activate") {
    ActivateTab(int_arg("id", 0));
  } else if (cmd == "tabs.close") {
    CloseTab(int_arg("id", 0));
  } else {
    callback->Failure(404, "unknown command");
    return true;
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
    if (!tab->view && tab->browser) continue;  // Closing.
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

}  // namespace veyra
