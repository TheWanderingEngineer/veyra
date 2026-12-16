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
// Tab order, pinned tabs and groups live in a tabs::TabStripModel; the
// operations on them, favicons, mute, lazy restore and moving tabs to a new
// window are in app/core/veyra_window_tabs.cc; sleeping tabs (MEM-001..004)
// in app/core/veyra_window_memory.cc.
//
// Window chrome (Veyra's own title strip and caption buttons, placement,
// the resizable/collapsible tab panel) is in app/core/veyra_window_frame.cc.
//
// Covers: WIN-001, WIN-002, WIN-004, TAB-001, VT-001, VT-002, OMN-001, ARC-003,
// ARC-005, SEC-006, SEC-009

#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "app/core/extension_registry.h"
#include "app/core/find_in_page.h"
#include "app/core/link_open_rules.h"
#include "app/core/notice_bar.h"
#include "app/core/page_basics.h"
#include "app/core/tabs/tab_audio.h"
#include "app/core/tabs/tab_sleep.h"
#include "app/core/tabs/tab_strip_model.h"
#include "app/core/tabs/ghost_tabs.h"
#include "app/core/tabs/smart_title.h"
#include "app/core/tabs/split_pairs.h"
#include "app/core/tabs/tab_undo.h"
#include "app/core/window_layout.h"
#include "app/features/feature.h"
#include "app/platform/split_host.h"
#include "app/features/menubar/core/menu_model.h"
#include "app/features/spaces/core/space_list.h"
#include "app/features/spaces/core/tab_tidy.h"
#include "app/platform/tab_host.h"
#include "app/platform/window_frame.h"
#include "app/services/commands/command_registry.h"
#include "include/cef_client.h"
#include "include/cef_context_menu_handler.h"
#include "include/cef_dialog_handler.h"
#include "include/cef_frame_handler.h"
#include "include/cef_drag_handler.h"
#include "include/cef_find_handler.h"
#include "include/cef_focus_handler.h"
#include "include/cef_jsdialog_handler.h"
#include "include/views/cef_browser_view.h"
#include "include/views/cef_label_button.h"
#include "include/views/cef_panel.h"
#include "include/views/cef_window.h"
#include "include/wrapper/cef_message_router.h"
#include "veyra_build_config.h"

namespace veyra {

class BookmarksBarView;
class BrowserProfile;
class ExtensionAgent;
class FindBar;
class LinkPreview;  // app/core/link_preview.h (WS-001)
namespace platform {
struct CapturedPixels;  // app/platform/thumbnail.h
}
struct WheelTarget;  // app/core/veyra_window_wheel.cc

class VeyraWindow : public CefWindowDelegate,
                    public CefClient,
                    public CefDisplayHandler,
                    public CefLifeSpanHandler,
                    public CefLoadHandler,
                    public CefKeyboardHandler,
                    public CefRequestHandler,
                    public CefPermissionHandler,
                    public CefDownloadHandler,
                    public CefDragHandler,
                    public CefContextMenuHandler,
                    public CefJSDialogHandler,
                    public CefDialogHandler,
                    public CefFrameHandler,
                    public CefFindHandler,
                    public CefFocusHandler,
                    public CefMessageRouterBrowserSide::Handler,
                    public platform::WindowFrameDelegate {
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
  // A window with these tabs, pinned state and groups (session restore,
  // reopened closed windows). Only the active tab's browser is created; the
  // others are placeholders that load when first activated (MEM-006).
  // Returns its window id. |moved_from_window|: tabs moved here from that
  // window (TAB-002 without reparenting; an undo moves them back).
  static int CreateRestored(const RestoredWindow& window, bool is_private,
                            int64_t profile_id, int moved_from_window = 0,
                            bool in_background = false);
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
  // Runs a command (registry id, e.g. "tab.new") in the most recently
  // active window; false if there is none or the command did nothing. For
  // the macOS menu bar (main_mac.mm).
  static bool RunCommandInActiveWindow(const std::string& id);
  static bool HasActiveWindow();
  // The most recently active window of any profile (universal clipboard,
  // SYNC-019: copies made in a private window are never shared): whether it
  // is private and its profile's data directory (FeatureHost::DataDir()).
  // False if there is none.
  static bool ActiveWindowInfo(bool* is_private, std::string* data_dir);
  // Opens URLs that came from outside Veyra (its command line, a link from
  // another app, a second launch; app/features/defaultbrowser/
  // launch_handler.cc) for |profile_id|: as tabs of the profile's most
  // recently active normal window (a private window of it if |is_private|),
  // the first one active and the window brought to the front; in a new
  // window if it has none, if |new_window| or if |urls| is empty. The URLs
  // must be validated already (launch::ParseLaunch).
  static void OpenExternalUrls(const std::vector<std::string>& urls,
                               int64_t profile_id, bool is_private,
                               bool new_window);
  // True for the in-memory context of private windows (or any off-the-record
  // context): non-global with an empty cache path.
  static bool IsPrivateContext(CefRefPtr<CefRequestContext> context);
  // App-wide notices (SES-005: the GPU process keeps crashing): shown in the
  // notice bar of the most recently active window of any profile, private
  // windows included (copies in other windows are dropped). False if no
  // window can show it.
  static bool ShowAppNotice(const Notice& notice);
  static void HideAppNotice(const std::string& id);
  // ---- Task manager (MEM-007), macOS menu bar (UI-051) and trackpad swipe (OSM-002):
  // app/core/veyra_window_macnative.cc. UI thread.
  // Every live page browser of every window: tabs with a browser (asleep ones have none) and sidebars.
  struct PageBrowser {
    CefRefPtr<CefBrowser> browser;
    bool is_tab = false;  // else the window's sidebar
    int tab_id = 0;
    int window_id = 0;
    bool is_private = false;
    bool active = false;  // the active tab of its window
    bool can_go_back = false;
    bool can_go_forward = false;
    std::string title;
    std::string url;
    std::string favicon;
  };
  static std::vector<PageBrowser> PageBrowsers();
  // Brings tab |tab_id| of any window to the front (its window too). False if unknown.
  static bool ActivateTabAnywhere(int tab_id);
  // The most recently active window: its state for the menu bar, and its tabs (id, title, active) for the Window
  // menu. False (state "no window") if none is open.
  struct MenuTab {
    int id = 0;
    std::string title;
    std::string url;
    bool active = false;
  };
  static bool MenuBarState(menubar::State* state, std::vector<MenuTab>* tabs);
  // A feature's bridge command (bookmarks.tree, history.search, session.recentlyClosed, ...) as the sidebar of the
  // most recently active window sends it; |done|(ok, JSON reply) later on the UI thread. False if no window or no
  // feature has the command.
  static bool CallFeatureInActiveWindow(const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                                        std::function<void(bool ok, const std::string& json)> done);
  // Opens |url| (any URL Veyra itself chose: a bookmark, a history entry) in the most recently active window: a new
  // foreground tab or the active tab. False if there is no window.
  static bool OpenInActiveWindow(const std::string& url, bool new_tab);
  // Commands nav.home and page.saveAs (veyra_window_commands.cc).
  bool GoHome();
  bool SavePageAs();

  // CefWindowDelegate
  void OnWindowCreated(CefRefPtr<CefWindow> window) override;
  void OnWindowDestroyed(CefRefPtr<CefWindow> window) override;
  bool CanClose(CefRefPtr<CefWindow> window) override;
  void OnWindowActivationChanged(CefRefPtr<CefWindow> window,
                                 bool active) override;
  CefRect GetInitialBounds(CefRefPtr<CefWindow> window) override;
  cef_runtime_style_t GetWindowRuntimeStyle() override;
  // Window chrome (app/core/veyra_window_frame.cc): the title area (WIN-002;
  // frameless with traffic lights on macOS only), the initial placement and
  // its tracking (WIN-004).
  bool IsFrameless(CefRefPtr<CefWindow> window) override;
  bool WithStandardWindowButtons(CefRefPtr<CefWindow> window) override;
  bool GetTitlebarHeight(CefRefPtr<CefWindow> window,
                         float* titlebar_height) override;
  cef_show_state_t GetInitialShowState(CefRefPtr<CefWindow> window) override;
  void OnWindowBoundsChanged(CefRefPtr<CefWindow> window,
                             const CefRect& new_bounds) override;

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
  // The sidebar's -webkit-app-region: drag areas (WIN-002).
  CefRefPtr<CefDragHandler> GetDragHandler() override { return this; }
  CefRefPtr<CefFrameHandler> GetFrameHandler() override { return this; }
  // Find in page on Alloy-style tabs (app/core/veyra_window_find.cc).
  CefRefPtr<CefFindHandler> GetFindHandler() override { return this; }
  // SAFE-004: which browser of the window last got the focus (a tab's page or
  // the sidebar), for the clipboard command warning (app/features/clipguard).
  CefRefPtr<CefFocusHandler> GetFocusHandler() override { return this; }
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
  // Perf runs' "VEYRAPERF" lines and, in test builds, the self-tests' lines
  // (OnTestConsoleMessage); everything else keeps Chromium's default handling.
  bool OnConsoleMessage(CefRefPtr<CefBrowser> browser,
                        cef_log_severity_t level,
                        const CefString& message,
                        const CefString& source,
                        int line) override;
  // TAB-004: downloads the page's favicon (app/core/veyra_window_tabs.cc).
  void OnFaviconURLChange(CefRefPtr<CefBrowser> browser,
                          const std::vector<CefString>& icon_urls) override;
  // WIN-005: a tab's page entered or left HTML element full screen
  // (Element.requestFullscreen, a video player's button). The window goes
  // borderless full screen on its monitor with the sidebar, title strip,
  // bookmarks bar and notice bar hidden, the page filling it; leaving
  // restores what was there (app/core/veyra_window_commands.cc).
  void OnFullscreenModeChange(CefRefPtr<CefBrowser> browser, bool fullscreen) override;

  // CefFocusHandler (app/core/veyra_window_notices.cc). Only OnGotFocus:
  // OnSetFocus / OnTakeFocus keep CEF's default behaviour. Sent for Alloy-
  // and Chrome-style browsers alike (CefBrowserContentsDelegate::
  // OnWebContentsFocused): the page that was clicked or typed into last.
  void OnGotFocus(CefRefPtr<CefBrowser> browser) override;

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
  // OnBeforeBrowse's decision (true = cancel the navigation), before the bridge queries of the frame are ended.
  bool BeforeBrowseCancels(CefRefPtr<CefBrowser> browser,
                           CefRefPtr<CefFrame> frame,
                           CefRefPtr<CefRequest> request,
                           bool user_gesture,
                           bool is_redirect);
  void OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser,
                                 TerminationStatus status,
                                 int error_code,
                                 const CefString& error_string) override;
  // SES-006 (app/core/veyra_window_notices.cc): a tab's page stopped
  // responding (Chromium's hang monitor, 15 s without handling input): the
  // notice bar offers Wait / Close page for that tab instead of Chrome's
  // modal dialog.
  bool OnRenderProcessUnresponsive(
      CefRefPtr<CefBrowser> browser,
      CefRefPtr<CefUnresponsiveProcessCallback> callback) override;
  void OnRenderProcessResponsive(CefRefPtr<CefBrowser> browser) override;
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

