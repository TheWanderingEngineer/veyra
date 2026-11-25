// The command palette overlay (KEY-003, KEY-004, TAB-009): a small frameless
// window centred near the top of the browser window that opened it, showing
// veyra://palette/. Tabs are native child windows, so an overlay inside the
// sidebar could not cover the page; a separate top-level window can. The page
// is an Alloy BrowserView of the global context (like the sidebar): it never
// shows web content.
//
// Bridge: the page may call only the palette.* commands and the read-only
// feature commands listed in docs/bridge/palette.md. palette.close/resize are
// handled here; everything else goes to the opening window
// (VeyraWindow::HandlePaletteQuery), which runs commands in that window. The
// palette closes on Esc, when it loses focus, after running something, and
// when its opener closes. One palette at a time.

#pragma once

#include <string>

#include "app/core/internal_pages.h"
#include "include/cef_client.h"
#include "include/views/cef_browser_view.h"
#include "include/views/cef_window.h"
#include "include/wrapper/cef_message_router.h"

namespace veyra {

class PaletteWindow : public CefWindowDelegate,
                      public CefBrowserViewDelegate,
                      public CefClient,
                      public CefLifeSpanHandler,
                      public CefRequestHandler,
                      public CefKeyboardHandler,
                      public CefDisplayHandler,
                      public CefMessageRouterBrowserSide::Handler {
 public:
  // What the palette starts with: everything, open tabs ("@", tab search) or
  // the keyboard shortcut list (KEY-007).
  enum class Mode { kAll, kTabs, kShortcuts };

  struct Options {
    int opener_window_id = 0;
    CefRefPtr<CefWindow> opener;  // Positions the palette; owner window.
    Mode mode = Mode::kAll;
    std::string theme;            // "system" | "light" | "dark"
    FinishMarkup finish;          // The profile's finish (THM-013).
    bool is_private = false;      // Private tint (INC-003).
  };

  // Opens the palette for a window, closing any palette already open (a
  // second request from the same window in the same mode closes it: the
  // shortcut toggles).
  static void Toggle(const Options& options);
  static void CloseCurrent();
  // Closes the palette if |window_id| opened it (that window is closing).
  static void CloseForOpener(int window_id);
  static bool IsOpen();
  static int OpenerWindowId();

  // Tests (--veyra-palette-test): the page's browser, whether the page has
  // loaded its data (called palette.list), and console lines it printed
  // that start with "VEYRA_PALETTE_TEST".
  static CefRefPtr<CefBrowser> CurrentBrowser();
  static bool PageReady();
  static std::string TakeTestOutput();
  // Keeps the palette open when it loses focus (tests run in the background).
  static void SetKeepOpenOnBlurForTests(bool keep);

  // CefWindowDelegate
  void OnWindowCreated(CefRefPtr<CefWindow> window) override;
  void OnWindowDestroyed(CefRefPtr<CefWindow> window) override;
  void OnWindowActivationChanged(CefRefPtr<CefWindow> window, bool active) override;
  bool CanClose(CefRefPtr<CefWindow> window) override;
  CefRect GetInitialBounds(CefRefPtr<CefWindow> window) override;
  CefRefPtr<CefWindow> GetParentWindow(CefRefPtr<CefWindow> window, bool* is_menu,
                                       bool* can_activate_menu) override;
  bool IsFrameless(CefRefPtr<CefWindow> window) override { return true; }
  bool CanResize(CefRefPtr<CefWindow> window) override { return false; }
  bool CanMaximize(CefRefPtr<CefWindow> window) override { return false; }
  bool CanMinimize(CefRefPtr<CefWindow> window) override { return false; }
  cef_runtime_style_t GetWindowRuntimeStyle() override { return CEF_RUNTIME_STYLE_ALLOY; }

  // CefBrowserViewDelegate
  void OnBrowserCreated(CefRefPtr<CefBrowserView> browser_view,
                        CefRefPtr<CefBrowser> browser) override;
  cef_runtime_style_t GetBrowserRuntimeStyle() override { return CEF_RUNTIME_STYLE_ALLOY; }

  // CefClient
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
  CefRefPtr<CefKeyboardHandler> GetKeyboardHandler() override { return this; }
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
  bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
                                CefRefPtr<CefFrame> frame,
                                CefProcessId source_process,
                                CefRefPtr<CefProcessMessage> message) override;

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
                     bool* no_javascript_access) override {
    return true;  // Never.
  }
  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override;

  // CefRequestHandler
  bool OnBeforeBrowse(CefRefPtr<CefBrowser> browser,
                      CefRefPtr<CefFrame> frame,
                      CefRefPtr<CefRequest> request,
                      bool user_gesture,
                      bool is_redirect) override;
  void OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser,
                                 TerminationStatus status,
                                 int error_code,
                                 const CefString& error_string) override;

  // CefKeyboardHandler
  bool OnPreKeyEvent(CefRefPtr<CefBrowser> browser,
                     const CefKeyEvent& event,
                     CefEventHandle os_event,
                     bool* is_keyboard_shortcut) override;

  // CefDisplayHandler
  bool OnConsoleMessage(CefRefPtr<CefBrowser> browser,
                        cef_log_severity_t level,
                        const CefString& message,
                        const CefString& source,
                        int line) override;

  // CefMessageRouterBrowserSide::Handler
  using CefMessageRouterBrowserSide::Handler::OnQuery;
  bool OnQuery(CefRefPtr<CefBrowser> browser,
               CefRefPtr<CefFrame> frame,
               int64_t query_id,
               const CefString& request,
               bool persistent,
               CefRefPtr<Callback> callback) override;

 private:
  explicit PaletteWindow(const Options& options);
  std::string PageUrl() const;
  CefRect BoundsForHeight(int height) const;

  const Options options_;
  CefRefPtr<CefWindow> window_;
  CefRefPtr<CefBrowserView> view_;
  CefRefPtr<CefBrowser> browser_;
  CefRefPtr<CefMessageRouterBrowserSide> router_;
  int height_;
  bool closing_ = false;
  bool was_active_ = false;
  bool page_ready_ = false;

  IMPLEMENT_REFCOUNTING(PaletteWindow);
};

}  // namespace veyra
