// Spike (ADR-0002, macOS): can a tab be a Chrome-style CEF browser on macOS?
//
// CEF 158 forces Alloy style whenever CefWindowInfo::parent_view is set
// (cef_types_mac.h; libcef/browser/browser_host_create.cc, issue #3294), so
// Veyra's Mac tabs (SetAsChild into an NSView) are Alloy. This standalone app
// (built against the CEF binary distribution like cefsimple, see setup.sh)
// hosts tabs three ways next to an Alloy "sidebar" BrowserView in a
// Chrome-style Views window, like Veyra:
//
//   --mode=native    today's Veyra: CreateBrowser + SetAsChild(container
//                    NSView over the tab area). Alloy (reference).
//   --mode=childwin  candidate (a): every tab is its own frameless Chrome-style
//                    CefWindow holding one Chrome-style BrowserView, a Views
//                    child widget of the main window (CefWindowDelegate::
//                    GetParentWindow), i.e. an NSWindow child window kept over
//                    the tab area; only the active tab's window is shown. This
//                    is what CEF itself does on Windows for SetAsChild
//                    (libcef/browser/chrome/views/chrome_child_window.cc).
//   --mode=reparent  candidate (b): a Chrome-style top-level CefWindow per tab
//                    (no parent); its page view (WebContentsViewCocoa) is then
//                    moved into the container NSView of the main window.
//
// Driven over CDP by driver.mjs: the sidebar page's console carries commands
// ("CMD:<json>"), answers go back into the sidebar page (window.__r). Events
// are posted to this app's own queue only (never global input).

#import <Cocoa/Cocoa.h>
#import <objc/runtime.h>

@interface NSWindow (SpikePrivate)
- (BOOL)hasKeyAppearance;  // AppKit private; Views overrides it
@end

#include <cmath>
#include <cstdio>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "include/cef_app.h"
#include "include/cef_application_mac.h"
#include "include/cef_browser.h"
#include "include/cef_command_line.h"
#include "include/cef_parser.h"
#include "include/views/cef_box_layout.h"
#include "include/views/cef_browser_view.h"
#include "include/views/cef_panel.h"
#include "include/views/cef_window.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "include/wrapper/cef_library_loader.h"
#include "include/base/cef_callback.h"

@interface SpikeApplication : NSApplication <CefAppProtocol> {
 @private
  BOOL handlingSendEvent_;
}
@end

@implementation SpikeApplication
- (BOOL)isHandlingSendEvent {
  return handlingSendEvent_;
}
- (void)setHandlingSendEvent:(BOOL)handlingSendEvent {
  handlingSendEvent_ = handlingSendEvent;
}
- (void)sendEvent:(NSEvent*)event {
  CefScopedSendingEvent sendingEventScoper;
  [super sendEvent:event];
}
- (void)terminate:(id)sender {
  CefQuitMessageLoop();
}
@end