  // CefDragHandler: drag areas of the sidebar document only.
  void OnDraggableRegionsChanged(
      CefRefPtr<CefBrowser> browser,
      CefRefPtr<CefFrame> frame,
      const std::vector<CefDraggableRegion>& regions) override;

  // ---- Page basics (CTX-001, CTX-002, DND-001, DND-002, UI-032, UI-030;
  // app/core/veyra_window_page.cc, CEF-free rules in app/core/page_basics.h).
  //
  // Context menus: Chromium's own menu (Chrome style) with the items that
  // would misroute or reach Google replaced by Veyra's (open link in a new
  // window / private window / another profile, search the selection with
  // the profile's engine).
  CefRefPtr<CefContextMenuHandler> GetContextMenuHandler() override {
    return this;
  }
  void OnBeforeContextMenu(CefRefPtr<CefBrowser> browser,
                           CefRefPtr<CefFrame> frame,
                           CefRefPtr<CefContextMenuParams> params,
                           CefRefPtr<CefMenuModel> model) override;
  bool RunContextMenu(CefRefPtr<CefBrowser> browser,
                      CefRefPtr<CefFrame> frame,
                      CefRefPtr<CefContextMenuParams> params,
                      CefRefPtr<CefMenuModel> model,
                      CefRefPtr<CefRunContextMenuCallback> callback) override;
  bool OnContextMenuCommand(CefRefPtr<CefBrowser> browser,
                            CefRefPtr<CefFrame> frame,
                            CefRefPtr<CefContextMenuParams> params,
                            int command_id,
                            EventFlags event_flags) override;
  // Quick Wheel (UI-060, app/core/veyra_window_wheel.cc): from RunContextMenu,
  // opens the wheel instead of the menu when the right button was held
  // (true: the menu must not show). EnsureWheelInput starts the hold
  // detection (Windows; once per process).
  bool MaybeOpenWheel(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                      CefRefPtr<CefContextMenuParams> params);
  static void EnsureWheelInput();
  // Builds the ring for |target| (its tab_id / browser_id set) and opens it at (x, y) (screen DIPs); |fingers|:
  // opened by two fingers resting on the Mac trackpad. False if it cannot open (too few actions, not ready).
  bool OpenWheelFor(const std::shared_ptr<WheelTarget>& target, CefRefPtr<CefBrowser> browser, double x, double y,
                    bool fingers);
  // macOS trackpad (wheel_platform.h FingerHooks::open): looks up what is under (x, y) on tab |tab_id|'s page,
  // then opens the wheel and answers wheel::input::FingersOpened(gesture, ...).
  void OpenWheelByFingers(int gesture, int tab_id, double x, double y);
  bool WheelActionAvailable(const std::string& id, const WheelTarget& target,
                            CefRefPtr<CefBrowser> browser);
  void RunWheelAction(const std::string& id, const WheelTarget& target);
#if VEYRA_TEST_HOOKS
  bool HandleWheelTestCommand(const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                              CefRefPtr<Callback> callback);
  // --veyra-wheel-test: a normal menu is counted and cancelled (true) instead of shown.
  static bool WheelTestRecordsMenus();
#endif
  // CefRequestHandler: links opened in a special way (middle click, Shift+
  // click, Chromium's "Open link in ..." items) go to the right kind of
  // Veyra window instead of a Chrome window.
  bool OnOpenURLFromTab(CefRefPtr<CefBrowser> browser,
                        CefRefPtr<CefFrame> frame,
                        const CefString& target_url,
                        CefRequestHandler::WindowOpenDisposition target_disposition,
                        bool user_gesture) override;
  // JavaScript dialogs: Chromium's tab-modal dialogs, plus "block dialogs
  // from this page" (UI-032).
  CefRefPtr<CefJSDialogHandler> GetJSDialogHandler() override { return this; }
  bool OnJSDialog(CefRefPtr<CefBrowser> browser,
                  const CefString& origin_url,
                  JSDialogType dialog_type,
                  const CefString& message_text,
                  const CefString& default_prompt_text,
                  CefRefPtr<CefJSDialogCallback> callback,
                  bool& suppress_message) override;
  bool OnBeforeUnloadDialog(CefRefPtr<CefBrowser> browser,
                            const CefString& message_text,
                            bool is_reload,
                            CefRefPtr<CefJSDialogCallback> callback) override;
  void OnDialogClosed(CefRefPtr<CefBrowser> browser) override;
  // File chooser dialogs: Chromium's own, except in --veyra-basics-test,
  // which records and cancels them (no native dialog during tests).
  CefRefPtr<CefDialogHandler> GetDialogHandler() override;
  bool OnFileDialog(CefRefPtr<CefBrowser> browser,
                    FileDialogMode mode,
                    const CefString& title,
                    const CefString& default_file_path,
                    const std::vector<CefString>& accept_filters,
                    const std::vector<CefString>& accept_extensions,
                    const std::vector<CefString>& accept_descriptions,
                    CefRefPtr<CefFileDialogCallback> callback) override;
  // CefFrameHandler: a frame lost its renderer (removed, navigated to
  // another process, back/forward cache): its audio report goes (TAB-005).
  void OnFrameDetached(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame) override;
  // CefDragHandler: a drag entering the sidebar (DND-001, sidebar drops).
  bool OnDragEnter(CefRefPtr<CefBrowser> browser,
                   CefRefPtr<CefDragData> drag_data,
                   CefDragHandler::DragOperationsMask mask) override;
  // CTX-002: Veyra's Chromium prefs for page features of a profile's
  // request context (Google's spelling service stays off). Called for
  // every profile context once it is initialized.
  static void ApplyPageDefaults(CefRefPtr<CefRequestContext> context);
  // UI-032: "Block dialogs from this page" for the active tab, or allow
  // them again (command page.toggleDialogs). False without a page.
  bool ToggleDialogBlockForActiveTab();
  bool AreDialogsBlocked(int tab_id) const;
  // --veyra-basics-test=<fixture base url>: context menus, link routing,
  // spell check, dialogs, notifications, file drop and tab overflow end to
  // end ("BASICSTEST" lines; exit code 0 only on pass;
  // app/core/basics_selftest.cc).
  void RunBasicsTestStep(int step);

  // platform::WindowFrameDelegate (WIN-002, WIN-003)
  window::FrameHit FrameHitTest(const CefPoint& client_px) override;
  void OnCaptionButtonsChanged(window::FrameHit hovered,
                               window::FrameHit pressed) override;
  void OnCaptionButtonClicked(window::FrameHit button) override;
  bool OnClientMouseUp(int button, const CefPoint& client_px) override;
  void OnOutsidePress() override;
  bool IsSidebarPress(CefWindowHandle target, const CefPoint& client_px) override;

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
  // VT-002: the sidebar view's width in DIP (the rail while collapsed and
  // not peeking).
  int SidebarLayoutWidth() const;
  // Paints the title strip and caption buttons again (after a theme change
  // reset their colors).
  void RepaintChrome();
  // --veyra-window-test=<phase>: title area hit testing, caption buttons,
  // placement across restarts, tab panel resize/collapse ("WINDOWTEST"
  // lines; exit code 0 only on pass). app/core/window_selftest.cc.
  void RunWindowTestStep(int step);
  // --veyra-fullscreen-test: page (element) full screen in and out by the
  // page, Esc, F11, another tab, in a maximized and a private window, and
  // minimize/restore keeping the page's size ("FSTEST" lines; exit code 0
  // only on pass). app/core/fullscreen_selftest.cc.
  void RunFullscreenTestStep(int step);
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
  // --veyra-tabs-test=setup|restore|pinned|demo: pinned tabs, groups,
  // reorder, close others, move to new window, restore and lazy restore
  // across restarts ("TABSTEST" lines; exit code 0 only on pass).
  // tests/tabs/tabs_e2e.ps1 runs the phases (app/core/tabs_selftest.cc).
  void RunTabsTestStep(int step);
  // --veyra-reliability-test: integrity check, backups and rotation, disk
  // full, hung page (Wait / Close page), crashed page, GPU process crash,
  // local crash dump ("RELTEST" lines; exit code 0 only on pass).
  // app/core/reliability_selftest.cc, tests/reliability/reliability_e2e.ps1.
  void RunReliabilityTestStep(int step);

  // -------------------------------------------------------------------------
  // Tab strip operations (TAB-001, TAB-005, TAB-006, PIN-001, GRP-001..005,
  // TAB-002), for the sidebar bridge and for keyboard shortcuts / the command
  // palette. |id| is a tab id and |group_id| a group id of this window;
  // unknown ids do nothing (false / 0). Each one updates the sidebar and the
  // features (Feature::OnTabStripChanged). app/core/veyra_window_tabs.cc.
  int active_tab_id() const { return active_tab_id_; }
  // This window's open tabs in order (pinned first), hidden ones included.
  std::vector<int> TabIdsInOrder() const;
  bool IsTabPinned(int id) const;
  bool IsTabMuted(int id) const;
  // TAB-005: the speaker is shown (audible media, or within the hold after it).
  bool IsTabAudible(int id) const;
  // A report of the tab audio watch (app/core/veyra_window_audio.cc) for a
  // frame of |browser| (no value: the frame is gone or loads a new
  // document), applied in whichever window holds that tab now (TAB-002).
  static void OnAudioReport(CefRefPtr<CefBrowser> browser, const std::string& frame_id,
                            std::optional<bool> audible);
  bool PinTab(int id, bool pinned);
  bool MuteTab(int id, bool muted);
  // TAB-014: gives the tab a name shown instead of its page title (sidebar,
  // window title, palette, recently closed, session). |name| is sanitized
  // (tabs::SanitizeTabName); empty resets to the page title. Kept across
  // navigation, sleep, pin/group changes and moves to another window.
  bool RenameTab(int id, const std::string& name);
  bool ReloadTab(int id);
  // The new tab's id, or 0.
  int DuplicateTab(int id);
  int NewTabBelow(int id);
  // To final position |index| (pinned tabs included) as a member of
  // |group_id| (0: none); |pinned| pins/unpins first. Pinned tabs stay
  // among pinned tabs, others after them; groups are never split.
  bool MoveTab(int id, int index, int group_id,
               std::optional<bool> pinned = std::nullopt);
  // One step up (-1) or down (+1), entering/leaving groups at their edges.
  bool MoveTabBy(int id, int delta);
  // Number of tabs closed. Pinned tabs are never closed by these (PIN-001).
  int CloseOtherTabs(int id);
  int CloseTabsBelow(int id);
  int CloseDuplicateTabs(int id);
  // Moves the tabs (in strip order, with their groups) into a new window of
  // the same kind, keeping page state (no reload) where the platform can
  // reparent tab windows (Windows); elsewhere they are reopened by URL.
  // At least one tab must stay in this window.
  bool MoveTabsToNewWindow(const std::vector<int>& ids);
  // A new group from |ids| (empty title allowed; empty/unknown color: the
  // next unused palette color). Returns the group id, or 0.
  int CreateGroup(const std::vector<int>& ids, const std::string& title = {},
                  const std::string& color = {});
  bool AddTabsToGroup(int group_id, const std::vector<int>& ids);
  bool RemoveTabsFromGroup(const std::vector<int>& ids);
  // Collapsing a group that holds the active tab activates the nearest tab
  // outside it first (a new tab page if there is none, like Chrome).
  // Activating a hidden tab (tab search, Ctrl+Tab) expands its group.
  bool UpdateGroup(int group_id, std::optional<std::string> title,
                   std::optional<std::string> color, std::optional<bool> collapsed);
  bool UngroupTabs(int group_id);
  bool CloseGroup(int group_id);
  bool MoveGroup(int group_id, int index);
  int NewTabInGroup(int group_id);
  bool MoveGroupToNewWindow(int group_id);

