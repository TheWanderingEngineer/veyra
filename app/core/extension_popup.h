// A small frameless window next to the sidebar that shows an extension's
// action popup (EXT-003). It hosts exactly one Chrome-style BrowserView (CEF
// allows one per window), auto-sizes to the popup's content like Chrome, and
// closes on Esc or when it loses focus.

#pragma once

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
                       public CefDisplayHandler,
                       public CefKeyboardHandler {
 public:
  // Opens |url|; |anchor| is the screen rect (DIP) the popup is placed next
  // to: to its right, top-aligned. Closes any popup already open.
  // |owner_url| is the URL of the tab the popup was opened for (used so the
  // extension sees that tab as "current", see VeyraApp).
  // |context| is the profile's request context the extension lives in
  // (null: the global context, i.e. the Default profile).
  static void Show(const std::string& url, const CefRect& anchor,
                   const std::string& owner_url,
                   CefRefPtr<CefRequestContext> context = nullptr);
  static void CloseCurrent();

  // CefWindowDelegate
  void OnWindowCreated(CefRefPtr<CefWindow> window) override;
  void OnWindowDestroyed(CefRefPtr<CefWindow> window) override;
  void OnWindowActivationChanged(CefRefPtr<CefWindow> window,
                                 bool active) override;
  bool CanClose(CefRefPtr<CefWindow> window) override;
  CefRect GetInitialBounds(CefRefPtr<CefWindow> window) override;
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
  ExtensionPopup(std::string url, const CefRect& anchor, std::string owner_url,
                 CefRefPtr<CefRequestContext> context);
  CefRect BoundsForSize(const CefSize& size) const;

  const std::string url_;
  const CefRect anchor_;
  const std::string owner_url_;
  CefRefPtr<CefRequestContext> context_;
  CefRefPtr<CefWindow> window_;
  CefRefPtr<CefBrowserView> view_;
  CefRefPtr<CefBrowser> browser_;
  bool closing_ = false;
  bool was_active_ = false;


  IMPLEMENT_REFCOUNTING(ExtensionPopup);
};

}  // namespace veyra
