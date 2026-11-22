// One Veyra browser window: the internal UI sidebar (an Alloy-style CEF
// BrowserView) on the left and web content tabs on the right.
//
// Tabs (ADR-0002): every tab is a Chrome-style CEF browser created as a native
// child window inside a platform TabContainer that follows the bounds of an
// empty placeholder panel in the Views layout. Only the active tab's window
// is visible. Chrome style brings extensions, the Chrome PDF viewer,
// permission bubbles and print preview; CEF allows only one Chrome-style
// *BrowserView* per window, which is why tabs are not BrowserViews.
//
// Covers: WIN-001, TAB-001, VT-001, OMN-001, ARC-003, ARC-005, SEC-006, SEC-009

#pragma once

#include <atomic>
#include <deque>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "app/core/extension_registry.h"
#include "app/features/feature.h"
#include "app/platform/tab_host.h"
#include "app/services/commands/command_registry.h"
#include "include/cef_client.h"
#include "include/views/cef_browser_view.h"
#include "include/views/cef_panel.h"
#include "include/views/cef_window.h"
#include "include/wrapper/cef_message_router.h"

namespace veyra {

class BrowserProfile;

class VeyraWindow : public CefWindowDelegate,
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
  // Creates and shows a new top-level window. With no |urls| it opens one new
  // tab page (or the --veyra-start-url(s) test pages).
  //
  // |is_private| (INC-001..003): every tab of the window uses the shared
  // in-memory private request context (see PrivateContext below), features
  // see TabInfo::is_private, and the sidebar is told to show the private
  // tint. Session restore never creates private windows.
  //
  // |profile_id| (PRF-001): the profile the window belongs to (0 = Default);
  // it is loaded first if needed. Normal windows use that profile's request
  // context; private windows stay off-the-record of the Default context but
  // use the profile's features (bookmarks, settings, search engine).
  static void Create(std::vector<std::string> urls = {}, int active_index = 0,
                     bool is_private = false, int64_t profile_id = 0);
  // The FeatureHost of one profile (app/features/feature.h), scoped to that
  // profile's windows. Called by ProfileHub when the profile loads.
  static std::unique_ptr<FeatureHost> CreateFeatureHost(BrowserProfile* profile);
  // Asks every open window to close (app quit on macOS, main menu Exit).
  static void CloseAll();
  // Profiles (app/core/profile_hub.h): focus the profile's most recently
  // active normal window (false if it has none); close all of its windows;
  // refresh every window after the profile list changed.
  static bool FocusProfileWindow(BrowserProfile* profile);
  static void CloseProfileWindows(BrowserProfile* profile);
  static void OnProfilesChanged();
  // Quits the app (after unloading every profile) if no browser window and
  // no profile picker is left.
  static void QuitIfIdle();
  // Opens |url| as a new foreground tab in the most recently active window of
  // the same kind as |context|: a private window for the private context,
  // else a window of the profile that owns |context| (null = Default). Used
  // to adopt browsers Chromium creates on its own (e.g. an extension's
  // chrome.tabs.create). Returns false if no window can take it; a private
  // URL never lands in a normal window.
  static bool OpenUrlInActiveWindow(const std::string& url,
                                    CefRefPtr<CefRequestContext> context = nullptr);
  // True for the in-memory context of private windows (or any off-the-record
  // context): non-global with an empty cache path.
  static bool IsPrivateContext(CefRefPtr<CefRequestContext> context);

  // CefWindowDelegate
  void OnWindowCreated(CefRefPtr<CefWindow> window) override;
  void OnWindowDestroyed(CefRefPtr<CefWindow> window) override;
  bool CanClose(CefRefPtr<CefWindow> window) override;
  void OnWindowActivationChanged(CefRefPtr<CefWindow> window,
                                 bool active) override;
  CefRect GetInitialBounds(CefRefPtr<CefWindow> window) override;
  cef_runtime_style_t GetWindowRuntimeStyle() override;

  // CefClient
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  CefRefPtr<CefKeyboardHandler> GetKeyboardHandler() override { return this; }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
  // A feature's handler (Feature::GetDownloadHandler) or the fallback below.
  CefRefPtr<CefDownloadHandler> GetDownloadHandler() override;
  CefRefPtr<CefPermissionHandler> GetPermissionHandler() override {
    return this;
  }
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
  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override;
  bool DoClose(CefRefPtr<CefBrowser> browser) override;
  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override;

