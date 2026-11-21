#include "app/core/veyra_app.h"

#include "app/core/ui_scheme.h"
#include "app/core/veyra_window.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {

void VeyraApp::OnBeforeCommandLineProcessing(
    const CefString& process_type,
    CefRefPtr<CefCommandLine> command_line) {
  if (!process_type.empty()) return;  // Browser process only.

  // Privacy defaults that are safe to set in Phase 1 (PRIV-001, PRIV-004).
  // Each one is a switch understood by Chromium; none weakens security.
  // Each entry below was confirmed by the idle NetLog capture
  // (tests/privacy/netlog_idle.ps1) or by name in libcef.dll for CEF 158.
  command_line->AppendSwitch("disable-background-networking");
  command_line->AppendSwitch("no-default-browser-check");
  command_line->AppendSwitch("no-first-run");
  // update.googleapis.com + edgedl.me.gvt1.com component downloads. Re-enable
  // selectively later for CRLSet/Widevine via our own mirror (PRIV-004).
  command_line->AppendSwitch("disable-component-update");
  command_line->AppendSwitch("disable-domain-reliability");
  command_line->AppendSwitch("disable-sync");
  command_line->AppendSwitchWithValue(
      "disable-features",
      "PrivacySandboxSettings4,"
      "BrowsingTopics,"
      "InterestFeedContentSuggestions,"
      "OptimizationHints,"
      "OptimizationHintsFetchingSRP,"
      "MediaRouter,"
      // www.google.com/async/folae (Google "AI Mode" eligibility check).
      "AimEligibilityService,"
      // clients2.google.com/time/1/current (secure network time queries).
      "NetworkTimeServiceQuerying,"
      "SegmentationPlatform");
}

void VeyraApp::OnRegisterCustomSchemes(
    CefRawPtr<CefSchemeRegistrar> registrar) {
  // Called in every process; registration must match everywhere.
  RegisterUiScheme(registrar);
}

void VeyraApp::OnContextInitialized() {
  CEF_REQUIRE_UI_THREAD();
  RegisterUiSchemeHandler();
  VeyraWindow::Create();
}

CefRefPtr<CefClient> VeyraApp::GetDefaultClient() {
  // Used for browsers Chromium creates on its own (e.g. DevTools in some
  // configurations). Veyra windows always supply their own client.
  return nullptr;
}

void VeyraApp::OnWebKitInitialized() {
  renderer_router_ = CefMessageRouterRendererSide::Create(UiBridgeConfig());
}

void VeyraApp::OnContextCreated(CefRefPtr<CefBrowser> browser,
                                CefRefPtr<CefFrame> frame,
                                CefRefPtr<CefV8Context> context) {
  // Only the internal UI origin gets the bridge function. The browser process
  // re-checks the origin of every query (SEC-006, SEC-009).
  if (renderer_router_ && IsUiUrl(frame->GetURL().ToString())) {
    renderer_router_->OnContextCreated(browser, frame, context);
  }
}

void VeyraApp::OnContextReleased(CefRefPtr<CefBrowser> browser,
                                 CefRefPtr<CefFrame> frame,
                                 CefRefPtr<CefV8Context> context) {
  if (renderer_router_) {
    renderer_router_->OnContextReleased(browser, frame, context);
  }
}

bool VeyraApp::OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
                                        CefRefPtr<CefFrame> frame,
                                        CefProcessId source_process,
                                        CefRefPtr<CefProcessMessage> message) {
  return renderer_router_ && renderer_router_->OnProcessMessageReceived(
                                 browser, frame, source_process, message);
}

}  // namespace veyra