namespace {

std::string g_mode = "childwin";
std::string g_perm = "default";  // default (Chrome UI) | deny | accept

void Log(const std::string& s) {
  fprintf(stderr, "SPIKE %s\n", s.c_str());
  fflush(stderr);
}

std::string Esc(const std::string& s) {
  std::string o;
  for (char c : s) {
    if (c == '"' || c == '\\') o += '\\';
    if (c == '\n') {
      o += "\\n";
      continue;
    }
    o += c;
  }
  return o;
}

struct Tab {
  int id = 0;
  CefRefPtr<CefWindow> window;          // childwin / reparent
  CefRefPtr<CefBrowserView> view;       // childwin / reparent
  CefRefPtr<CefBrowser> browser;
  NSView* __strong moved_view = nil;    // reparent: the page view we moved
};

std::vector<std::unique_ptr<Tab>> g_tabs;
int g_active = 0;
int g_next_id = 1;
int g_pending_native = 0;  // native mode: tab id waiting for OnAfterCreated
CefRefPtr<CefWindow> g_main;
CefRefPtr<CefPanel> g_area;
CefRefPtr<CefBrowserView> g_sidebar;
NSView* __strong g_container = nil;
bool g_quitting = false;
std::string g_spike_dir;

Tab* FindTab(int id) {
  for (auto& t : g_tabs)
    if (t->id == id) return t.get();
  return nullptr;
}
Tab* FindTabByBrowser(CefRefPtr<CefBrowser> b) {
  for (auto& t : g_tabs)
    if (t->browser && t->browser->IsSame(b)) return t.get();
  return nullptr;
}

NSWindow* MainNSWindow() {
  if (!g_main) return nil;
  NSView* v = (__bridge NSView*)g_main->GetWindowHandle();
  return v.window;
}
NSWindow* TabNSWindow(Tab* t) {
  if (!t || !t->window) return nil;
  NSView* v = (__bridge NSView*)t->window->GetWindowHandle();
  return v.window;
}

// CEF screen DIP (top-left origin) -> Cocoa screen points (bottom-left).
NSPoint CocoaScreenPoint(int x, int y) {
  const CGFloat h = NSMaxY(NSScreen.screens.firstObject.frame);
  return NSMakePoint(x, h - y);
}

std::string RectJson(NSRect r) {
  std::ostringstream o;
  o << "[" << (int)NSMinX(r) << "," << (int)NSMinY(r) << "," << (int)NSWidth(r) << ","
    << (int)NSHeight(r) << "]";
  return o.str();
}

std::string WindowJson(NSWindow* w) {
  if (!w) return "null";
  std::ostringstream o;
  o << "{\"num\":" << w.windowNumber << ",\"cls\":\"" << class_getName([w class]) << "\""
    << ",\"frame\":" << RectJson(w.frame) << ",\"visible\":" << (w.visible ? "true" : "false")
    << ",\"key\":" << (w.keyWindow ? "true" : "false")
    << ",\"main\":" << (w.mainWindow ? "true" : "false")
    << ",\"keyAppearance\":"
    << ([w respondsToSelector:@selector(hasKeyAppearance)] && [w hasKeyAppearance]
            ? "true"
            : "false")
    << ",\"parent\":" << (w.parentWindow ? w.parentWindow.windowNumber : 0)
    << ",\"level\":" << w.level << ",\"onActiveSpace\":" << (w.onActiveSpace ? "true" : "false")
    << ",\"shadow\":" << (w.hasShadow ? "true" : "false")
    << ",\"miniaturized\":" << (w.miniaturized ? "true" : "false")
    << ",\"fullscreen\":" << ((w.styleMask & NSWindowStyleMaskFullScreen) ? "true" : "false")
    << ",\"collection\":" << (unsigned long)w.collectionBehavior
    << ",\"excludedFromMenu\":" << (w.excludedFromWindowsMenu ? "true" : "false")
    << ",\"title\":\"" << Esc(w.title.UTF8String ?: "") << "\"}";
  return o.str();
}

void Reply(int id, const std::string& json) {
  if (!g_sidebar || !g_sidebar->GetBrowser()) return;
  std::ostringstream js;
  js << "window.__r[" << id << "]=" << json << ";";
  g_sidebar->GetBrowser()->GetMainFrame()->ExecuteJavaScript(js.str(), "", 0);
}

CefRect AreaScreenRect() {
  if (!g_area) return CefRect();
  return g_area->GetBoundsInScreen();
}

void PositionTabs() {
  if (!g_main || !g_area) return;
  const CefRect r = AreaScreenRect();
  if (g_mode == "childwin") {
    for (auto& t : g_tabs)
      if (t->window) t->window->SetBounds(r);
    return;
  }
  // native / reparent: the container over the tab area (window coordinates).
  if (!g_container) return;
  NSWindow* w = MainNSWindow();
  NSView* parent = g_container.superview;
  if (!w || !parent) return;
  CefPoint p(0, 0);
  g_area->ConvertPointToWindow(p);
  const CefSize s = g_area->GetSize();
  [g_container setFrame:NSMakeRect(p.x, NSHeight(parent.bounds) - p.y - s.height, s.width, s.height)];
  for (NSView* child in g_container.subviews) [child setFrame:g_container.bounds];
}

void ShowActive() {
  for (auto& t : g_tabs) {
    const bool active = t->id == g_active;
    if (g_mode == "childwin") {
      if (!t->window) continue;
      if (active) {
        t->window->Show();
        if (t->view) t->view->RequestFocus();
      } else {
        t->window->Hide();
      }
    } else if (g_mode == "native") {
      if (!t->browser) continue;
      NSView* v = (__bridge NSView*)t->browser->GetHost()->GetWindowHandle();
      [v setHidden:!active];
    } else if (t->moved_view) {
      [t->moved_view setHidden:!active];
    }
  }
}

class Client;
CefRefPtr<Client> g_client;

// ---- Tab windows (childwin / reparent)

class TabWindowDelegate : public CefWindowDelegate {
 public:
  TabWindowDelegate(int id, CefRefPtr<CefBrowserView> view) : id_(id), view_(view) {}
  void OnWindowCreated(CefRefPtr<CefWindow> window) override {
    window->AddChildView(view_);
    if (Tab* t = FindTab(id_)) t->window = window;
    if (g_mode == "childwin") {
      if (id_ == g_active) {
        window->Show();
        view_->RequestFocus();
      }
    } else {
      window->Show();  // reparent: shown, its page view moves later
    }
    Log("tab-window-created " + std::to_string(id_));
  }
  void OnWindowDestroyed(CefRefPtr<CefWindow> window) override {
    view_ = nullptr;
    Log("tab-window-destroyed " + std::to_string(id_));
  }
  CefRefPtr<CefWindow> GetParentWindow(CefRefPtr<CefWindow> window,
                                       bool* is_menu,
                                       bool* can_activate_menu) override {
    if (g_mode != "childwin") return nullptr;
    *is_menu = false;
    *can_activate_menu = true;
    return g_main;
  }
  bool IsFrameless(CefRefPtr<CefWindow> window) override { return true; }
  // The click that moves the keys from the sidebar into the page must reach
  // the page (the window looks active already); Chromium drops activation
  // clicks otherwise (RenderWidgetHostViewCocoa -acceptsFirstMouse:).
  cef_state_t AcceptsFirstMouse(CefRefPtr<CefWindow> window) override {
    return getenv("SPIKE_NO_FIRST_MOUSE") ? STATE_DEFAULT : STATE_ENABLED;
  }
  bool CanResize(CefRefPtr<CefWindow> window) override { return false; }
  bool CanMaximize(CefRefPtr<CefWindow> window) override { return false; }
  bool CanMinimize(CefRefPtr<CefWindow> window) override { return false; }
  CefRect GetInitialBounds(CefRefPtr<CefWindow> window) override {
    CefRect r = AreaScreenRect();
    if (r.IsEmpty()) r = CefRect(400, 200, 800, 600);
    return r;
  }
  cef_show_state_t GetInitialShowState(CefRefPtr<CefWindow> window) override {
    return CEF_SHOW_STATE_HIDDEN;
  }
  bool CanClose(CefRefPtr<CefWindow> window) override {
    auto b = view_ ? view_->GetBrowser() : nullptr;
    return b ? b->GetHost()->TryCloseBrowser() : true;
  }
  cef_runtime_style_t GetWindowRuntimeStyle() override { return CEF_RUNTIME_STYLE_CHROME; }
  void OnWindowActivationChanged(CefRefPtr<CefWindow> window, bool active) override {
    Log("tab-window-activation " + std::to_string(id_) + " " + (active ? "1" : "0"));
  }