  // CefLoadHandler
  void OnLoadStart(CefRefPtr<CefBrowser> browser,
                   CefRefPtr<CefFrame> frame,
                   TransitionType transition_type) override;
  void OnLoadingStateChange(CefRefPtr<CefBrowser> browser,
                            bool is_loading,
                            bool can_go_back,
                            bool can_go_forward) override;
  // UI-040: main-frame load failures show veyra://error/ in place of
  // Chromium's error page (app/core/veyra_window_errors.cc).
  void OnLoadEnd(CefRefPtr<CefBrowser> browser,
                 CefRefPtr<CefFrame> frame,
                 int httpStatusCode) override;
  void OnLoadError(CefRefPtr<CefBrowser> browser,
                   CefRefPtr<CefFrame> frame,
                   ErrorCode errorCode,
                   const CefString& errorText,
                   const CefString& failedUrl) override;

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
  // IO thread: hands tab requests to the feature's handler (Shields).
  CefRefPtr<CefResourceRequestHandler> GetResourceRequestHandler(
      CefRefPtr<CefBrowser> browser,
      CefRefPtr<CefFrame> frame,
      CefRefPtr<CefRequest> request,
      bool is_navigation,
      bool is_download,
      const CefString& request_initiator,
      bool& disable_default_handling) override;

  // CefPermissionHandler — Chrome-style tabs: Chrome shows its own permission
  // bubbles (return false = default handling). Alloy fallback tabs have no
  // prompt UI, so requests are denied immediately instead of hanging.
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
  void SetUiBrowser(CefRefPtr<CefBrowser> browser) {
    ui_browser_ = browser;
    ui_browser_id_ = browser ? browser->GetIdentifier() : 0;
  }
  // Called by the tab-area placeholder when its bounds change.
  void OnTabAreaLayoutChanged();
  // Re-applies which tab window is visible (CEF can re-show a hidden tab
  // right after creating it).
  void ApplyTabVisibility();
  // Receives a finished extension scan (posted back from a file thread).
  void OnExtensionsScanned(std::vector<ExtensionInfo> extensions);
  // --veyra-self-test: scripted tab open/switch/close/resize/quit sequence
  // with log assertions ("SELFTEST" lines in the debug log). TST-001.
  void RunSelfTestStep(int step);
  // --veyra-private-test[=<token>]: INC-001/INC-002 disk check driven from
  // the first (normal) window ("PRIVATETEST" lines in the debug log).
  void RunPrivateTestStep(int step);
  // --veyra-profile-test: PRF-001 isolation check driven from the first
  // window ("PROFILETEST" lines; exit code 0 only on pass).
  void RunProfileTestStep(int step);

  // ---- Commands, shortcuts and the command palette (ARC-006, KEY-001,
  // KEY-003, TAB-009, WIN-005; app/core/veyra_window_commands.cc).
  //
  // CefKeyboardHandler::OnKeyEvent: shortcuts the page may handle first
  // (CommandSpec::page_first) arrive here when the page did not.
  bool OnKeyEvent(CefRefPtr<CefBrowser> browser,
                  const CefKeyEvent& event,
                  CefEventHandle os_event) override;
  // CefWindowDelegate: keeps the layout right after entering/leaving full
  // screen by other means than F11.
  void OnWindowFullscreenTransition(CefRefPtr<CefWindow> window,
                                    bool is_completed) override;
  // A bridge call from the command palette opened by window |window_id|
  // (app/core/palette_window.h, docs/bridge/palette.md).
  // The live window with this id (null if closed).
  static VeyraWindow* FromId(int window_id);
  static void HandlePaletteQuery(int window_id, const std::string& cmd,
                                 CefRefPtr<CefDictionaryValue> args,
                                 CefRefPtr<Callback> callback);
  // Runs a registered command (window or feature) in this window. False if
  // |id| is unknown or the command did nothing (e.g. no tab to act on).
  bool RunCommand(std::string_view id);
  // --veyra-palette-test: palette, tab search and shortcut routing check
  // ("PALETTETEST" lines; exit code 0 only on pass).
  void RunPaletteTestStep(int step);

