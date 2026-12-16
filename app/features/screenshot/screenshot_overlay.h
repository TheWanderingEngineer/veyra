// The screenshot tool's overlay (PG-007): a frameless window exactly over the page area of the window that asked,
// showing veyra://screenshot/ (ui/src/pages/screenshot). The page shows the frozen picture of the page (captured
// just before), lets the user pick a region, the visible area, the full page or an element, then edit the result
// (crop, redact, highlight, arrow, undo) and copy, save or keep it in the Vault.
//
// Why a separate top-level window (like the command palette, app/core/palette_window.h): tabs are native child
// windows (Windows) or their own child NSWindows (Chrome-style tabs on the Mac), which a view inside the browser
// window cannot cover; an owned window above it can, on both platforms and with both Mac tab styles. It is created
// for each capture and closed after it (nothing stays in memory or runs between captures). One at a time.
//
// The page may call only the screenshot.* commands below (its own message router; docs/bridge/screenshot.md):
//   screenshot.init {}                        -> {png, width, height, viewWidth, viewHeight, zoom, name, vault, ...}
//   screenshot.hit {x, y}                     -> {rect: {x, y, width, height}, doc: {...}, tag} | {}   (element pick)
//   screenshot.capture {kind: "full"} | {kind: "element", doc: {x, y, width, height}} -> {png, width, height, truncated}
//   screenshot.copy {data?, original?}        -> {ok}         (always PNG)
//   screenshot.save {data?, original?, format: "png"|"jpeg"} -> {path, name}
//   screenshot.vault {data?, original?, format} -> {queued}
//   screenshot.close {}
// |data| is the edited picture (base64 of the file); |original: "frozen"|"capture"| sends nothing and uses the
// picture the browser already holds (an unedited PNG, e.g. a long full-page capture). Esc closes it at every step,
// also before the page loaded.
//
// UI thread only.

#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "app/core/internal_pages.h"
#include "include/cef_client.h"
#include "include/views/cef_browser_view.h"
#include "include/views/cef_window.h"
#include "include/wrapper/cef_message_router.h"

namespace veyra::screenshot {

// What a capture works on and what it may do with the result (filled by the feature).
struct Session {
  int window_id = 0;
  CefRefPtr<CefWindow> opener;     // Positions and owns the overlay.
  CefRefPtr<CefBrowser> page;      // The tab's browser (captures, element hit tests).
  CefRect area;                    // The page area, screen DIPs.
  double zoom = 1;                 // The page's zoom factor (overlay CSS px per page CSS px).
  bool is_private = false;
  std::string url, title;
  std::vector<uint8_t> frozen_png; // The visible page when the tool opened.
  int frozen_width = 0, frozen_height = 0;
  std::string theme = "system";
  FinishMarkup finish;
  // What the result may go to. |save| writes into the downloads folder and lists it (path or "" in |done|);
  // |vault| queues an upload (false when it could not); null |vault|: the Vault is not available here.
  std::function<void(const std::string& name, const std::string& mime, std::vector<uint8_t> bytes,
                     std::function<void(const std::string& path)> done)>
      save;
  std::function<bool(const std::string& name, const std::string& mime, std::vector<uint8_t> bytes)> vault;
  std::function<bool(const std::vector<uint8_t>& png)> copy;
};

class Overlay : public CefWindowDelegate,
                public CefBrowserViewDelegate,
                public CefClient,
                public CefLifeSpanHandler,
                public CefRequestHandler,
                public CefKeyboardHandler,
                public CefDisplayHandler,
                public CefMessageRouterBrowserSide::Handler {
 public:
  // Opens the overlay for |session| (closing one that is open).
  static void Open(std::unique_ptr<Session> session);
  static void CloseCurrent();
  static bool IsOpen();
  static int OpenerWindowId();
  // Tests: overlays opened / closed (window destroyed) / browsers created / closed since start; the page loaded.
  struct Counts {
    int opened = 0, closed = 0, browsers_created = 0, browsers_closed = 0, live = 0;
    int refitted = 0;  // Windows whose bounds had to be corrected (FitToArea).
  };
  static Counts GetCounts();
  static bool PageReady();
  // Keeps the overlay open when it loses activation (tests run in the background).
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
  void OnBrowserCreated(CefRefPtr<CefBrowserView> browser_view, CefRefPtr<CefBrowser> browser) override;
  cef_runtime_style_t GetBrowserRuntimeStyle() override { return CEF_RUNTIME_STYLE_ALLOY; }

  // CefClient
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
  CefRefPtr<CefKeyboardHandler> GetKeyboardHandler() override { return this; }
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
  bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                                CefProcessId source_process, CefRefPtr<CefProcessMessage> message) override;

  // CefLifeSpanHandler
  bool OnBeforePopup(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int popup_id,
                     const CefString& target_url, const CefString& target_frame_name,
                     CefLifeSpanHandler::WindowOpenDisposition target_disposition, bool user_gesture,
                     const CefPopupFeatures& popup_features, CefWindowInfo& window_info,
                     CefRefPtr<CefClient>& client, CefBrowserSettings& settings,
                     CefRefPtr<CefDictionaryValue>& extra_info, bool* no_javascript_access) override {
    return true;  // Never.
  }
  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override;

  // CefRequestHandler
  bool OnBeforeBrowse(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefRefPtr<CefRequest> request,
                      bool user_gesture, bool is_redirect) override;
  void OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser, TerminationStatus status, int error_code,
                                 const CefString& error_string) override;

  // CefKeyboardHandler: Esc closes.
  bool OnPreKeyEvent(CefRefPtr<CefBrowser> browser, const CefKeyEvent& event, CefEventHandle os_event,
                     bool* is_keyboard_shortcut) override;

  // CefDisplayHandler
  bool OnConsoleMessage(CefRefPtr<CefBrowser> browser, cef_log_severity_t level, const CefString& message,
                        const CefString& source, int line) override;

  // CefMessageRouterBrowserSide::Handler
  using CefMessageRouterBrowserSide::Handler::OnQuery;
  bool OnQuery(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int64_t query_id,
               const CefString& request, bool persistent, CefRefPtr<Callback> callback) override;

 private:
  explicit Overlay(std::unique_ptr<Session> session);
  std::string PageUrl() const;
  void FitToArea();  // The window exactly over the page (macOS adds a title bar's room).
  void Init(CefRefPtr<Callback> callback);
  void Hit(CefRefPtr<CefDictionaryValue> args, CefRefPtr<Callback> callback);
  void Capture(CefRefPtr<CefDictionaryValue> args, CefRefPtr<Callback> callback);
  // The picture of a copy / save / vault request: |data| decoded, or the held original. Empty on a bad request.
  std::vector<uint8_t> PictureOf(CefRefPtr<CefDictionaryValue> args, std::string* error) const;
  std::string FileBaseName() const;

  std::unique_ptr<Session> session_;
  std::vector<uint8_t> capture_png_;  // The last full-page / element capture.
  CefRefPtr<CefWindow> window_;
  CefRefPtr<CefBrowserView> view_;
  CefRefPtr<CefBrowser> browser_;
  CefRefPtr<CefMessageRouterBrowserSide> router_;
  bool closing_ = false;
  bool was_active_ = false;
  bool page_ready_ = false;
  bool capturing_ = false;
  // Replies that arrive after the overlay closed are dropped.
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);

  IMPLEMENT_REFCOUNTING(Overlay);
};

}  // namespace veyra::screenshot