 private:
  int id_;
  CefRefPtr<CefBrowserView> view_;
  IMPLEMENT_REFCOUNTING(TabWindowDelegate);
};

class PlainWindowDelegate : public CefWindowDelegate {
 public:
  explicit PlainWindowDelegate(CefRefPtr<CefBrowserView> view) : view_(view) {}
  void OnWindowCreated(CefRefPtr<CefWindow> window) override {
    window->AddChildView(view_);
    window->Show();
  }
  void OnWindowDestroyed(CefRefPtr<CefWindow> window) override { view_ = nullptr; }
  CefRect GetInitialBounds(CefRefPtr<CefWindow> window) override {
    return CefRect(200, 200, 700, 500);
  }
  cef_runtime_style_t GetWindowRuntimeStyle() override { return CEF_RUNTIME_STYLE_CHROME; }

 private:
  CefRefPtr<CefBrowserView> view_;
  IMPLEMENT_REFCOUNTING(PlainWindowDelegate);
};

void AddViewTab(CefRefPtr<CefBrowserView> view, bool activate);

class TabViewDelegate : public CefBrowserViewDelegate {
 public:
  cef_runtime_style_t GetBrowserRuntimeStyle() override { return CEF_RUNTIME_STYLE_CHROME; }
  CefRefPtr<CefBrowserViewDelegate> GetDelegateForPopupBrowserView(
      CefRefPtr<CefBrowserView> browser_view,
      const CefBrowserSettings& settings,
      CefRefPtr<CefClient> client,
      bool is_devtools) override {
    return this;
  }
  bool OnPopupBrowserViewCreated(CefRefPtr<CefBrowserView> browser_view,
                                 CefRefPtr<CefBrowserView> popup_browser_view,
                                 bool is_devtools) override {
    Log(std::string("popup-browser-view devtools=") + (is_devtools ? "1" : "0"));
    if (is_devtools) {
      CefWindow::CreateTopLevelWindow(new PlainWindowDelegate(popup_browser_view));
    } else {
      AddViewTab(popup_browser_view, true);
    }
    return true;
  }

 private:
  IMPLEMENT_REFCOUNTING(TabViewDelegate);
};

class SidebarDelegate : public CefBrowserViewDelegate {
 public:
  cef_runtime_style_t GetBrowserRuntimeStyle() override { return CEF_RUNTIME_STYLE_ALLOY; }