 private:
  // A command the window itself runs. To add one, add one line to the table
  // in VeyraWindow::WindowCommands() (veyra_window_commands.cc).
  struct WindowCommand {
    commands::CommandSpec spec;
    bool (*run)(VeyraWindow& window);  // false: not handled (key goes on).
  };
  static const std::vector<WindowCommand>& WindowCommands();
  // Window commands, then every feature's Commands(), for this platform.
  const commands::Registry& CommandRegistry();
  // OnPreKeyEvent (|pre|) and OnKeyEvent share this.
  bool HandleShortcut(const CefKeyEvent& event, bool pre,
                      bool* is_keyboard_shortcut);
  // Core sidebar commands commands.run / palette.open (ui/BRIDGE.md).
  bool HandleCommandBridge(const std::string& cmd,
                           CefRefPtr<CefDictionaryValue> args,
                           CefRefPtr<Callback> callback);
  void HandlePaletteCommand(const std::string& cmd,
                            CefRefPtr<CefDictionaryValue> args,
                            CefRefPtr<Callback> callback);
  void OpenPalette(int mode);  // PaletteWindow::Mode as int.
  bool SelectTab(int index);   // 0-based among open tabs; -1 = last.
  bool SelectAdjacentTab(int delta);
  void SetSidebarVisible(bool visible);
  void ToggleFullscreen();
  std::unique_ptr<commands::Registry> command_registry_;
  bool sidebar_hidden_ = false;  // Ctrl+Shift+E (user choice).
  bool fullscreen_ = false;      // F11 (WIN-005): sidebar hidden too.
  int palette_test_tab_id_ = 0;
  int page_first_runs_ = 0;  // Tests: page-first commands run from OnKeyEvent.

 private:
  struct Tab {
    int id = 0;
    CefRefPtr<CefBrowser> browser;  // Set in OnAfterCreated.
    std::string url;                // Current (or requested) URL.
    std::string created_url;        // URL the browser was created with.
    std::string title;
    bool loading = false;
    bool can_go_back = false;
    bool can_go_forward = false;
    bool closing = false;           // Close requested by Veyra.
    bool activated_once = false;    // OnTabActivated sent at least once.
    // Themed error pages (UI-040, app/core/veyra_window_errors.cc).
    std::string error_page_allowed;   // The one veyra://error URL Veyra may
                                      // load next in this tab (one-shot).
    CefRefPtr<CefFrame> error_frame;  // Chromium's error page to replace.
    int error_seq = 0;                // Invalidates pending fallbacks.
    bool main_frame_loaded = false;   // OnLoadEnd since the last OnLoadStart.
    int error_pages_shown = 0;        // Tests: error pages reached.
    std::string last_failed_url;      // Tests: URL of the last failure.
  };

  friend class WindowFeatureHost;

  VeyraWindow(std::vector<std::string> urls, int active_index, bool is_private,
              int64_t profile_id);
  // The most recently active normal (not private, not closing) window of
  // |profile|, or null.
  static VeyraWindow* NormalWindowOf(BrowserProfile* profile);
  // The window's profile's features and search template.
  FeatureRegistry& Features();
  std::string Resolve(std::string_view text) const;

  void NewTab(const std::string& url, bool activate);
  // Main menu / shortcut actions on the active tab (UI-050).
  void ZoomActiveTab(int delta);  // <0 out, >0 in, 0 reset.
  bool PrintActiveTab();
  bool FindInActiveTab();
  void UpdateWindowTitle();
  void StartNextTabCreation();
  void ActivateTab(int id);
  void CloseTab(int id);
  void Navigate(const std::string& text);
  void FocusAddressField();
  void FocusActiveTab();
  void ToggleDevTools();
  void RetryWindowClose();
  // Rescans installed extensions off the UI thread (throttled unless |force|).
  void RefreshExtensions(bool force);
  // One forced rescan ~12 s later (after Chromium flushed its prefs).
  void ScheduleExtensionRescan();
  void PushExtensions();
  void OpenExtensionPopup(const std::string& id);
  bool CheckTabsForSelfTest(const char* label, size_t expected_tabs);

  // Error pages (UI-040, app/core/veyra_window_errors.cc).
  // OnBeforeBrowse for a tab's main frame: true if the error page logic
  // decided (|*cancel| says whether to cancel the navigation).
  bool HandleErrorPageNavigation(Tab* tab, const std::string& url,
                                 unsigned transition_type, bool is_redirect,
                                 bool* cancel);
  // Turns Chromium's committed error page into veyra://error (replacing the
  // history entry); falls back to a plain load if that did not happen.
  void ReplaceWithErrorPage(int tab_id, int seq);
  void ErrorPageFallback(int tab_id, int seq);
  // Reload/Retry while a tab shows veyra://error: loads the failed URL again
  // (crashed pages: goes back to the crashed entry).
  void RetryErrorPage(int tab_id);
  // True if |browser|'s main frame shows veyra://error.
  static bool ShowsErrorPage(CefRefPtr<CefBrowser> browser);
  // The tab's renderer died: shows the "This page crashed" page.
  void ShowCrashedPage(Tab* tab, TerminationStatus status, int error_code);
  // --veyra-self-test: error page checks, then continues with |next_step|.
  void RunErrorPageSelfTestStep(int step, int next_step);
  int self_test_error_tab_id_ = 0;
  int self_test_crash_tab_id_ = 0;
  int self_test_error_count_ = 0;