  // ---- Mirrored tab groups (app/core/veyra_window_mirror.cc, for the
  // FeatureHost of app/features/sharedgroups). Nothing here activates a tab
  // or takes the focus; new tabs are sleeping placeholders (MEM-006).
  bool SetGroupMirrorId(int group_id, const std::string& mirror_id);
  bool SetTabMirrorId(int tab_id, const std::string& mirror_id);
  // A new group at the end of the strip. Returns its id (0: failed).
  int OpenMirrorGroup(const TabGroupInfo& group, const std::vector<RestoredTab>& tabs);
  // A placeholder in |group_id| at |index| among its tabs. Returns its id.
  int OpenMirrorTab(int group_id, int index, const RestoredTab& tab);
  // Moves a tab of this window to |group_id| (this window) at |index| among
  // the group's tabs.
  bool MoveTabIntoGroup(int tab_id, int group_id, int index);
  // A sleeping tab's placeholder now stands for |tab|. False if it is awake.
  bool RetargetSleepingTab(int tab_id, const RestoredTab& tab);
  // Closes a tab; the window's last tab gets a new tab page first.
  void CloseTabKeepWindow(int tab_id);
  // Pinned tabs in sync (SYNC-050, app/features/pinsync): a pinned sleeping
  // placeholder at |index| among this window's pinned tabs (clamped).
  // Returns its id (0: failed).
  int OpenPinnedMirrorTab(int index, const RestoredTab& tab);
  // Moves a pinned tab to |index| among this window's pinned tabs.
  bool MovePinnedMirrorTab(int tab_id, int index);

  // ---- Sleeping tabs (MEM-001..MEM-004, app/core/veyra_window_memory.cc).
  //
  // Puts background tab |id| to sleep: after a page check (audible media,
  // edited form fields, beforeunload handlers, scroll position) its browser
  // closes and the tab stays as a dimmed placeholder with its title, favicon
  // and URL, which loads again when activated (the MEM-006 mechanism); http(s)
  // pages get their scroll position back. |manual_single|: the user asked
  // for exactly this tab (media playback does not stop it). |done| (may be
  // null) gets the outcome, possibly later (the page check is asynchronous).
  using SleepDone = std::function<void(tabs::SleepOutcome)>;
  void SleepTab(int id, bool manual_single, SleepDone done = nullptr);
  // "Sleep tab" (tab menu, tab.sleep): an active tab hands the focus to its
  // neighbour first. False if there is nothing to put to sleep.
  bool SleepTabCommand(int id);
  // "Rename tab" (TAB-014, the palette's tab.rename): shows the tab panel if
  // it is hidden, gives it the keys and asks the sidebar to open tab |id|'s
  // name field ("tabs.rename" event). False without such a tab or sidebar.
  bool RenameTabCommand(int id);
  // "Sleep other tabs": every other tab of this window except pinned tabs
  // and never-sleep sites (activates |id| first). Number of tabs asked.
  int SleepOtherTabs(int id);
  bool IsTabSleeping(int id) const;
  // MEM-009: "Never sleep this tab" (tab menu, tabs.keepAwake): the memory
  // saver, memory pressure and "Sleep other tabs" leave it awake (an explicit
  // "Sleep tab" on it still works). Saved in the session. False if no tab.
  bool SetTabKeepAwake(int id, bool keep);
  // --veyra-memory-test[=<base url>]: sleeping tabs end to end
  // ("MEMTEST" lines; exit code 0 only on pass; app/core/memory_selftest.cc).
  void RunMemoryTestStep(int step);
  // CefDisplayHandler: camera / microphone / screen capture keep a tab awake.
  void OnMediaAccessChange(CefRefPtr<CefBrowser> browser,
                           bool has_video_access,
                           bool has_audio_access) override;

  // ---- Commands, shortcuts and the command palette (ARC-006, KEY-001,
  // KEY-003, TAB-009, WIN-005; app/core/veyra_window_commands.cc).
  //
  // CefKeyboardHandler::OnKeyEvent: shortcuts the page may handle first
  // (CommandSpec::page_first) arrive here when the page did not.
  bool OnKeyEvent(CefRefPtr<CefBrowser> browser,
                  const CefKeyEvent& event,
                  CefEventHandle os_event) override;
  // CefWindowDelegate::OnKeyEvent(window, event) has the same name; keep it
  // visible (not overridden: keys are handled per browser) so clang's
  // -Woverloaded-virtual does not flag the override above as hiding it.
  using CefWindowDelegate::OnKeyEvent;
  // CefWindowDelegate: keeps the layout right after entering/leaving full
  // screen by other means than F11.
  void OnWindowFullscreenTransition(CefRefPtr<CefWindow> window,
                                    bool is_completed) override;
  // A bridge call from the command palette opened by window |window_id|
  // (app/core/palette_window.h, docs/bridge/palette.md).
  // The live window with this id (null if closed).
  static VeyraWindow* FromId(int window_id);
  // The Views window (null before it exists and once it is gone).
  CefRefPtr<CefWindow> cef_window() const { return window_; }
  // ---- Screenshot tool (PG-007, app/features/screenshot; body in app/core/veyra_window_screenshot.cc): the page of
  // tab |tab_id| (0: the active tab) if it is shown: its browser, the page area in screen DIPs, and whether the
  // window is private. False for a sleeping, hidden or unknown tab, or while the window closes.
  bool ScreenshotTarget(int tab_id, CefRefPtr<CefBrowser>* browser, CefRect* area_screen, bool* is_private);
  static void HandlePaletteQuery(int window_id, const std::string& cmd,
                                 CefRefPtr<CefDictionaryValue> args,
                                 CefRefPtr<Callback> callback);
  // Runs a registered command (window or feature) in this window. False if
  // |id| is unknown or the command did nothing (e.g. no tab to act on).
  bool RunCommand(std::string_view id);
  // --veyra-palette-test: palette, tab search and shortcut routing check
  // ("PALETTETEST" lines; exit code 0 only on pass).
  void RunPaletteTestStep(int step);
  // --veyra-bookmarksbar-test=<phase>: the bookmarks bar (app/core/
  // bookmarks_bar_selftest.cc).
  void RunBookmarksBarTestStep(int step);
  // --veyra-sidebarnav-test=setup|verify: sidebar menus closing on outside
  // presses, Back / Forward history menus, recently-closed removal
  // (app/core/sidebarnav_selftest.cc; "NAVTEST" lines, also from the
  // sidebar's console: OnSidebarNavConsole).
  void RunSidebarNavTestStep(int step);
  bool OnSidebarNavConsole(CefRefPtr<CefBrowser> browser, const std::string& text);
  bool sidebarnav_test_ = false;
  bool nav_test_deactivating_ = false;
  // --veyra-mac-input-test (macOS): clicks and typing through AppKit's own
  // event routing (app/core/mac_input_selftest.cc; "MACINPUTTEST" lines).
  void RunMacInputTestStep(int step);
  // --veyra-lasttab-test=close|restore|keeprunning: closing the last tab
  // closes the window, the last window quits (macOS: unless kept running),
  // session restore and recently closed afterwards
  // (app/core/lasttab_selftest.cc; "LASTTABTEST" lines).
  void RunLastTabTestStep(int step);
  // --veyra-popupclose-test[=unguarded] (Windows): closing a tab while its
  // page's <datalist> / autofill popup is shown or fading out does not crash
  // (app/core/popupclose_selftest.cc; "POPUPCLOSETEST" lines).
  void RunPopupCloseTestStep(int step);
  // --veyra-linkopen-test: what a plain link click does (TAB-015,
  // app/core/linkopen_selftest.cc; "LINKTEST" lines).
  void RunLinkOpenTestStep(int step);
  // TAB-015 (app/core/veyra_window_links.cc): a link navigation that waits
  // for the page's click report gets |chain| plus a handler that holds its
  // request (IO thread; null for every other request), and the decision
  // about the held request (UI thread).
  static CefRefPtr<CefResourceRequestHandler> TakeLinkCheck(CefRefPtr<CefBrowser> browser,
                                                            CefRefPtr<CefRequest> request,
                                                            CefRefPtr<CefResourceRequestHandler> chain);
  static void ResolveLinkCheck(int tab_id, std::string url, CefRefPtr<CefCallback> callback,
                               int64_t started_ms);
  // --veyra-extpopup-test: extension popup size, place, look and dismissal
  // (app/core/extension_popup_selftest.cc).
  void RunExtPopupTestStep(int step);
  // --veyra-perf-test=newtab|switch|restore-setup (app/core/perf_selftest.cc):
  // PERF-003/004/005 latency measurements ("PERFTEST" lines).
  void RunPerfTestStep(int step);
  // --veyra-omnibox-test / --veyra-omnibox-demo (app/core/omnibox_selftest.cc):
  // keywords, keyword mode, remote suggestions and their privacy rules
  // ("OMNIBOXTEST" lines; exit code 0 only on pass).
  void StartOmniboxTestIfRequested();
  void RunOmniboxTestStep(int step);
  // Test builds: console lines of the omnibox, bookmarks bar and sidebar
  // menus tests (app/core/omnibox_selftest.cc).
  void OnTestConsoleMessage(CefRefPtr<CefBrowser> browser, const std::string& text);