 private:
  IMPLEMENT_REFCOUNTING(SidebarDelegate);
};

void AddViewTab(CefRefPtr<CefBrowserView> view, bool activate) {
  auto t = std::make_unique<Tab>();
  t->id = g_next_id++;
  t->view = view;
  const int id = t->id;
  g_tabs.push_back(std::move(t));
  if (activate) g_active = id;
  CefWindow::CreateTopLevelWindow(new TabWindowDelegate(id, view));
  if (activate) ShowActive();
}

void NewTab(const std::string& url, bool activate);

// ---- Client (tabs and sidebar)

class Client : public CefClient,
               public CefLifeSpanHandler,
               public CefLoadHandler,
               public CefDisplayHandler,
               public CefPermissionHandler {
 public:
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
  CefRefPtr<CefPermissionHandler> GetPermissionHandler() override { return this; }

  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override {
    const bool sidebar = g_sidebar && g_sidebar->GetBrowser() &&
                         g_sidebar->GetBrowser()->IsSame(browser);
    const auto style = browser->GetHost()->GetRuntimeStyle();
    Tab* tab = nullptr;
    if (!sidebar) {
      for (auto& t : g_tabs) {
        if (t->view && t->view->GetBrowser() && t->view->GetBrowser()->IsSame(browser)) tab = t.get();
      }
      if (!tab && g_pending_native) tab = FindTab(g_pending_native);
      if (tab) tab->browser = browser;
      g_pending_native = 0;
    }
    Log(std::string("after-created ") + (sidebar ? "sidebar" : "tab ") +
        (tab ? std::to_string(tab->id) : std::string("?")) +
        " style=" + (style == CEF_RUNTIME_STYLE_CHROME ? "chrome" : "alloy"));
    if (g_mode == "native" && tab) ShowActive();
  }

  bool OnBeforePopup(CefRefPtr<CefBrowser> browser,
                     CefRefPtr<CefFrame> frame,
                     int popup_id,
                     const CefString& target_url,
                     const CefString& target_frame_name,
                     WindowOpenDisposition target_disposition,
                     bool user_gesture,
                     const CefPopupFeatures& popupFeatures,
                     CefWindowInfo& windowInfo,
                     CefRefPtr<CefClient>& client,
                     CefBrowserSettings& settings,
                     CefRefPtr<CefDictionaryValue>& extra_info,
                     bool* no_javascript_access) override {
    Log("before-popup " + target_url.ToString());
    if (g_mode == "native") {
      CefPostTask(TID_UI, base::BindOnce(&NewTab, target_url.ToString(), true));
      return true;
    }
    return false;
  }

  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override {
    for (auto it = g_tabs.begin(); it != g_tabs.end(); ++it) {
      if ((*it)->browser && (*it)->browser->IsSame(browser)) {
        Log("before-close tab " + std::to_string((*it)->id));
        g_tabs.erase(it);
        break;
      }
    }
    if (g_quitting && g_tabs.empty()) {
      if (g_main) g_main->Close();
    }
  }

  void OnLoadEnd(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int code) override {
    if (!frame->IsMain()) return;
    Tab* t = FindTabByBrowser(browser);
    Log("load-end " + (t ? std::to_string(t->id) : std::string("sidebar")) + " " +
        std::to_string(code) + " " + frame->GetURL().ToString());
  }

  void OnLoadError(CefRefPtr<CefBrowser> browser,
                   CefRefPtr<CefFrame> frame,
                   ErrorCode code,
                   const CefString& text,
                   const CefString& url) override {
    Log("load-error " + std::to_string(code) + " " + url.ToString());
  }

  bool OnConsoleMessage(CefRefPtr<CefBrowser> browser,
                        cef_log_severity_t level,
                        const CefString& message,
                        const CefString& source,
                        int line) override;

  bool OnShowPermissionPrompt(CefRefPtr<CefBrowser> browser,
                              uint64_t prompt_id,
                              const CefString& requesting_origin,
                              uint32_t requested_permissions,
                              CefRefPtr<CefPermissionPromptCallback> callback) override {
    Log("permission-prompt origin=" + requesting_origin.ToString() +
        " perms=" + std::to_string(requested_permissions) + " policy=" + g_perm);
    if (g_perm == "deny") {
      callback->Continue(CEF_PERMISSION_RESULT_DENY);
      return true;
    }
    if (g_perm == "accept") {
      callback->Continue(CEF_PERMISSION_RESULT_ACCEPT);
      return true;
    }
    return false;  // Chrome's own bubble.
  }
  void OnDismissPermissionPrompt(CefRefPtr<CefBrowser> browser,
                                 uint64_t prompt_id,
                                 cef_permission_request_result_t result) override {
    Log("permission-dismissed result=" + std::to_string(result));
  }
  bool OnRequestMediaAccessPermission(CefRefPtr<CefBrowser> browser,
                                      CefRefPtr<CefFrame> frame,
                                      const CefString& requesting_origin,
                                      uint32_t requested_permissions,
                                      CefRefPtr<CefMediaAccessCallback> callback) override {
    Log("media-permission origin=" + requesting_origin.ToString() +
        " perms=" + std::to_string(requested_permissions) + " policy=" + g_perm);
    if (g_perm == "deny") {
      callback->Cancel();
      return true;
    }
    return false;
  }

 private:
  IMPLEMENT_REFCOUNTING(Client);
};

void NewTab(const std::string& url, bool activate) {
  if (g_mode == "native") {
    auto t = std::make_unique<Tab>();
    t->id = g_next_id++;
    if (activate) g_active = t->id;
    g_pending_native = t->id;
    g_tabs.push_back(std::move(t));
    CefWindowInfo info;
    const NSSize size = g_container.bounds.size;
    info.SetAsChild((__bridge void*)g_container,
                    CefRect(0, 0, (int)size.width, (int)size.height));
    info.runtime_style = CEF_RUNTIME_STYLE_CHROME;  // CEF makes it Alloy anyway
    CefBrowserHost::CreateBrowser(info, g_client, url, CefBrowserSettings(), nullptr, nullptr);
    return;
  }
  auto view = CefBrowserView::CreateBrowserView(g_client, url, CefBrowserSettings(), nullptr,
                                                nullptr, new TabViewDelegate());
  AddViewTab(view, activate);
}

// ---- Posted input (own queue only)

void PostClickAtScreen(NSPoint screen, int clicks) {
  const NSInteger num = [NSWindow windowNumberAtPoint:screen belowWindowWithWindowNumber:0];
  NSWindow* target = [NSApp windowWithWindowNumber:num];
  if (!target) {
    Log("click: no own window at point");
    return;
  }
  const NSPoint loc = [target convertPointFromScreen:screen];
  const NSTimeInterval now = [NSProcessInfo processInfo].systemUptime;
  for (int c = 1; c <= clicks; ++c) {
    for (NSEventType type : {NSEventTypeLeftMouseDown, NSEventTypeLeftMouseUp}) {
      NSEvent* e = [NSEvent mouseEventWithType:type
                                      location:loc
                                 modifierFlags:0
                                     timestamp:now
                                  windowNumber:target.windowNumber
                                       context:nil
                                   eventNumber:0
                                    clickCount:c
                                      pressure:type == NSEventTypeLeftMouseDown ? 1.0f : 0.0f];
      [NSApp postEvent:e atStart:NO];
    }
  }
  Log("click posted to window " + std::to_string(target.windowNumber) + " (" +
      class_getName([target class]) + ")");
}

unsigned short KeyCodeFor(char c) {
  static const unsigned short kLetters[26] = {0x00, 0x0B, 0x08, 0x02, 0x0E, 0x03, 0x05, 0x04, 0x22,
                                              0x26, 0x28, 0x25, 0x2E, 0x2D, 0x1F, 0x23, 0x0C, 0x0F,
                                              0x01, 0x11, 0x20, 0x09, 0x0D, 0x07, 0x10, 0x06};
  if (c >= 'a' && c <= 'z') return kLetters[c - 'a'];
  if (c == ' ') return 0x31;
  return 0x31;
}

void PostTyping(const std::string& text) {
  NSWindow* w = NSApp.keyWindow;
  if (!w) {
    Log("type: no key window");
    return;
  }
  const NSTimeInterval now = [NSProcessInfo processInfo].systemUptime;
  for (char c : text) {
    NSString* s = [NSString stringWithFormat:@"%c", c];
    for (NSEventType type : {NSEventTypeKeyDown, NSEventTypeKeyUp}) {
      NSEvent* e = [NSEvent keyEventWithType:type
                                    location:NSZeroPoint
                               modifierFlags:0
                                   timestamp:now
                                windowNumber:w.windowNumber
                                     context:nil
                                  characters:s
                 charactersIgnoringModifiers:s
                                   isARepeat:NO
                                     keyCode:KeyCodeFor(c)];
      [NSApp postEvent:e atStart:NO];
    }
  }
  Log("typed into window " + std::to_string(w.windowNumber));
}

// ---- reparent (b): move the page view of a Chrome-style top-level window

NSView* FindViewOfClass(NSView* root, const char* cls) {
  if (!root) return nil;
  if (strcmp(class_getName([root class]), cls) == 0) return root;
  for (NSView* v in root.subviews) {
    if (NSView* f = FindViewOfClass(v, cls)) return f;
  }
  return nil;
}

std::string Reparent(Tab* t) {
  NSWindow* src = TabNSWindow(t);
  if (!src || !g_container) return "\"no window\"";
  NSView* page = FindViewOfClass(src.contentView, "WebContentsViewCocoa");
  if (!page) return "\"no WebContentsViewCocoa\"";
  [page removeFromSuperview];
  [g_container addSubview:page];
  [page setFrame:g_container.bounds];
  t->moved_view = page;
  // The Browser window itself must not cover the tab area any more.
  [src orderOut:nil];
  return "\"moved\"";
}

// ---- Commands

std::string InfoJson() {
  std::ostringstream o;
  NSWindow* main = MainNSWindow();
  const CefRect area = AreaScreenRect();
  o << "{\"mode\":\"" << g_mode << "\",\"active\":" << g_active << ",\"area\":[" << area.x << ","
    << area.y << "," << area.width << "," << area.height << "]";
  o << ",\"main\":" << WindowJson(main);
  o << ",\"keyWindow\":" << (NSApp.keyWindow ? NSApp.keyWindow.windowNumber : 0);
  o << ",\"appActive\":" << (NSApp.active ? "true" : "false");
  o << ",\"tabs\":[";
  bool first = true;
  for (auto& t : g_tabs) {
    if (!first) o << ",";
    first = false;
    std::string style = "none";
    std::string url;
    if (t->browser) {
      style = t->browser->GetHost()->GetRuntimeStyle() == CEF_RUNTIME_STYLE_CHROME ? "chrome"
                                                                                   : "alloy";
      url = t->browser->GetMainFrame()->GetURL().ToString();
    }
    o << "{\"id\":" << t->id << ",\"style\":\"" << style << "\",\"url\":\"" << Esc(url)
      << "\",\"window\":" << WindowJson(TabNSWindow(t.get()));
    if (t->browser) {
      NSView* hv = (__bridge NSView*)t->browser->GetHost()->GetWindowHandle();
      o << ",\"handleClass\":\"" << (hv ? class_getName([hv class]) : "nil") << "\"";
      o << ",\"handleWindow\":" << (hv.window ? hv.window.windowNumber : 0);
    }
    o << "}";
  }
  o << "],\"windows\":[";
  first = true;
  for (NSWindow* w in NSApp.windows) {
    if (!first) o << ",";
    first = false;
    o << WindowJson(w);
  }
  o << "]}";
  return o.str();
}

std::string RunCommand(CefRefPtr<CefDictionaryValue> cmd) {
  const std::string c = cmd->GetString("c");
  if (c == "info") return InfoJson();
  if (c == "newtab") {
    NewTab(cmd->GetString("url"), !cmd->HasKey("background"));
    return "true";
  }
  if (c == "activate") {
    g_active = cmd->GetInt("id");
    ShowActive();
    return "true";
  }
  if (c == "close") {
    Tab* t = FindTab(cmd->GetInt("id"));
    if (!t || !t->browser) return "false";
    if (t->window)
      t->window->Close();
    else
      t->browser->GetHost()->CloseBrowser(false);
    return "true";
  }
  if (c == "navigate") {
    Tab* t = FindTab(cmd->GetInt("id"));
    if (!t || !t->browser) return "false";
    t->browser->GetMainFrame()->LoadURL(cmd->GetString("url"));
    return "true";
  }
  if (c == "js") {  // runs in a tab's main frame (no gesture)
    Tab* t = FindTab(cmd->GetInt("id"));
    if (!t || !t->browser) return "false";
    t->browser->GetMainFrame()->ExecuteJavaScript(cmd->GetString("code"), "", 0);
    return "true";
  }
  if (c == "print") {
    Tab* t = FindTab(cmd->GetInt("id"));
    if (!t || !t->browser) return "false";
    t->browser->GetHost()->Print();
    return "true";
  }
  if (c == "find") {
    Tab* t = FindTab(cmd->GetInt("id"));
    if (!t || !t->browser) return "false";
    t->browser->GetHost()->Find(cmd->GetString("text"), true, false, false);
    return "true";
  }
  if (c == "devtools") {
    Tab* t = FindTab(cmd->GetInt("id"));
    if (!t || !t->browser) return "false";
    t->browser->GetHost()->ShowDevTools(CefWindowInfo(), g_client, CefBrowserSettings(), CefPoint());
    return "true";
  }
  if (c == "clickarea" || c == "clickmain") {
    // clickarea: x,y DIP inside the tab area; clickmain: inside the main
    // window's client area. Routed like the window server would: to the
    // topmost own window at that screen point.
    int x = cmd->GetInt("x"), y = cmd->GetInt("y");
    if (c == "clickarea") {
      const CefRect a = AreaScreenRect();
      x += a.x;
      y += a.y;
    } else {
      const CefRect b = g_main->GetClientAreaBoundsInScreen();
      x += b.x;
      y += b.y;
    }
    PostClickAtScreen(CocoaScreenPoint(x, y), cmd->HasKey("clicks") ? cmd->GetInt("clicks") : 1);
    return "true";
  }
  if (c == "hoverarea") {  // a mouse move over the tab area
    const CefRect a = AreaScreenRect();
    const NSPoint screen = CocoaScreenPoint(a.x + cmd->GetInt("x"), a.y + cmd->GetInt("y"));
    const NSInteger num = [NSWindow windowNumberAtPoint:screen belowWindowWithWindowNumber:0];
    NSWindow* target = [NSApp windowWithWindowNumber:num];
    if (!target) return "false";
    NSEvent* e = [NSEvent mouseEventWithType:NSEventTypeMouseMoved
                                    location:[target convertPointFromScreen:screen]
                               modifierFlags:0
                                   timestamp:[NSProcessInfo processInfo].systemUptime
                                windowNumber:target.windowNumber
                                     context:nil
                                 eventNumber:0
                                  clickCount:0
                                    pressure:0];
    [NSApp postEvent:e atStart:NO];
    return "true";
  }
  if (c == "type") {
    PostTyping(cmd->GetString("text"));
    return "true";
  }
  if (c == "move") {
    NSWindow* w = MainNSWindow();
    NSPoint o = w.frame.origin;
    [w setFrameOrigin:NSMakePoint(o.x + cmd->GetInt("dx"), o.y - cmd->GetInt("dy"))];
    return "true";
  }
  if (c == "resize") {
    NSWindow* w = MainNSWindow();
    NSRect f = w.frame;
    const CGFloat top = NSMaxY(f);
    f.size = NSMakeSize(cmd->GetInt("w"), cmd->GetInt("h"));
    f.origin.y = top - f.size.height;
    [w setFrame:f display:YES];
    return "true";
  }
  if (c == "minimize") {
    [MainNSWindow() miniaturize:nil];
    return "true";
  }
  if (c == "restore") {
    [MainNSWindow() deminiaturize:nil];
    return "true";
  }
  if (c == "fullscreen") {
    [MainNSWindow() toggleFullScreen:nil];
    return "true";
  }
  if (c == "activateapp") {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    [NSApp activateIgnoringOtherApps:YES];
#pragma clang diagnostic pop
    [MainNSWindow() makeKeyAndOrderFront:nil];
    return "true";
  }
  if (c == "reparent") {
    return Reparent(FindTab(cmd->GetInt("id")));
  }
  if (c == "otherkey") {  // another window of ours takes key status
    static NSWindow* __strong other = nil;
    if (!other) {
      other = [[NSWindow alloc] initWithContentRect:NSMakeRect(60, 60, 200, 100)
                                          styleMask:NSWindowStyleMaskTitled
                                            backing:NSBackingStoreBuffered
                                              defer:NO];
      other.releasedWhenClosed = NO;
    }
    if (cmd->HasKey("close")) {
      [other orderOut:nil];
    } else {
      [other makeKeyAndOrderFront:nil];
    }
    return "true";
  }
  if (c == "quit") {
    g_quitting = true;
    if (g_tabs.empty()) {
      g_main->Close();
    } else {
      for (auto& t : g_tabs) {
        if (t->window)
          t->window->Close();
        else if (t->browser)
          t->browser->GetHost()->CloseBrowser(true);
      }
    }
    return "true";
  }
  return "\"unknown command\"";
}

bool Client::OnConsoleMessage(CefRefPtr<CefBrowser> browser,
                              cef_log_severity_t level,
                              const CefString& message,
                              const CefString& source,
                              int line) {
  const std::string m = message.ToString();
  const bool sidebar =
      g_sidebar && g_sidebar->GetBrowser() && g_sidebar->GetBrowser()->IsSame(browser);
  if (sidebar && m.rfind("CMD:", 0) == 0) {
    CefRefPtr<CefValue> v = CefParseJSON(m.substr(4), JSON_PARSER_RFC);
    if (v && v->GetType() == VTYPE_DICTIONARY) {
      auto d = v->GetDictionary();
      const int id = d->GetInt("rid");
      const std::string result = RunCommand(d);
      Reply(id, result);
    }
    return true;
  }
  Tab* t = FindTabByBrowser(browser);
  Log("console " + (t ? std::to_string(t->id) : std::string(sidebar ? "sidebar" : "?")) + ": " + m);
  return false;
}

// ---- Main window

class AreaDelegate : public CefPanelDelegate {
 public:
  void OnLayoutChanged(CefRefPtr<CefView> view, const CefRect& new_bounds) override {
    PositionTabs();
  }

