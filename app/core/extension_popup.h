// An extension's action popup (EXT-003, EXT-009), shown like a first-class
// browser shows it: a small frameless window owned by the browser window,
// floating to the right of the sidebar and top-aligned with the extension's
// button, sized to the popup page's own preferred size.
//
//  - Size: Chromium's auto-resize (CefBrowserHost::SetAutoResizeEnabled,
//    Chrome's limits 25x25 .. 800x600) reports the page's preferred size in
//    OnAutoResize; the window follows it, also when the content changes
//    later. The page lays itself out at exactly that size, so there are no
//    scrollbars unless the content is larger than 800x600.
//  - Look: Windows 11 rounded corners, the system shadow and a 1 px border
//    in Veyra's theme colors (app/platform/popup_window.h); the window and
//    page background is the sidebar's color until the page paints.
//  - Open: the window stays a single pixel until the page has loaded and
//    reported its size (so it never shows a wrong-size or empty frame; a
//    hidden or transparent window would make Chromium treat the page as
//    occluded, and an occluded page reports no size), then fades in and
//    slides a few pixels away from the sidebar (no animation when the OS
//    asks for reduced motion). Fallback: shown after 1.5 s.
//  - Close: Esc, losing focus (click anywhere else), clicking the
//    extension's button again, or its window closing. One popup at a time.
//
// It hosts exactly one Chrome-style BrowserView (CEF allows one per window).

#pragma once

#include <functional>
#include <string>

#include "include/cef_client.h"
#include "include/cef_request_context.h"
#include "include/views/cef_browser_view.h"
#include "include/views/cef_window.h"