  // ---- Find in page on Alloy-style tabs (PG-002, macOS; app/core/
  // veyra_window_find.cc, the bar: app/core/find_bar.h, the rules: app/core/
  // find_in_page.h). Chrome-style tabs keep Chromium's own find bar.
  //
  // CefFindHandler: results of a tab's search (count, active match).
  void OnFindResult(CefRefPtr<CefBrowser> browser,
                    int identifier,
                    int count,
                    const CefRect& selection_rect,
                    int active_match_ordinal,
                    bool final_update) override;
  // A command from the bar's page (docs/bridge/findbar.md): "" if done, else
  // the error.
  std::string OnFindBarCommand(const std::string& cmd, CefRefPtr<CefDictionaryValue> args);
  // A key typed into the bar that its page does not use: the window's
  // shortcuts, as from a tab (OnPreKeyEvent with |pre|, else OnKeyEvent).
  bool OnFindBarKey(const CefKeyEvent& event, bool pre, bool* is_keyboard_shortcut);
  // Esc, the close button: the active tab's bar closes, its search stops
  // (the active match stays selected, like Chrome) and, with |focus_page|,
  // the keys go back to the page.
  void CloseFindBar(bool focus_page);
  // The bar's browser is gone.
  void OnFindBarClosed();
  // The hidden extension management page (extension_agent.h) is gone.
  void OnExtensionAgentClosed();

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
  // KEY-002 / OMN-011 (app/core/veyra_window_shortcuts.cc): custom shortcuts
  // (Settings > Keyboard shortcuts: shortcuts.*), the shortcut recorder, the
  // address bar's commands (commands.list / openSettings) and page actions.
  bool HandleShortcutsBridge(const std::string& cmd, CefRefPtr<CefDictionaryValue> args, int tab_id,
                             CefRefPtr<Callback> callback);
  bool HandleCommandListBridge(const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                               CefRefPtr<Callback> callback);
  CefRefPtr<CefDictionaryValue> CommandListData();
  CefRefPtr<CefDictionaryValue> ShortcutCheckData(const std::string& id, const commands::Chord& chord);
  // True when the key belongs to an open shortcut recorder (OnPreKeyEvent).
  bool RecordShortcutKey(CefRefPtr<CefBrowser> browser, const CefKeyEvent& event);
  void EndShortcutRecording(const std::string& reply);
  // The profile's shortcuts changed (pref observer): rebuilt at next use.
  void OnShortcutsChanged();
  // ApplyActivation: the active window publishes its shortcuts (menu bar);
  // a window losing the focus ends its recorder.
  void OnShortcutsActivation(bool active);
  void PublishShortcuts();
  commands::CustomShortcuts CustomShortcutsNow();
  bool CopyPageLink(bool clean);
  bool OpenPageInPrivateWindow();
  bool ClearActiveSiteData();
  struct ShortcutRecorder {
    CefRefPtr<Callback> callback;
    int tab_id = 0;
    std::string command_id;
    uint64_t generation = 0;
  };
  ShortcutRecorder shortcut_recorder_;
  uint64_t shortcut_record_generation_ = 0;
  bool shortcuts_dirty_ = false;
  void OpenPalette(int mode);  // PaletteWindow::Mode as int.
  bool SelectTab(int index);   // 0-based among open tabs; -1 = last.
  bool SelectAdjacentTab(int delta);
  void SetSidebarVisible(bool visible);
  void ToggleFullscreen();
  // Page full screen (OnFullscreenModeChange). Chrome-style tabs are native
  // child windows, and Chromium takes a tab's own window "full screen" as
  // if it were a top-level window: it moves it to the monitor's screen
  // rectangle and, when leaving, back to the screen rectangle it had, both
  // read as coordinates inside the tab container (the page ended up cut off
  // and shifted right). The window therefore goes full screen itself and
  // puts the tab window back in place after every change.
  void EnterPageFullscreen(int tab_id);
  // Asks the page to leave full screen (Esc, F11, another tab activated,
  // the address field focused) and restores the window. No-op if no page
  // is in full screen.
  void ExitPageFullscreen();
  // The window part: full screen off again (unless F11 had it on), the
  // sidebar, strip and bars back as they were.
  void RestoreFromPageFullscreen();
  // Container bounds and tab windows' position, size and visibility again,
  // now and once more after Chromium has finished its own changes.
  void RelayoutTabWindowsSoon();
  int page_fullscreen_tab_ = 0;  // Tab whose page is in full screen (0: none).
  // The page's full screen put the window into full screen (it was not
  // already, by F11 / Ctrl+Cmd+F or the system's green button): only then
  // does leaving the page's full screen take the window out of it again.
  bool page_fullscreen_set_window_ = false;
  int refocus_page_tab_ = 0;     // Just left it: the keys go back to its page.
  // ---- Window chrome (WIN-002/003/004, VT-002, OSW-001;
  // app/core/veyra_window_frame.cc).
  void BuildChromeLayout();  // Sidebar | (title strip / tab area).
  void InstallFrame();       // Platform title area (needs the HWND).
  // After a width / collapse / peek change: relayout, tabs, sidebar event.
  void ApplySidebarLayout();
  // The strip hides in full screen (with the sidebar).
  void ApplyStripVisibility();
  // macOS: the strip keeps room at its left for the traffic lights while
  // the sidebar is narrower than they need (the rail, or hidden).
  void UpdateStripLead();
  void SetStripTitle(const std::string& title);
  void UpdateChromeColors();  // Strip, caption buttons, DWM dark mode.
  // Client-relative geometry: DIP for hit testing, pixels for native
  // child windows (PLT-007: never through screen-wide DIP conversions).
  window::FrameGeometry FrameGeometryDip();
  float DeviceScale() const;
  CefRect ClientRectPx(CefRefPtr<CefView> view) const;
  void SetSidebarWidth(int width, bool persist);
  void SetSidebarCollapsed(bool collapsed);
  // |over_page|: the panel opens over the page (the page keeps its place and
  // size, its left part covered) instead of the page moving over like for an
  // expanded panel. Only menus opened from the rail use it (popup_peek_):
  // hover and the address field lay the page out next to the panel, so the
  // page, the title strip and the panel always agree (owner report 0.2.9:
  // YouTube looked cut under a hover-opened panel while the strip moved).
  void SetSidebarPeek(bool peek, bool over_page = false);
  void SetExpandOnHover(bool enabled);
  void PushLayout();  // "layout" event (ui/BRIDGE.md 4.4).
  // sidebar.* / frame.colors (ui/BRIDGE.md 3.2). True if |cmd| is one.
  bool HandleFrameCommand(const std::string& cmd,
                          CefRefPtr<CefDictionaryValue> args,
                          CefRefPtr<Callback> callback);
  // Sidebar menus close on any outside press (UI-050 and every popover):
  // the sidebar reports whether a menu or popover is open (sidebar.popup);
  // while one is, a press outside the sidebar (platform hook), the window
  // losing activation or moving, or Esc in the page sends "sidebar.dismiss"
  // once.
  void SetSidebarPopupOpen(bool open);
  void DismissSidebarPopups(const char* reason);
  bool sidebar_popup_open_ = false;
  // VT-002: the icon rail has no room for a menu (52 DIP). A menu opened
  // from it opens the panel over the page (peek) while any is open; the
  // rail comes back shortly after the last one closes (a menu replaced by
  // another, e.g. the main menu by the synced tabs sheet, does not flap).
  // A peek the sidebar asks to close while a menu is open waits for it too.
  bool popup_peek_ = false;
  int popup_seq_ = 0;  // Cancels a pending rail return.
  int sidebar_dismissals_ = 0;            // Tests.
  std::string last_dismiss_reason_;       // Tests.
  // The open peek covers the page (SetSidebarPeek over_page); fixed while it
  // stays open, so the page never changes between two layouts of one peek.
  bool peek_over_page_ = false;
  // While the collapsed panel peeks over the page: how far (px) the tab
  // window is shifted under it, and the tab window size that keeps.
  int TabOverlayPx() const;
  CefSize TabWindowSize() const;
  void EnsureInitialPlacement();
  window::Placement CurrentPlacement() const;
  void ReportPlacement();    // Feature::OnWindowPlacementChanged.
  void SaveLastPlacement();  // Profile pref for the next new window.
  CefRefPtr<CefPanel> content_;  // Strip above the tab area.
  CefRefPtr<CefPanel> title_strip_;
  CefRefPtr<CefLabelButton> strip_title_;
  CefRefPtr<CefLabelButton> strip_lead_;  // macOS only (UpdateStripLead).
  int strip_lead_dip_ = -1;
  CefRefPtr<CefLabelButton> minimize_button_;
  CefRefPtr<CefLabelButton> maximize_button_;
  CefRefPtr<CefLabelButton> close_button_;
  std::unique_ptr<platform::WindowFrame> frame_;
  window::FrameHit hovered_button_ = window::FrameHit::kClient;
  window::FrameHit pressed_button_ = window::FrameHit::kClient;
  bool restore_glyph_shown_ = false;  // Tests: maximize button shows restore.
  bool chrome_colors_reported_ = false;  // frame.colors arrived (tests).
  std::vector<window::DragRegion> ui_drag_regions_;  // Sidebar DIP.
  uint32_t chrome_bg_ = 0xFFF4F4F8;    // ARGB, from the sidebar's theme.
  uint32_t chrome_text_ = 0xFF14131B;
  int sidebar_width_ = window::kSidebarDefaultWidth;
  bool sidebar_collapsed_ = false;  // Icon rail (per profile pref).
  bool sidebar_peek_ = false;       // Collapsed panel shown full width.
  bool expand_on_hover_ = false;
  // Placement: restored windows set |initial_placement_| (else cascade);
  // |normal_bounds_| follows the restored bounds while the window lives.
  window::Placement initial_placement_;
  // SES-001: a restored window comes back with its sidebar hidden / in the
  // system's full screen (macOS green button) as it was.
  bool initial_sidebar_hidden_ = false;
  bool initial_system_fullscreen_ = false;
  bool placement_chosen_ = false;
  window::Rect normal_bounds_;
  window::ShowState placement_state_ = window::ShowState::kNormal;
  window::ShowState initial_show_state_ = window::ShowState::kNormal;
  WindowPlacement reported_placement_;
  std::string window_test_phase_;