 private:
  IMPLEMENT_REFCOUNTING(AreaDelegate);
};

class MainWindowDelegate : public CefWindowDelegate {
 public:
  explicit MainWindowDelegate(std::vector<std::string> urls) : urls_(std::move(urls)) {}

  void OnWindowCreated(CefRefPtr<CefWindow> window) override {
    g_main = window;
    CefBoxLayoutSettings s;
    s.horizontal = true;
    auto layout = window->SetToBoxLayout(s);
    const std::string sidebar_html =
        "<html><head><title>SIDEBAR</title></head><body style='background:#223;color:#eee;"
        "margin:0;font:13px sans-serif'><div style='padding:8px'>Sidebar (Alloy)</div>"
        "<input id=q style='margin:8px;width:200px'>"
        "<script>window.__r={};var __n=0;window.cmd=function(o){o.rid=++__n;"
        "console.log('CMD:'+JSON.stringify(o));return o.rid;};</script></body></html>";
    g_sidebar = CefBrowserView::CreateBrowserView(
        g_client, "data:text/html," + CefURIEncode(sidebar_html, false).ToString(),
        CefBrowserSettings(), nullptr, nullptr, new SidebarDelegate());
    g_area = CefPanel::CreatePanel(new AreaDelegate());
    // ADR-0002: in a Chrome-style window an Alloy BrowserView is fine as long
    // as no Chrome-style BrowserView is added to this window later.
    window->AddChildView(g_sidebar);
    window->AddChildView(g_area);
    layout->SetFlexForView(g_sidebar, 0);
    layout->SetFlexForView(g_area, 1);
    g_sidebar->SetSize(CefSize(240, 800));
    window->SetTitle("Spike " + g_mode);
    window->Show();
    if (g_mode != "childwin") {
      NSWindow* w = MainNSWindow();
      NSView* content = w.contentView;
      NSView* parent = content.superview ?: content;
      g_container = [[NSView alloc] initWithFrame:NSZeroRect];
      g_container.wantsLayer = YES;
      [parent addSubview:g_container positioned:NSWindowAbove relativeTo:content];
    }
    // AppKit/Views put a child window back at its own place after the parent
    // comes back from the Dock: move the tab windows over the area again.
    [[NSNotificationCenter defaultCenter] addObserverForName:NSWindowDidDeminiaturizeNotification
                                                      object:MainNSWindow()
                                                       queue:nil
                                                  usingBlock:^(NSNotification*) {
                                                    PositionTabs();
                                                  }];
    PositionTabs();
    for (const auto& u : urls_) NewTab(u, true);
    Log("main-window-created");
  }