namespace veyra {

class ExtensionPopup : public CefWindowDelegate,
                       public CefBrowserViewDelegate,
                       public CefClient,
                       public CefLifeSpanHandler,
                       public CefLoadHandler,
                       public CefRequestHandler,
                       public CefDisplayHandler,
                       public CefKeyboardHandler {
 public:
  struct Params {
    std::string extension_id;
    std::string name;  // Window title (screen readers, task switchers).
    std::string url;  // chrome-extension://<id>/<popup>
    // Screen DIP: the extension's button, and the right edge of the sidebar
    // the popup floats next to.
    CefRect anchor;
    int sidebar_right = 0;
    // URL of the tab the popup was opened for (the extension sees that tab
    // as "current", see VeyraApp).
    std::string owner_url;
    // The profile's request context the extension lives in (null: global).
    CefRefPtr<CefRequestContext> context;
    CefRefPtr<CefWindow> opener;  // Owner window.
    int opener_window_id = 0;
    // Theme (ARGB): background until the page paints, and the 1 px border.
    uint32_t background = 0xFFFFFFFF;
    uint32_t border = 0xFFD9D9DA;
    // Told when the popup window opens (true) and when it is gone (false):
    // the sidebar shows the button pressed meanwhile.
    std::function<void(bool open)> on_state;

    // Derives both from the sidebar's colors (ARGB): the surface color the
    // sidebar's popovers use, and a strong hairline (tokens.css
    // --border-strong: about 16 % text on the background).
    void SetThemeColors(uint32_t sidebar_bg, uint32_t sidebar_text);
  };

  // Opens the popup, closing any other one. Asking again for the popup that
  // is open (or that a press on its own button just closed) closes it
  // instead: the button toggles, like Chrome's toolbar buttons.
  static void Toggle(const Params& params);
  static void CloseCurrent();
  // Closes the popup if |window_id| opened it (that window is closing).
  static void CloseForOpener(int window_id);

  // Tests (--veyra-extpopup-test).
  struct TestState {
    bool open = false;      // A popup window exists.
    bool revealed = false;  // Faded in (or shown without animation).
    bool animating = false;
    std::string extension_id;
    CefRect bounds;          // Window bounds, screen DIP.
    CefRect anchor;          // The button, screen DIP.
    int sidebar_right = 0;
    CefSize content;         // Last auto-resize size (DIP), 0x0 if none.
    int auto_resizes = 0;
    std::string frame;       // What StylePopupWindow applied.
    double opacity = 0;
    bool active = false;
    uint32_t background = 0;
    CefWindowHandle handle = nullptr;
  };
  static TestState GetTestState();
  static CefRefPtr<CefBrowser> CurrentBrowserForTests();
  // Console lines starting with "VEYRA_POPUP_TEST" (since the last call).
  static std::string TakeTestOutput();
  // Pretends the mouse is at |screen_dip| with the button down when the
  // popup loses focus (a press on the extension button), until cleared.
  static void SetPressForTests(bool active, const CefPoint& screen_dip = CefPoint());

  // CefWindowDelegate
  void OnWindowCreated(CefRefPtr<CefWindow> window) override;
  void OnWindowDestroyed(CefRefPtr<CefWindow> window) override;
  void OnWindowActivationChanged(CefRefPtr<CefWindow> window,
                                 bool active) override;
  bool CanClose(CefRefPtr<CefWindow> window) override;
  CefRect GetInitialBounds(CefRefPtr<CefWindow> window) override;
  CefRefPtr<CefWindow> GetParentWindow(CefRefPtr<CefWindow> window, bool* is_menu,
                                       bool* can_activate_menu) override;
  bool IsFrameless(CefRefPtr<CefWindow> window) override { return true; }
  bool CanResize(CefRefPtr<CefWindow> window) override { return false; }
  bool CanMaximize(CefRefPtr<CefWindow> window) override { return false; }
  bool CanMinimize(CefRefPtr<CefWindow> window) override { return false; }
  cef_runtime_style_t GetWindowRuntimeStyle() override {
    return CEF_RUNTIME_STYLE_CHROME;
  }

  // CefBrowserViewDelegate
  void OnBrowserCreated(CefRefPtr<CefBrowserView> browser_view,
                        CefRefPtr<CefBrowser> browser) override;
  cef_runtime_style_t GetBrowserRuntimeStyle() override {
    return CEF_RUNTIME_STYLE_CHROME;
  }

  // CefClient
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
  CefRefPtr<CefKeyboardHandler> GetKeyboardHandler() override { return this; }

  // CefLifeSpanHandler
  bool OnBeforePopup(CefRefPtr<CefBrowser> browser,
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
                     bool* no_javascript_access) override;
  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override;

  // CefLoadHandler
  void OnLoadingStateChange(CefRefPtr<CefBrowser> browser,
                            bool isLoading,
                            bool canGoBack,
                            bool canGoForward) override;

  // CefRequestHandler
  void OnRenderViewReady(CefRefPtr<CefBrowser> browser) override;
  // Never an internal page in the popup (SEC-006): browser-side check that
  // also holds for a compromised extension renderer.
  bool OnBeforeBrowse(CefRefPtr<CefBrowser> browser,
                      CefRefPtr<CefFrame> frame,
                      CefRefPtr<CefRequest> request,
                      bool user_gesture,
                      bool is_redirect) override;

  // CefDisplayHandler
  bool OnConsoleMessage(CefRefPtr<CefBrowser> browser,
                        cef_log_severity_t level,
                        const CefString& message,
                        const CefString& source,
                        int line) override;
  bool OnAutoResize(CefRefPtr<CefBrowser> browser,
                    const CefSize& new_size) override;

  // CefKeyboardHandler
  bool OnPreKeyEvent(CefRefPtr<CefBrowser> browser,
                     const CefKeyEvent& event,
                     CefEventHandle os_event,
                     bool* is_keyboard_shortcut) override;

 private:
  explicit ExtensionPopup(const Params& params);
  // Window bounds (screen DIP) for a content size; |slide| shifts the
  // window towards the sidebar (open animation).
  CefRect BoundsForSize(const CefSize& size, int slide = 0) const;
  // (Re)starts auto-resize: Chromium ignores the request while the page's
  // render widget does not exist yet, so it is repeated when it does.
  void EnableAutoResize(bool restart);
  void MaybeReveal();
  void Reveal();
  void AnimateStep(int step);
  void Close();

  const Params params_;
  CefRefPtr<CefWindow> window_;
  CefRefPtr<CefBrowserView> view_;
  CefRefPtr<CefBrowser> browser_;
  CefSize content_;        // Last size the page asked for (DIP).
  int auto_resizes_ = 0;
  bool loaded_ = false;    // First load finished.
  bool reveal_scheduled_ = false;
  bool revealed_ = false;
  bool animating_ = false;
  bool translucent_ = false;  // Window opacity is being animated.
  std::string frame_;
  bool closing_ = false;
  bool was_active_ = false;

  IMPLEMENT_REFCOUNTING(ExtensionPopup);
};

}  // namespace veyra