  // Bookmarks bar (TB-004, app/core/veyra_window_bookmarks_bar.cc): a native
  // row between the title strip and the tab area while the profile's
  // "bookmarks.showBar" pref is on (not in full screen).
  void BuildBookmarksBar();  // Called by BuildChromeLayout.
  void ApplyBookmarksBarVisibility();
  void OnBookmarksBarChanged();  // The profile's items changed.
  void RefreshBookmarksBarIcons();
  bool ToggleBookmarksBar();
  bool BookmarksBarShown() const;
  // A favicon a tab of this (normal) window got: the bar shows it for
  // bookmarks on the same host.
  void NoteFaviconForBookmarksBar(const std::string& url, const std::string& favicon);
  // Runs a feature bridge command on behalf of the window (the bar's Delete;
  // the self-test). |done| (may be null) gets the reply: ok, JSON or error.
  void RunFeatureCommand(const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                         std::function<void(bool ok, const std::string& reply)> done = nullptr);
  std::shared_ptr<BookmarksBarView> bookmarks_bar_;
  std::string bookmarks_bar_test_phase_;

  std::unique_ptr<commands::Registry> command_registry_;
  bool sidebar_hidden_ = false;  // Ctrl+Shift+E (user choice).
  bool fullscreen_ = false;      // F11 (WIN-005): sidebar hidden too.
  int palette_test_tab_id_ = 0;
  int page_first_runs_ = 0;  // Tests: page-first commands run from OnKeyEvent.

 private:
  friend class FaviconDownload;
  struct NewTabOptions {
    bool activate = true;
    int index = -1;        // Strip position (-1: at the end).
    int group = 0;
    bool pinned = false;
    // MEM-006: a placeholder without a browser until first activated.
    bool lazy = false;
    std::string title;     // Placeholder title ("New Tab" if empty).
    std::string custom_title;  // TAB-014: the tab's name (sanitized).
    std::string favicon;   // Placeholder favicon (PNG data URL).
    // Part of a batch (initial tabs): no activation, no browser creation;
    // the caller finishes with StartNextTabCreation() / ActivateTab().
    bool batch = false;
    std::string mirror_id;  // Tab::mirror_id.
    // TAB-012: the tab's first page is checked for duplicates (a new
    // foreground tab the user opened; not Duplicate, restores, moves).
    bool check_duplicate = false;
    // TAB-017: a ghost tab (its own duration in minutes, 0: the profile's),
    // unused for |ghost_idle_ms| already (restored, undo).
    bool ghost = false;
    int ghost_minutes = 0;
    int64_t ghost_idle_ms = 0;
    bool muted = false;  // TAB-005: muted from the start (session restore).
    bool keep_awake = false;  // MEM-009: never sleeps (session restore).
    // WS-002: the space it opens in ("": the shown space; a known group decides) and TAB-013: when it was last
    // used (restore; 0: now).
    std::string space;
    int64_t last_used_ms = 0;
  };

  struct Tab {
    int id = 0;
    CefRefPtr<CefBrowser> browser;  // Set in OnAfterCreated.
    std::string url;                // Current (or requested) URL.
    std::string created_url;        // URL the browser was created with.
    std::string title;              // The page's own title.
    // TAB-014: the name the user gave the tab (sanitized), or empty. Shown
    // instead of |title| (display_title()); features get both (TabInfo).
    std::string custom_title;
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
    // Mirrors of the strip model (kept by SyncTabOrder; a closing tab keeps
    // its last values for the features' OnTabClosed).
    bool pinned = false;
    int group = 0;
    // Mirrored tab groups: the tab's ID in its mirrored group (TabInfo).
    std::string mirror_id;
    // TAB-004: PNG data URL (or empty) and where it came from.
    std::string favicon;
    std::string favicon_url;
    int favicon_seq = 0;              // Invalidates pending downloads.
    bool favicon_seen = false;        // Icon URLs reported for this page.
    bool muted = false;               // TAB-005 (applied once created).
    bool keep_awake = false;          // MEM-009: "Never sleep this tab".
    // TAB-005: which frames play audible media (reports of the renderer-side
    // watch, app/core/veyra_window_audio.cc) and the speaker shown for it.
    tabs::TabAudioReports audio_reports;
    tabs::AudibleIndicator audible;
    // MEM-006: restored placeholder, no browser until first activated.
    // Also a tab put to sleep (MEM-001): the same placeholder.
    bool lazy = false;
    int load_starts = 0;              // Tests: main-frame loads started.
    // Sleeping tabs (MEM-001/MEM-002, app/core/veyra_window_memory.cc).
    bool capturing = false;           // Camera / microphone / screen capture.
    bool probing = false;             // A page check before sleeping runs.
    // The user typed into the page since its last main-frame load (key
    // events seen in OnPreKeyEvent): a beforeunload listener then means
    // unsaved changes (MEM-002).
    bool typed = false;
    int sleep_count = 0;              // Times put to sleep (tests).
    // Scroll position to restore once the woken page has loaded, if it
    // loads |sleep_url| again (http(s) only).
    bool restore_scroll = false;
    double scroll_x = 0;
    double scroll_y = 0;
    std::string sleep_url;
    // SES-006: Chromium's callback while the page is unresponsive (null
    // otherwise): Wait() resets the hang timer, Terminate() kills the
    // renderer (the crashed page follows).
    CefRefPtr<CefUnresponsiveProcessCallback> hang_callback;
    // PG-001: favicons of the pages this tab showed (URL, data URL; oldest
    // first, a few dozen), for the Back / Forward history menus.
    std::vector<std::pair<std::string, std::string>> nav_icons;
    // TAB-015 (app/core/veyra_window_links.cc): plain link clicks its top
    // frame reported and the last link it opened in a new tab; for a tab
    // opened that way, its opener while no page has been shown yet (a
    // download or a 204 response closes it again).
    link_open::RecentClicks link_clicks;
    std::string last_link_open_url;
    int64_t last_link_open_ms = 0;
    int link_opener = 0;
    bool link_pending = false;
    bool link_saw_loading = false;
    // Tabs pack (app/core/veyra_window_tabsplus.cc). TAB-008: the hover
    // card's picture (JPEG bytes, memory only), its number (changes with
    // every new picture; the sidebar refetches by it) and when it was taken
    // (steady ms). Kept while the tab sleeps; gone with the tab.
    std::string thumb;
    int thumb_seq = 0;
    int64_t thumb_ms = 0;
    // TAB-012: the next page this tab shows is checked against the other
    // open tabs (set by the address field, a new foreground tab); |dup_fresh|:
    // the tab was opened for it (Switch closes it instead of going back).
    bool dup_check = false;
    bool dup_fresh = false;
    // Tabs pack 2 (app/core/veyra_window_ghost.cc). TAB-017: a ghost tab,
    // its own duration (0: the profile's) and when it was last used.
    bool ghost = false;
    int ghost_minutes = 0;
    tabs::GhostClock ghost_clock;
    // TAB-018: the shorter title of |title| at |url| (computed once per
    // title and address).
    mutable std::string short_for;
    mutable tabs::SmartTitle short_title;
    // TAB-016: moved here from that window (TAB-002); an undo moves it back.
    int moved_from_window = 0;
    // WS-002: the space it is in (the shown one: in strip_, else in parked_spaces_). TAB-013: last used (wall ms).
    std::string space;
    int64_t last_used_ms = 0;

    const std::string& display_title() const { return custom_title.empty() ? title : custom_title; }
  };

  friend class WindowFeatureHost;

  ~VeyraWindow() override;

  VeyraWindow(std::vector<std::string> urls, int active_index, bool is_private,
              int64_t profile_id);
  // The most recently active normal (not private, not closing) window of
  // |profile|, or null.
  static VeyraWindow* NormalWindowOf(BrowserProfile* profile);
  // The window's profile's features and search settings. |force_search|:
  // always a default-engine search (a search suggestion row, OMN-003).
  FeatureRegistry& Features();
  std::string Resolve(std::string_view text, bool force_search = false) const;

  void NewTab(const std::string& url, bool activate);
  // Tab ids are unique across windows (veyra_window.cc owns the counter).
  static int AllocateTabId();
  // Every VeyraWindow object alive, window shown or not (moved tabs).
  static std::vector<VeyraWindow*>& LiveWindows();