  void OnWindowDestroyed(CefRefPtr<CefWindow> window) override {
    g_sidebar = nullptr;
    g_area = nullptr;
    g_main = nullptr;
    CefQuitMessageLoop();
  }

  bool CanClose(CefRefPtr<CefWindow> window) override {
    if (!g_tabs.empty()) {
      g_quitting = true;
      for (auto& t : g_tabs) {
        if (t->window)
          t->window->Close();
        else if (t->browser)
          t->browser->GetHost()->CloseBrowser(true);
      }
      return false;
    }
    auto b = g_sidebar ? g_sidebar->GetBrowser() : nullptr;
    return b ? b->GetHost()->TryCloseBrowser() : true;
  }

  CefRect GetInitialBounds(CefRefPtr<CefWindow> window) override {
    return CefRect(120, 80, 1200, 760);
  }
  cef_runtime_style_t GetWindowRuntimeStyle() override { return CEF_RUNTIME_STYLE_CHROME; }
  void OnWindowBoundsChanged(CefRefPtr<CefWindow> window, const CefRect& new_bounds) override {
    PositionTabs();
  }
  void OnWindowFullscreenTransition(CefRefPtr<CefWindow> window, bool is_completed) override {
    Log(std::string("fullscreen-transition completed=") + (is_completed ? "1" : "0"));
    if (is_completed) PositionTabs();
  }

