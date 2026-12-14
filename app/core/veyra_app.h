// Application object used in every Veyra process (browser, renderer, GPU, ...).
// Covers: ARC-001, ARC-004 (veyra:// scheme registration), ARC-005 (bridge)

#pragma once

#include "include/cef_app.h"
#include "include/wrapper/cef_message_router.h"

#include <map>
#include <string>

namespace veyra {

// extra_info key carrying the URL of the tab an extension popup was opened for.
inline constexpr char kPopupForTabKey[] = "veyra_popup_for_tab";
// extra_info key marking a Chrome-style tab (macOS: PRIV-023's guard is for
// Alloy-style browsers only, media_devices_renderer.h).
inline constexpr char kChromeTabKey[] = "veyra_chrome_tab";

// Exit code the entry point returns after CefShutdown (0 by default). Test
// switches such as --veyra-profile-test report a failure through it.
void SetBrowserExitCode(int code);
int BrowserExitCode();

// Browsers that belong to no window: a feature's hidden helper browser (the
// ambient player's YouTube host, app/features/ambient/youtube_host.h). They
// close when their feature shuts down, which takes a few turns of the message
// loop, and CEF must not shut down with a live browser: the app quits only
// after the last one is gone (VeyraWindow::QuitIfIdle). UI thread.
void BackgroundBrowserOpened();
// From its OnBeforeClose. Quits the app if that was all it waited for.
void BackgroundBrowserClosed();
int BackgroundBrowserCount();
// For VeyraWindow::QuitIfIdle: true while the quit has to wait for such a
// browser. The wait is limited: a browser that has not closed after a few
// seconds no longer holds up the exit (QuitIfIdle is called again and CEF
// destroys what is left at shutdown).
bool WaitForBackgroundBrowsers();

class VeyraApp : public CefApp,
                 public CefBrowserProcessHandler,
                 public CefRenderProcessHandler {
 public:
  VeyraApp() = default;
  VeyraApp(const VeyraApp&) = delete;
  VeyraApp& operator=(const VeyraApp&) = delete;

  // CefApp
  void OnBeforeCommandLineProcessing(
      const CefString& process_type,
      CefRefPtr<CefCommandLine> command_line) override;
  void OnRegisterCustomSchemes(
      CefRawPtr<CefSchemeRegistrar> registrar) override;
  CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override {
    return this;
  }
  CefRefPtr<CefRenderProcessHandler> GetRenderProcessHandler() override {
    return this;
  }

  // CefBrowserProcessHandler
  void OnRegisterCustomPreferences(
      cef_preferences_type_t type,
      CefRawPtr<CefPreferenceRegistrar> registrar) override;
  void OnContextInitialized() override;
  CefRefPtr<CefClient> GetDefaultClient() override;
  void OnBeforeChildProcessLaunch(
      CefRefPtr<CefCommandLine> command_line) override;
  // A second veyra.exe with the same user data root handed over its command
  // line (single instance; app/features/defaultbrowser/defaultbrowser.h).
  bool OnAlreadyRunningAppRelaunch(
      CefRefPtr<CefCommandLine> command_line,
      const CefString& current_directory) override;

  // CefRenderProcessHandler
  void OnWebKitInitialized() override;
  CefRefPtr<CefLoadHandler> GetLoadHandler() override;
  void OnBrowserCreated(CefRefPtr<CefBrowser> browser,
                        CefRefPtr<CefDictionaryValue> extra_info) override;
  void OnBrowserDestroyed(CefRefPtr<CefBrowser> browser) override;
  void OnContextCreated(CefRefPtr<CefBrowser> browser,
                        CefRefPtr<CefFrame> frame,
                        CefRefPtr<CefV8Context> context) override;
  void OnContextReleased(CefRefPtr<CefBrowser> browser,
                         CefRefPtr<CefFrame> frame,
                         CefRefPtr<CefV8Context> context) override;
  bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
                                CefRefPtr<CefFrame> frame,
                                CefProcessId source_process,
                                CefRefPtr<CefProcessMessage> message) override;
  // TAB-016: tells the browser whether an editable element has the focus.
  void OnFocusedNodeChanged(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                            CefRefPtr<CefDOMNode> node) override;

 private:
  // Renderer only: browser id -> the last editable-focus state sent.
  std::map<int, bool> edit_focus_;
  // Renderer side of the UI bridge. Only created in renderer processes.
  CefRefPtr<CefMessageRouterRendererSide> renderer_router_;
  // Renderer only: forces web frames' script contexts (tab audio, TAB-005).
  CefRefPtr<CefLoadHandler> renderer_load_handler_;
  // Renderer only: extension popup browser id -> owner tab URL.
  std::map<int, std::string> popup_tabs_;

  IMPLEMENT_REFCOUNTING(VeyraApp);
};

}  // namespace veyra