  // Tab strip (app/core/veyra_window_tabs.cc).
  // Adds a tab where |options| say; returns its id (0 while closing).
  int InsertNewTab(const std::string& url, const NewTabOptions& options);
  // Opens the initial tabs (restored, feature-opened or adopted).
  void OpenInitialTabs();
  // Keeps tabs_ in strip order and the Tab mirrors up to date.
  void SyncTabOrder();
  // After a strip change: features (OnTabStripChanged) and the sidebar.
  void NotifyStripChanged();
  // An active tab inside a collapsed group expands that group.
  void EnsureActiveTabVisible();
  // Lazy tab: create its browser now.
  void EnsureTabCreated(Tab* tab);
  // TAB-001 (0.3.2): closing the last tab never closes the window; a new tab
  // page opens in its place first (pinned tabs count as tabs). Called with
  // the tabs about to close; true if it opened one.
  bool KeepWindowOpenFor(const std::vector<int>& closing_ids);
  // Before ActivateTab shows |tab|: expand its group, create its browser.
  void PrepareActivation(Tab* tab);
  // Tab to activate when |id| (the active tab) goes away: the next visible
  // tab, else the previous one, else any other; 0 if none.
  int NeighbourOf(int id, const std::set<int>& leaving) const;
  // TAB-019: the tab to show when the active tab |id| closes (with
  // |leaving|): the most recently used other tab of this window (setting
  // tabs.afterClose "recent", the default; a visible one before one in a
  // collapsed group), else NeighbourOf. "next": NeighbourOf only.
  int CloseSuccessor(int id, const std::set<int>& leaving) const;
  // TAB-019: tab ids of this window in the order they were last shown (most
  // recent last); EraseTab and moves drop them.
  std::vector<int> recent_tabs_;
  void NoteTabShown(int id);
  void CloseTabs(const std::vector<int>& ids);
  std::vector<TabGroupInfo> GroupInfos() const;
  // A new tab with |tab|'s URL in |group| (same name/color) or pinned.
  void RestoreTabHere(const RestoredTab& tab, const TabGroupInfo* group);
  // Per-tab fields of the sidebar "state" event.
  void FillTabState(CefRefPtr<CefDictionaryValue> out, const Tab& tab) const;
  CefRefPtr<CefListValue> GroupsState() const;
  // tabs.* / groups.* sidebar commands of the strip (ui/BRIDGE.md). True if
  // |cmd| is one of them (then it has replied).
  bool HandleTabStripCommand(const std::string& cmd,
                             CefRefPtr<CefDictionaryValue> args,
                             CefRefPtr<Callback> callback);
  // Favicons (TAB-004).
  void NoteMainFrameLoadStart(Tab* tab);
  void NoteLoadFinished(Tab* tab);
  void RequestFavicon(Tab* tab, const std::string& url);
  void OnFaviconDownloaded(int tab_id, int seq, CefRefPtr<CefImage> image);
  // Back / Forward history menus (PG-001, app/core/veyra_window_nav.cc):
  // nav.history / nav.goToOffset (they reply), and the icon memo above.
  bool HandleNavHistoryCommand(const std::string& cmd,
                               CefRefPtr<CefDictionaryValue> args,
                               CefRefPtr<Callback> callback);
  void RememberNavIcon(Tab* tab);
  // The browser of |tab| exists now (mute state, ...).
  void OnTabBrowserCreated(Tab* tab);
  // Tab audio (TAB-005, app/core/veyra_window_audio.cc): updates the
  // speaker after a report, forgets the frames' reports (renderer gone)
  // and turns the speaker off after the hold.
  void UpdateAudible(Tab* tab);
  void ResetTabAudio(Tab* tab);
  void OnAudibleHoldEnded(int tab_id, int seq);
  // Tells the features a tab's audible/muted state changed.
  void NotifyTabAudio(Tab* tab);
  // Events for a browser this window created but that was moved to another
  // window (TAB-002) go to that window: its CefClient stays this one.
  VeyraWindow* MovedTabOwner(CefRefPtr<CefBrowser> browser);
  // Browsers created by this window and moved to another one.
  std::set<int> moved_out_browsers_;
  // Sleeping tabs (app/core/veyra_window_memory.cc): browsers of tabs put to
  // sleep that are still closing, by browser id. The tab itself is already
  // a placeholder; their remaining callbacks are ignored.
  std::map<int, CefRefPtr<CefBrowser>> sleeping_browsers_;
  bool IsSleepingBrowser(CefRefPtr<CefBrowser> browser) const;
  // A tab's browser or one of its sleeping browsers belongs to this window.
  bool HasTabBrowser(CefRefPtr<CefBrowser> browser);
  // After the page check of SleepTab.
  void FinishSleep(int id, CefRefPtr<CefBrowser> browser, bool manual_single,
                   const tabs::PageProbe& probe, SleepDone done);
  // Closes the tab's browser and leaves the placeholder (MEM-001).
  void DiscardTab(Tab* tab, const tabs::PageProbe& probe);
  // A woken http(s) page finished loading: scroll back (OnLoadEnd).
  void RestoreScrollAfterWake(Tab* tab, CefRefPtr<CefFrame> frame);
  // --veyra-memory-test: Chromium's page freezing for the measurements
  // (Page.setWebLifecycleState frozen/active; DevTools, measurements only).
  void SetTabFrozenForTest(int id, bool frozen);
  // OnPreKeyEvent: notes text input into a tab (Tab::typed).
  void NoteKeyInput(CefRefPtr<CefBrowser> browser, const CefKeyEvent& event);
  // Set on a window created by MoveTabsToNewWindow (tabs already in tabs_).
  bool adopting_ = false;
  int adopted_active_id_ = 0;
  tabs::TabStripModel strip_;
  // Restored windows (CreateRestored): initial tabs with pinned state and
  // groups; non-active tabs are lazy.
  std::vector<RestoredTab> initial_tabs_;
  std::vector<TabGroupInfo> initial_groups_;
  bool lazy_restore_ = false;
  int tabs_test_phase_ = 0;
  // Main menu / shortcut actions on the active tab (UI-050).
  void ZoomActiveTab(int delta);  // <0 out, >0 in, 0 reset.
  bool PrintActiveTab();
  bool FindInActiveTab();
  // Find in page on Alloy-style tabs (app/core/veyra_window_find.cc).
  // Cmd+F: opens the active tab's bar (the page's selected text, else the
  // tab's last search, in the field) or focuses it; false without a bar on
  // this platform.
  bool OpenFindBar();
  // The page's selection arrived (or the wait for it ended): the bar opens.
  void FinishOpenFindBar(int tab_id, int seq, const std::string& selection);
  // Cmd+G / Cmd+Shift+G: the next / previous match (opens the bar).
  bool FindNextInActiveTab(bool forward);
  // Sends a search to |tab|'s page.
  void RunFind(Tab* tab, const find_in_page::Request& request);
  // Shows or hides the bar for the active tab (after a tab switch, a layout
  // change, ...); |focus|: the keys go to its field.
  void UpdateFindBar(bool focus);
  // New results for |tab|: the counter (and the bar's place) when shown.
  void PushFindResults(Tab* tab);
  // A new page started loading in |tab|: its results are gone (Chrome).
  void NoteFindNewPage(Tab* tab);
  CefRect FindBarBoundsPx(const find_in_page::TabFind& find);
  find_in_page::Session find_;
  CefRefPtr<FindBar> find_bar_;
  int find_open_seq_ = 0;  // Cancels an open waiting for the selection.
  void UpdateWindowTitle();
  void StartNextTabCreation();
  void ActivateTab(int id);
  void CloseTab(int id);
  // Closes tab |id|'s browser once no Chromium dropdown popup of the page is
  // left (platform::PagePopupsOpen), polling; |waited_ms| so far.
  void CloseTabBrowser(int id, int waited_ms);
  // CanClose: true while the window close waits for such popups first
  // (popup_close_wait_ / skip_popup_wait_once_); PollPopupsBeforeClose polls.
  bool WaitForPagePopupsBeforeClose();
  void PollPopupsBeforeClose(int waited_ms);
  bool popup_close_wait_ = false;
  bool skip_popup_wait_once_ = false;
  void Navigate(const std::string& text, bool force_search = false);
  void FocusAddressField();
  void FocusActiveTab();
  void ToggleDevTools();
  void RetryWindowClose();
  // Rescans installed extensions off the UI thread (throttled unless |force|).
  void RefreshExtensions(bool force);
  // One forced rescan ~12 s later (after Chromium flushed its prefs).
  void ScheduleExtensionRescan();
  void PushExtensions();
  // The extension button's right-click menu (EXT-011,
  // veyra_window_extensions.cc): extensions.options / .manage / .siteAccess /
  // .setSiteAccess / .remove. Replies (later for the last three).
  bool HandleExtensionMenuCommand(const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                                  CefRefPtr<Callback> callback);
  void OnExtensionRemoved(const std::string& id);
  // |button| is the extension button's rect in sidebar (CSS px = DIP)
  // coordinates; none: the row's usual place (test hook).
  void OpenExtensionPopup(const std::string& id, std::optional<CefRect> button = {});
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

  // Notice bar (app/core/notice_bar.h, app/core/veyra_window_notices.cc).
  // Window notices come from features (FeatureHost::ShowNotice); a notice
  // with a tab id (the hung-page notice) shows only while that tab is
  // active. The newest notice that applies is shown.
  struct WindowNotice {
    std::string id;
    std::string text;
    std::vector<NoticeAction> actions;
    int tab_id = 0;
    NoticeStyle style = NoticeStyle::kCalm;
  };
  void ShowNotice(WindowNotice notice);
  void HideNotice(const std::string& id);
  void UpdateNoticeBar();
  void OnNoticeClicked(const std::string& id, int action);
  // The hung-page notice of |tab|: Wait (action 0) or Close page (1).
  void ResolveHungTab(int tab_id, bool close_page);
  CefRefPtr<NoticeBar> notice_bar_;
  std::vector<WindowNotice> notices_;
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
  CefRefPtr<CefDictionaryValue> StateData();  // What PushState sends.
  void PushEvent(const std::string& name, CefRefPtr<CefDictionaryValue> data);
  // Sends a feature event to the sidebar and every subscribed internal page.
  void BroadcastEvent(const std::string& name, CefRefPtr<CefDictionaryValue> data);
  // The same to one tab's internal page only (FeatureHost::SendToTab).
  void SendEventToTab(int tab_id, const std::string& name, CefRefPtr<CefDictionaryValue> data);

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
  // The address field asked for keyboard focus while this tab's browser was
  // still being created or loading (Ctrl+T, "New tab"). Chromium focuses a
  // new tab's page when it is created and when its first load commits, which
  // would steal the keys from the address field; OnAfterCreated and the
  // first load end give the focus back. Cleared by any other focus change.
  int focus_address_for_tab_ = 0;
  // TAB-014: a text field in the sidebar that is not the address field is
  // being edited (a tab's name field, `ui.focus {field: true}` .. `{field:
  // false}`). A double-click on another tab's title activates that tab first,
  // and its page takes the keys (FocusActiveTab, a lazy tab's browser being
  // created, its first load): while this is set they stay in the sidebar.
  // Cleared by the field, a sidebar reload and typing into a page.
  bool sidebar_field_open_ = false;
  // Gives the keyboard to the sidebar: OS focus to this window, then the
  // sidebar view (a tab's child window may hold the OS focus otherwise).
  void FocusSidebar();
  // Re-asserts the address-field focus once more shortly after |tab_id|'s
  // load finished (Chromium can focus the page right after load end).
  void RefocusAddressLater(int tab_id);
  bool closing_ = false;
  // --veyra-alloy-tabs: fallback to Alloy-style tab browsers (test builds).
  bool alloy_tabs_ = false;
  // macOS Chrome-style tabs are windows of their own (platform::
  // TabsAreOwnWindows): the window counts as active while it or one of its
  // tab windows has the keys. Activation changes of either are settled in a
  // posted task (AppKit moves the keys from one to the other in two steps).
  bool WindowIsActive() const;
  void OnFamilyActivationChanged();
  void ApplyActivation(bool active);
  bool family_active_ = false;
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
  // SAFE-004: CefBrowser::GetIdentifier() of the browser that last got the
  // focus in this window (OnGotFocus): a tab's page or the sidebar.
  int last_focused_browser_id_ = 0;
  // SAFE-004: a warning (non-calm) notice about |tab_id| is shown: its page
  // may not cover it with full screen meanwhile.
  bool HasWarningNoticeFor(int tab_id) const;
  // Download handler provided by a feature (null: this window's fallback).
  CefRefPtr<CefDownloadHandler> download_handler_;
  CefRefPtr<CefResourceRequestHandler> resource_request_handler_;

  // Tab browsers are created one at a time so OnAfterCreated can be matched
  // to the tab that requested it.
  std::deque<int> pending_tab_ids_;
  int creating_tab_id_ = 0;
  // Feature::ReadyForTabCreation wait (StartNextTabCreation): time waited so
  // far (the limit once the features were ready), and a poll is posted.
  int tab_creation_waited_ms_ = 0;
  bool tab_creation_wait_posted_ = false;

  // Installed extensions (EXT-003), from the profile's own data.
  std::string profile_dir_;
  std::vector<ExtensionInfo> extensions_;
  int64_t last_extension_scan_ms_ = 0;
  bool extension_scan_running_ = false;
  // EXT-011: Chromium's extension management (created on first use), and
  // extensions removed through it that the profile file may still list
  // until Chromium writes it (a scan drops them; forgotten once gone).
  CefRefPtr<ExtensionAgent> extension_agent_;
  std::set<std::string> removed_extensions_;