 private:
  std::vector<std::string> urls_;
  IMPLEMENT_REFCOUNTING(MainWindowDelegate);
};

class App : public CefApp, public CefBrowserProcessHandler {
 public:
  CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override { return this; }
  void OnContextInitialized() override {
    auto cl = CefCommandLine::GetGlobalCommandLine();
    if (cl->HasSwitch("mode")) g_mode = cl->GetSwitchValue("mode");
    if (cl->HasSwitch("perm")) g_perm = cl->GetSwitchValue("perm");
    std::vector<std::string> urls;
    if (cl->HasSwitch("urls")) {
      std::stringstream ss(cl->GetSwitchValue("urls").ToString());
      std::string u;
      while (std::getline(ss, u, '|'))
        if (!u.empty()) urls.push_back(u);
    }
    g_client = new Client();
    Log("mode=" + g_mode + " perm=" + g_perm);
    CefWindow::CreateTopLevelWindow(new MainWindowDelegate(urls));
  }
  CefRefPtr<CefClient> GetDefaultClient() override { return g_client; }

 private:
  IMPLEMENT_REFCOUNTING(App);
};

}  // namespace

int main(int argc, char* argv[]) {
  CefScopedLibraryLoader library_loader;
  if (!library_loader.LoadInMain()) return 1;
  CefMainArgs main_args(argc, argv);
  int code = 0;
  @autoreleasepool {
    [SpikeApplication sharedApplication];
    CHECK([NSApp isKindOfClass:[SpikeApplication class]]);
    CefRefPtr<CefCommandLine> cl = CefCommandLine::CreateCommandLine();
    cl->InitFromArgv(argc, argv);
    g_spike_dir = cl->GetSwitchValue("spike-dir").ToString();
    if (g_spike_dir.empty()) g_spike_dir = "/tmp/chrometabs-spike-profile";
    CefSettings settings;
#if !defined(CEF_USE_SANDBOX)
    settings.no_sandbox = true;
#endif
    CefString(&settings.root_cache_path) = g_spike_dir;
    CefString(&settings.cache_path) = g_spike_dir + "/Default";
    CefRefPtr<App> app(new App);
    if (!CefInitialize(main_args, settings, app.get(), nullptr)) return CefGetExitCode();
    CefRunMessageLoop();
    CefShutdown();
  }
  return code;
}
