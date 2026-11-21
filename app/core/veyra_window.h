// One Veyra browser window: the internal UI sidebar on the left and web
// content tabs on the right, built with the CEF Views framework.
// Covers (Phase 1 spike): WIN-001, TAB-001, VT-001, OMN-001, ARC-003, ARC-005,
// SEC-006, SEC-009

#pragma once

#include <memory>
#include <string>
#include <vector>

#include "include/cef_client.h"
#include "include/views/cef_browser_view.h"
#include "include/views/cef_panel.h"
#include "include/views/cef_window.h"
#include "include/wrapper/cef_message_router.h"

namespace veyra {

class VeyraWindow : public CefWindowDelegate,
                    public CefBrowserViewDelegate,
                    public CefClient,
                    public CefDisplayHandler,
                    public CefLifeSpanHandler,
                    public CefLoadHandler,
                    public CefKeyboardHandler,
                    public CefRequestHandler,
                    public CefPermissionHandler,
                    public CefDownloadHandler,
                    public CefMessageRouterBrowserSide::Handler {
 public:
  // Creates and shows a new top-level window with one new tab.
  static void Create();
  // Asks every open window to close (app quit on macOS).
  static void CloseAll();

  // CefWindowDelegate
  void OnWindowCreated(CefRefPtr<CefWindow> window) override;
  void OnWindowDestroyed(CefRefPtr<CefWindow> window) override;
  bool CanClose(CefRefPtr<CefWindow> window) override;
  CefRect GetInitialBounds(CefRefPtr<CefWindow> window) override;
  cef_runtime_style_t GetWindowRuntimeStyle() override;

  // CefBrowserViewDelegate
  void OnBrowserCreated(CefRefPtr<CefBrowserView> browser_view,
                        CefRefPtr<CefBrowser> browser) override;
  cef_runtime_style_t GetBrowserRuntimeStyle() override;
  CefSize GetPreferredSize(CefRefPtr<CefView> view) override;

  // CefClient
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  CefRefPtr<CefKeyboardHandler> GetKeyboardHandler() override { return this; }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
  CefRefPtr<CefPermissionHandler> GetPermissionHandler() override {
    return this;
  }
  CefRefPtr<CefDownloadHandler> GetDownloadHandler() override { return this; }
  bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
                                CefRefPtr<CefFrame> frame,
                                CefProcessId source_process,
                                CefRefPtr<CefProcessMessage> message) override;

  // CefDisplayHandler
  void OnAddressChange(CefRefPtr<CefBrowser> browser,
                       CefRefPtr<CefFrame> frame,
                       const CefString& url) override;
  void OnTitleChange(CefRefPtr<CefBrowser> browser,
                     const CefString& title) override;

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
                            bool is_loading,
                            bool can_go_back,
                            bool can_go_forward) override;

  // CefKeyboardHandler
  bool OnPreKeyEvent(CefRefPtr<CefBrowser> browser,
                     const CefKeyEvent& event,
                     CefEventHandle os_event,
                     bool* is_keyboard_shortcut) override;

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

  // CefPermissionHandler — Phase 1: deny everything immediately so pages never
  // hang waiting for a prompt that Alloy style does not show. Veyra's own
  // prompts replace this in PERM-001/002.
  bool OnRequestMediaAccessPermission(
      CefRefPtr<CefBrowser> browser,
      CefRefPtr<CefFrame> frame,
      const CefString& requesting_origin,
      uint32_t requested_permissions,
      CefRefPtr<CefMediaAccessCallback> callback) override;
  bool OnShowPermissionPrompt(
      CefRefPtr<CefBrowser> browser,
      uint64_t prompt_id,
      const CefString& requesting_origin,
      uint32_t requested_permissions,
      CefRefPtr<CefPermissionPromptCallback> callback) override;

  // CefDownloadHandler — Phase 1: save to the default Downloads folder (or
  // --veyra-download-dir for tests) without a dialog. Download UI: DL-001.
  bool OnBeforeDownload(CefRefPtr<CefBrowser> browser,
                        CefRefPtr<CefDownloadItem> download_item,
                        const CefString& suggested_name,
                        CefRefPtr<CefBeforeDownloadCallback> callback) override;

  // CefLifeSpanHandler (continued)
  bool DoClose(CefRefPtr<CefBrowser> browser) override;

  // CefMessageRouterBrowserSide::Handler
  using CefMessageRouterBrowserSide::Handler::OnQuery;
  bool OnQuery(CefRefPtr<CefBrowser> browser,
               CefRefPtr<CefFrame> frame,
               int64_t query_id,
               const CefString& request,
               bool persistent,
               CefRefPtr<Callback> callback) override;
  void OnQueryCanceled(CefRefPtr<CefBrowser> browser,
                       CefRefPtr<CefFrame> frame,
                       int64_t query_id) override;

  // Called by the sidebar's view delegate once its browser exists.
  void SetUiBrowser(CefRefPtr<CefBrowser> browser) { ui_browser_ = browser; }

 private:
  struct Tab {
    bool closing = false;  // Close requested by Veyra (vs. unexpected).
    int id = 0;
    CefRefPtr<CefBrowserView> view;
    CefRefPtr<CefBrowser> browser;  // Set once created.
    std::string url;
    std::string title;
    bool loading = false;
    bool can_go_back = false;
    bool can_go_forward = false;
  };

  VeyraWindow();

  void NewTab(const std::string& url, bool activate);
  void ActivateTab(int id);
  void CloseTab(int id);
  void Navigate(const std::string& text);
  void FocusAddressField();
  void ToggleDevTools();

  Tab* ActiveTab();
  Tab* FindTabByBrowser(CefRefPtr<CefBrowser> browser);
  Tab* FindTabById(int id);
  bool IsUiBrowser(CefRefPtr<CefBrowser> browser) const;

  // Sends the full UI state snapshot to the sidebar (see ui/BRIDGE.md).
  void PushState();
  void PushEvent(const std::string& name, CefRefPtr<CefDictionaryValue> data);

  bool IsAttached(const Tab& tab) const;

  // Phase 1 spike (ADR-002): --veyra-chrome-style-tabs makes tabs Chrome-style
  // BrowserViews. A Chrome-style window hosts at most one of them, so only the
  // active tab's view is attached; the others are detached.
  bool chrome_tabs_ = false;

  CefRefPtr<CefWindow> window_;
  CefRefPtr<CefBrowserViewDelegate> ui_view_delegate_;
  CefRefPtr<CefBrowserView> ui_view_;
  CefRefPtr<CefBrowser> ui_browser_;
  CefRefPtr<CefPanel> content_panel_;
  CefRefPtr<CefMessageRouterBrowserSide> router_;

  std::vector<std::unique_ptr<Tab>> tabs_;
  int active_tab_id_ = 0;
  int next_tab_id_ = 1;
  bool closing_ = false;

  // Persistent "events.subscribe" query from the sidebar.
  CefRefPtr<Callback> events_callback_;
  int64_t events_query_id_ = 0;

  IMPLEMENT_REFCOUNTING(VeyraWindow);
};

}  // namespace veyra