  // Persistent "events.subscribe" query from the sidebar.
  CefRefPtr<Callback> events_callback_;
  int64_t events_query_id_ = 0;
  // Persistent "events.subscribe" queries from internal pages, by tab id.
  struct PageSubscription {
    CefRefPtr<Callback> callback;
    int64_t query_id = 0;
    // The internal page that subscribed: decides which feature events it gets (PageEventDeliveryFor).
    std::string page_host;
  };
  std::map<int, PageSubscription> page_subscriptions_;

  // Page basics (app/core/veyra_window_page.cc).
  // PRF-005: opens |url| in profile |profile_id| (its most recent normal
  // window, else a new one) / in this profile's private window.
  void OpenUrlInProfile(const std::string& url, int64_t profile_id);
  void OpenUrlInPrivateWindow(const std::string& url);
  // A tab's main frame is on |url| now (UI-032 dialog blocks end when the
  // tab leaves the origin).
  void NotePageOrigin(int tab_id, const std::string& url);
  std::map<int, page_basics::DialogGuard> dialog_guards_;  // By tab id.
  // The profiles listed by the last context menu (command id order).
  std::vector<page_basics::ProfileChoice> menu_profiles_;
  // The feature submenu of the last page context menu (PageMenu::run).
  std::function<void(size_t)> menu_feature_run_;
  std::vector<std::function<void()>> menu_feature_items_;  // RL-001 plain items.
  // Features' selection and page items of the last context menu
  // (Feature::PageMenuItems, in page_basics::FeatureExtraIndex order).
  std::vector<std::function<void()>> menu_feature_extras_;
  // When a drag last entered the sidebar (steady clock ms; 0: none).
  int64_t sidebar_drag_entered_ms_ = 0;

  // ---- Plain link clicks (TAB-015, app/core/veyra_window_links.cc; rules:
  // app/core/link_open_rules.h).
  // The top frame reported a plain click on a link (renderer watch).
  void OnLinkClickReport(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                         CefRefPtr<CefProcessMessage> message);
  // OnBeforeBrowse of a tab's main frame: true (cancel) when the setting
  // sends this link click to a new tab, which is then opened.
  bool MaybeOpenLinkInNewTab(Tab* tab, CefRefPtr<CefFrame> frame, CefRefPtr<CefRequest> request,
                             bool user_gesture, bool is_redirect);
  // The new tab, right after |opener_id| (in its group), active.
  void OpenLinkTab(int opener_id, const std::string& url);
  // A link tab's main frame started a page / its loading state changed.
  void NoteLinkTabLoadStart(Tab* tab, const std::string& frame_url);
  void NoteLinkTabLoading(Tab* tab, bool is_loading);
  // A link tab that ended without a page: closed, back to the opener.
  void CloseEmptyLinkTab(int tab_id);
  // Closing the active tab |closing_id|: the opener it was opened from if the
  // user has not switched tabs since (0: the usual neighbour).
  int LinkCloseSuccessor(int closing_id);
  // Any activation: switching to another tab forgets the opener.
  void NoteLinkActivation(int id);
  int link_return_tab_ = 0;     // The last link tab opened, while active.
  int link_return_opener_ = 0;  // Its opener.
  // TAB-010: a tab opened from a page (plain link click, middle / Ctrl+click,
  // target=_blank, "Open link in new tab") goes right below that page's tab,
  // in its group; more background tabs from the same page line up after the
  // previous ones, like Chrome, until another tab is activated. Without an
  // opener: at the end.
  NewTabOptions ChildTabOptions(int opener_id) const;
  int OpenChildTab(int opener_id, const std::string& url, bool activate);
  int child_run_opener_ = 0;  // The page tab background tabs were opened from,
  int child_run_last_ = 0;    // and the last of them.
  // Tests (--veyra-linkopen-test): every decision "<reason>|<url>", and how
  // many empty link tabs were closed.
  std::vector<std::string> link_test_log_;
  int link_test_empty_closed_ = 0;

  // ---- Tabs pack (app/core/veyra_window_tabsplus.cc): hover card pictures
  // (TAB-008), several tabs at once (TAB-011), the duplicate tab notice and
  // "Close duplicate tabs" (TAB-012), "Close tabs above" (TAB-006) and focus
  // mode (WIN-007).
  // tabs.preview / tabs.thumbHint / tabs.*Many / tabs.closeAbove /
  // tabs.switchToDuplicate (ui/BRIDGE.md 3.1). True if |cmd| is one (it replied).
  bool HandleTabsPlusCommand(const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                             CefRefPtr<Callback> callback);
  // TAB-008: a picture of the active tab |tab_id| in |delay_ms| (one pending
  // per window; a newer request replaces it), or now if the last one is
  // older than |min_age_ms| (tabs::ThumbnailWanted).
  void ScheduleThumbnail(int tab_id, int delay_ms);
  void CaptureThumbnail(int tab_id, int64_t min_age_ms);
  // The captured pixels scaled and encoded off the UI thread, then kept with
  // the tab (wherever it is by then) if it still shows |url|.
  void EncodeThumbnail(std::shared_ptr<platform::CapturedPixels> pixels, int tab_id, const std::string& url,
                       double capture_ms);
  bool ThumbnailsEnabled() const;
  // The settings changed: pictures dropped when they are turned off.
  void OnHoverPrefsChanged();
  int thumb_timer_seq_ = 0;
  int thumb_captures_ = 0;          // Tests and measurements:
  double thumb_capture_ms_ = 0;     // count, total time,
  double thumb_last_ms_ = 0;        // the last one's time
  size_t thumb_last_bytes_ = 0;     // and size.
  // TAB-011: actions on several tabs (strip order kept). Pinning keeps their
  // order in the pinned area; sleeping hands the active tab over first.
  bool PinTabs(const std::vector<int>& ids, bool pinned);
  bool MuteTabs(const std::vector<int>& ids, bool muted);
  int SleepTabs(const std::vector<int>& ids);
  bool MoveTabsTogether(const std::vector<int>& ids, int index, int group_id,
                        std::optional<bool> pinned);
  int CloseTabsAbove(int id);
  // TAB-012: |tab| showed a new page and asked for a check: another tab of
  // the profile (same private-ness) with the same page gets a quiet notice
  // (the sidebar's toast, or the notice bar while the sidebar cannot show
  // one). SwitchToDuplicate: |other| becomes active (its window in front)
  // and |tab_id| closes if it was opened for this page, else goes back.
  void CheckDuplicate(Tab* tab);
  void SwitchToDuplicate(int tab_id, int other_id);
  int dup_notices_ = 0;  // Tests.
  // WIN-007: focus mode hides the panel (a kFocusEdgeWidth edge that opens
  // it over the page while hovered), the bookmarks bar and the notice bar's
  // room stays; per window, never saved. Esc or the shortcut leaves.
  void SetFocusMode(bool on);
  bool focus_mode_ = false;

  // ---- VT-006 auto-hiding sidebar (app/core/veyra_window_autohide.cc): with
  // the profile's appearance.autoHideSidebar on, the panel is a 1 DIP edge;
  // the pointer resting at the window's left edge (polled natively, so it
  // works over the page) slides it in over the page (no page reflow on
  // Windows: the TabOverlayPx trick), and it slides out once the pointer has
  // left it for the hide delay, unless a menu, a field, a press or a hold
  // (sidebar.autoHideHold: the sidebar has the focus) keeps it.
  bool AutoHideActive() const;
  // Re-reads the prefs (on, reveal delay, edge, hide delay) and lays out.
  void ApplyAutoHidePrefs();
  // Slides the panel in (|show|) or out; |hold_ms| keeps it at least that long.
  void AutoHideShow(bool show, int hold_ms = 0);
  void AutoHideTick(int seq);
  void ScheduleAutoHideTick(int delay_ms);
  int AutoHideWidth() const;  // Current panel width, DIP.
  // sidebar.autoHideHold (+ test builds' sidebar.autoHideTest). True if |cmd| is one.
  bool HandleAutoHideCommand(const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                             CefRefPtr<Callback> callback);
  bool auto_hide_ = false;
  bool autohide_shown_ = false;     // Target: in (true) or out.
  double autohide_progress_ = 0;    // 0 out .. 1 in (linear time).
  double autohide_from_ = 0;        // Progress when the slide started.
  int64_t autohide_anim_start_ = 0; // ms; 0: not animating.
  int64_t autohide_edge_since_ = 0; // ms the pointer reached the edge; 0: not there.
  int64_t autohide_last_inside_ = 0;
  int64_t autohide_hold_until_ = 0;
  bool autohide_hold_ = false;      // sidebar.autoHideHold (the sidebar has the focus).
  int autohide_seq_ = 0;
  int autohide_reveal_ms_ = 120;
  int autohide_edge_ = 4;
  int autohide_linger_ms_ = 300;
  // Test builds' sidebar.autoHideTest (always declared, so the class has one
  // layout): a pointer position (client DIP) used instead of the real one,
  // so tests need no desktop input, and the window counts as active.
  bool autohide_test_pointer_ = false;
  CefPoint autohide_test_point_;
  bool autohide_test_pressed_ = false;