  Tab* ActiveTab();
  Tab* FindTabByBrowser(CefRefPtr<CefBrowser> browser);
  Tab* FindTabById(int id);
  bool IsUiBrowser(CefRefPtr<CefBrowser> browser) const;
  void EraseTab(int id);

  // Sends the full UI state snapshot to the sidebar (see ui/BRIDGE.md).
  void PushState();
  void PushEvent(const std::string& name, CefRefPtr<CefDictionaryValue> data);
  // Sends a feature event to the sidebar and every subscribed internal page.
  void BroadcastEvent(const std::string& name, CefRefPtr<CefDictionaryValue> data);

  // Feature notifications (app/features/feature.h).
  TabInfo MakeTabInfo(const Tab& tab) const;
  template <typename Fn>
  void NotifyFeatures(Fn&& fn) {
    Features().ForEach(fn);
  }
  // Handles a bridge command from the sidebar ("ui") or an internal page.
  bool HandleCoreCommand(const std::string& cmd,
                         CefRefPtr<CefDictionaryValue> args,
                         const std::string& page_host, Tab* calling_tab,
                         int64_t query_id, bool persistent,
                         CefRefPtr<Callback> callback);

  const int window_id_;
  // Tabs to open when the window is created (empty: one new tab page).
  std::vector<std::string> initial_urls_;
  int initial_active_index_ = 0;

  CefRefPtr<CefWindow> window_;
  CefRefPtr<CefBrowserViewDelegate> ui_view_delegate_;
  CefRefPtr<CefBrowserView> ui_view_;
  CefRefPtr<CefBrowser> ui_browser_;
  // ui_browser_'s identifier, readable on the IO thread.
  std::atomic<int> ui_browser_id_{0};
  CefRefPtr<CefPanel> tab_area_;  // Empty placeholder that sizes the tabs.
  std::unique_ptr<platform::TabContainer> tab_container_;
  CefRefPtr<CefMessageRouterBrowserSide> router_;

  std::vector<std::unique_ptr<Tab>> tabs_;
  int active_tab_id_ = 0;
  bool closing_ = false;
  // --veyra-alloy-tabs: fallback to Alloy-style tab browsers.
  bool alloy_tabs_ = false;
  // Private window (INC-001): in-memory request context, nothing on disk.
  bool is_private_ = false;
  // The window's profile (never null; objects live until exit).
  BrowserProfile* profile_ = nullptr;
  // The shared private request context while this private window lives;
  // for normal windows the profile's context (null for the Default profile:
  // tabs use the global context).
  CefRefPtr<CefRequestContext> request_context_;
  // Activation order across windows (most recent = highest).
  int64_t last_active_seq_ = 0;
  // Download handler provided by a feature (null: this window's fallback).
  CefRefPtr<CefDownloadHandler> download_handler_;
  CefRefPtr<CefResourceRequestHandler> resource_request_handler_;

  // Tab browsers are created one at a time so OnAfterCreated can be matched
  // to the tab that requested it.
  std::deque<int> pending_tab_ids_;
  int creating_tab_id_ = 0;

  // Installed extensions (EXT-003), from the profile's own data.
  std::string profile_dir_;
  std::vector<ExtensionInfo> extensions_;
  int64_t last_extension_scan_ms_ = 0;
  bool extension_scan_running_ = false;

  // Persistent "events.subscribe" query from the sidebar.
  CefRefPtr<Callback> events_callback_;
  int64_t events_query_id_ = 0;
  // Persistent "events.subscribe" queries from internal pages, by tab id.
  struct PageSubscription {
    CefRefPtr<Callback> callback;
    int64_t query_id = 0;
  };
  std::map<int, PageSubscription> page_subscriptions_;

  IMPLEMENT_REFCOUNTING(VeyraWindow);
};

}  // namespace veyra