  // ---- Tabs pack 2: undo (TAB-016, app/core/veyra_window_undo.cc), ghost
  // tabs (TAB-017, app/core/veyra_window_ghost.cc) and shorter tab titles
  // (TAB-018). Bridge: ui/BRIDGE.md 3.2.
  // tabs.undo / tabs.undoState / tabs.newGhost / tabs.setGhost (+ test
  // hooks). True if |cmd| is one (it replied).
  bool HandleTabsPlus2Command(const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                              CefRefPtr<Callback> callback);
  // Records the undoable action that runs while it lives (a nested scope
  // joins the outer one). No kind: nothing is recorded.
  struct UndoScope {
    UndoScope(VeyraWindow* window, std::optional<tabs::UndoKind> kind);
    ~UndoScope();
    UndoScope(const UndoScope&) = delete;
    UndoScope& operator=(const UndoScope&) = delete;
    VeyraWindow* window;
    bool started = false;
  };
  // The undo kind of a sidebar command (its arguments say pin or unpin).
  std::optional<tabs::UndoKind> UndoKindOf(const std::string& cmd,
                                           CefRefPtr<CefDictionaryValue> args) const;
  void EndUndo();
  // CloseTab: a tab the recorded action closes (an undo reopens it).
  void NoteUndoClose(const Tab& tab);
  // MoveTabsToNewWindow: the window the tabs went to.
  void NoteUndoMove(int window_id, const std::vector<int>& ids);
  // Undoes the newest action; false if there is none.
  bool Undo();
  bool UndoMoveToWindow(tabs::UndoEntry& entry);
  // |ids| of window |from| come back here (UndoMoveToWindow).
  void AdoptTabsFrom(VeyraWindow* from, const std::vector<int>& ids);
  // The "tabs.undo" event: the newest action's toast (|toast|) and menu label.
  void PushUndoState(bool toast);
  // Ctrl/Cmd+Z (tab.undo): in the sidebar unless one of its text fields has
  // the keys; in a page only while the undo toast shows and no editable
  // element of the page has the focus.
  bool UndoKeyAllowed() const;
  // A group id for a group an undo creates again (its old one if free).
  int UndoGroupId(int old_id) const;
  static int AllocateGroupId();
  struct UndoRecording {
    tabs::UndoEntry entry;
    int depth = 0;
  };
  std::optional<UndoRecording> undo_rec_;
  tabs::UndoStack undo_;
  int64_t undo_toast_until_ms_ = 0;     // Steady ms: the toast shows until.
  CefRefPtr<CefBrowser> key_browser_;   // OnKeyEvent: where the key came from.
  std::map<int, bool> editable_focus_;  // Browser id -> an editable element has the focus.
  int undo_runs_ = 0;                   // Tests.
  // The renderer reports whether an editable element has the focus.
  void OnEditableFocus(CefRefPtr<CefBrowser> browser, bool editable);
  // Ghost tabs (TAB-017).
  bool SetGhost(int id, bool ghost, int minutes);
  int NewGhostTab();
  int ProfileGhostMinutes() const;
  // Every minute (and when the window gains or loses the focus): the tabs in
  // use are touched, the expired ones close quietly.
  void CheckGhostTabs();
  void ScheduleGhostCheck();
  void TouchGhostTab(int id);
  void NoteGhostFocus(bool focused);
  // Drops expired ghost tabs from the tabs a restored window opens with.
  void DropExpiredRestoredGhosts();
  void StartGhost(Tab& tab, int minutes, int64_t idle_ms);
  // Clocks of the ghost tabs (moved forward by the test hook).
  static int64_t GhostSteadyMs();
  static int64_t GhostWallMs();
  int moved_from_window_ = 0;  // CreateRestored for a move (Tab::moved_from_window).
  // AGT: opened for an agent behind the user's window (CreateRestored |in_background|): shown without taking
  // the focus, and its page never takes the keyboard focus while the window is inactive.
  bool in_background_ = false;
  // AGT: a mark before the title (FeatureHost::SetWindowBadge): "Claude" on the agent's window.
  std::string window_badge_;
  bool window_focused_ = false;
  bool ghost_timer_ = false;
  int64_t ghost_notified_ms_ = 0;  // Last strip notification for the session.
  int ghosts_expired_ = 0;         // Tests.
  // TAB-018: the shorter title the sidebar shows (setting tabs.shortTitles).
  void FillTabsPlus2State(CefRefPtr<CefDictionaryValue> out, const Tab& tab) const;
  bool ShortTitlesEnabled() const;

  // ---- Split view (WS-001, app/core/veyra_window_split.cc) and link preview
  // (app/core/veyra_window_preview.cc). Bridge: docs/bridge/splitview.md.
  // split.* commands (true if |cmd| is one; it replied).
  bool HandleSplitCommand(const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                          CefRefPtr<Callback> callback);
  // ApplyTabVisibility / OnTabAreaLayoutChanged: shows the active tab's pair
  // (or a drop preview) and returns true; false: no pair on screen (a partner
  // shown until now is hidden), the caller shows the active tab as usual.
  bool LayoutSplitPanes();
  // The pair on screen (the active tab's; none in a page's full screen).
  const tabs::SplitPair* ShownSplitPair() const;
  // The tab shown next to the active tab (0: none).
  int SplitPartnerShown() const;
  // NotifyStripChanged, first: pairs back together, ended ones dropped.
  void OnSplitStripChanged();
  // |id| leaves the strip (closing, moving away): its pair ends; returns the
  // partner (0: none).
  int EndSplitOf(int id);
  void FillSplitState(CefRefPtr<CefDictionaryValue> out, const Tab& tab) const;
  void FillSplitInfo(TabInfo& info) const;
  // The pairs for the sidebar ("split.state" event and call: {pairs: [{first, second, vertical}]}).
  CefRefPtr<CefDictionaryValue> SplitStateData() const;
  void PushSplitState();
  uint32_t SplitAccent() const;
  // The focused pane's page in client pixels while a split view shows (empty: none; the find bar).
  CefRect SplitActivePaneClientPx() const;
  void OnSplitDividerDrag(int pos_px, bool done);
  bool SetSplitRatio(int tab_id, int ratio, bool save);
  void FocusSplitPane(int pane);
  // OnGotFocus: the other pane's page took the focus (a click): it becomes active.
  void OnSplitPaneFocused(CefRefPtr<CefBrowser> browser);
  // |first| (left / top) and |second| as a pair, |focus| active; |anchor|:
  // the tab that keeps its place in the list (the other one joins it).
  bool SplitTabs(int first, int second, int focus, int anchor);
  bool SeparateSplit(int tab_id);
  bool SwapSplit(int tab_id);
  bool SetSplitVertical(int tab_id, bool vertical);
  int SplitPartnerFor(int tab_id) const;
  // WS-002: every strip of the window (the shown space first, then the parked ones), for pair numbers.
  std::vector<const tabs::TabStripModel*> SplitStrips() const;
  // "Open in split view" on |tab_id| (tab menu, split.toggle).
  bool OpenSplitFor(int tab_id);
  bool ToggleSplit();
  // "Open link in split view": |url| in a new tab next to |opener_id|.
  bool OpenLinkInSplit(int opener_id, const std::string& url);
  // Session restore (OpenInitialTabs): pairs by their saved numbers.
  void NoteRestoredSplit(int tab_id, const RestoredTab& restored);
  void RestoreSplits();
  // A tab dragged from the tab list over the page area (split.dragOver /
  // split.dragEnd): -1 left, 1 right, 0 no drop zone.
  int SplitDragOver(int tab_id, int x_dip, int y_dip);
  bool SplitDragEnd(int tab_id, bool drop);
  tabs::SplitPairs split_;
  std::unique_ptr<platform::SplitBackdrop> split_backdrop_;
  std::map<int, int> split_last_index_;  // Pair tabs' strip indices at the last normalize.
  std::vector<tabs::SplitPairs::SavedTab> split_restored_;
  int split_anchor_ = 0;
  int split_drop_tab_ = 0;
  int split_drop_zone_ = 0;
  uint32_t split_accent_ = 0;  // 0: from the theme's darkness.
  bool split_shown_ = false;
  bool split_ratio_dirty_ = false;
  int split_opened_ = 0;  // Tests.
  std::string split_state_sent_;  // The last "split.state" event (JSON), sent again only when it changes.
  // Link preview (Shift+click by default, setting tabs.linkPreview): a
  // floating card over the page area with a real page (same profile, Shields)
  // and its own small chrome page (veyra://preview/). Esc or a click outside
  // closes it; "Open as tab" / "Open in split view" keep the page.
  friend class LinkPreview;
  bool HandlePreviewCommand(const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                            CefRefPtr<Callback> callback);
  // The setting: "shift" (default), "alt", "longpress", "off".
  std::string LinkPreviewMode() const;
  // Opens |url| from |opener_id|'s page in the preview; false if it cannot.
  bool OpenLinkPreview(int opener_id, const std::string& url);
  void CloseLinkPreview(bool animate);
  // The preview's page as a tab (|split|: next to its opener, in a split view).
  void OpenLinkPreviewAsTab(bool split);
  void LayoutLinkPreview();
  // The renderer's watch reported an Alt+click / long press on a link.
  void OnLinkPreviewReport(CefRefPtr<CefBrowser> browser, CefRefPtr<CefProcessMessage> message);
  // A link preview setting change reaches the pages' renderer watches.
  void OnLinkPreviewPrefChanged();
  // From LinkPreview: it finished (its browsers close) / its last browser closed.
  void OnLinkPreviewFinished(LinkPreview* preview);
  void OnLinkPreviewGone(LinkPreview* preview);
  // CanClose: every preview closes at once; true when none is left.
  bool TryCloseLinkPreviews();
  CefRefPtr<LinkPreview> link_preview_;
  std::vector<CefRefPtr<LinkPreview>> link_previews_closing_;  // Finished, browsers still closing.
  int link_previews_opened_ = 0;  // Tests.
  int64_t link_preview_menu_ms_ = 0;  // A context menu command ran (its "new window" is not a Shift+click).
  // ---- WS-002 Spaces and TAB-013 tidy (app/core/veyra_window_spaces.cc, docs/bridge/spaces.md). strip_ holds
  // the shown space's tabs; the other spaces' tabs wait in their own strips, hidden (lazy once they sleep). With
  // one space nothing is parked and the window works as before.
  struct ParkedSpace {
    tabs::TabStripModel strip;
    int active_id = 0;  // Shown again with the space.
  };
  std::map<std::string, ParkedSpace, std::less<>> parked_spaces_;
  std::string active_space_ = spaces::kDefaultSpaceId;
  std::vector<spaces::Space> space_list_ = spaces::DefaultSpaces();  // The profile's list (pref spaces.list).
  std::string spaces_state_sent_;  // The last "spaces.state" (sent again only when it changes).
  bool auto_close_timer_ = false;
  int auto_closed_ = 0;  // Tests.
  bool HandleSpacesCommand(const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                           CefRefPtr<Callback> callback);
  void LoadSpaceList();
  void OnSpaceListChanged();  // The pref changed (here, in another window, or by sync).
  void SaveSpaceList(const std::vector<spaces::Space>& list);
  std::string ResolveSpace(std::string_view id) const;  // A listed space, else the first one.
  std::string NewWindowSpace() const;                    // The space a new window shows.
  bool SwitchSpace(const std::string& id, int activate_id = 0);
  bool SwitchSpaceBy(int delta);
  bool MoveTabsToSpace(const std::vector<int>& ids, const std::string& space);
  bool DeleteSpace(const std::string& id, const std::string& move_to, bool close_tabs);
  tabs::TabStripModel* StripOfTab(int id);
  tabs::TabStripModel* StripOfGroup(int group_id);
  tabs::TabStripModel& StripOfSpace(const std::string& space);  // Parks an empty one if needed.
  std::string SpaceOfStrip(const tabs::TabStripModel* strip) const;
  bool InAnyStrip(int id) const;
  void PushSpacesState();
  void NoteTabUsed(int id);
  std::vector<spaces::TidyTab> TidyTabs(const tabs::TabStripModel& strip) const;  // Strip order.
  bool SortTabs(spaces::SortMode mode);
  CefRefPtr<CefDictionaryValue> CleanupData(int days) const;
  int CloseTabsQuietly(const std::vector<int>& ids);
  void ScheduleAutoClose();
  void RunAutoClose();
  static int64_t WallNowMs();

  IMPLEMENT_REFCOUNTING(VeyraWindow);
};

}  // namespace veyra
