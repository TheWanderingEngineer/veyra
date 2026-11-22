// The privacy feature's CefResourceRequestHandler (IO thread), chained with
// the other features' handlers (CombineResourceRequestHandlers):
//   - PRIV-014: caps the referrer of every request (privacy::CapReferrer);
//   - SEC-024: decides what happens with URLs of schemes Chromium cannot load
//     itself (mailto:, zoommtg:, ms-settings:, ...): blocked, handed to
//     Chromium's "Open <app>?" prompt, or confirmed by Veyra first.
// One instance per profile, shared by every window of that profile (private
// windows included).

#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "include/cef_resource_request_handler.h"

namespace veyra {

// State the UI thread writes and the IO thread reads.
struct PrivacyIoState {
  std::atomic<int> referrer_mode{1};  // privacy::ReferrerMode
  // --veyra-privacy-test: never hand anything to the OS, record decisions.
  std::atomic<bool> test_mode{false};
  std::mutex mutex;
  std::vector<std::string> protocol_log;  // "<scheme> <action>" (test mode)
};

class PrivacyRequestHandler : public CefResourceRequestHandler {
 public:
  explicit PrivacyRequestHandler(std::shared_ptr<PrivacyIoState> state);

  ReturnValue OnBeforeResourceLoad(CefRefPtr<CefBrowser> browser,
                                   CefRefPtr<CefFrame> frame,
                                   CefRefPtr<CefRequest> request,
                                   CefRefPtr<CefCallback> callback) override;
  void OnProtocolExecution(CefRefPtr<CefBrowser> browser,
                           CefRefPtr<CefFrame> frame,
                           CefRefPtr<CefRequest> request,
                           bool& allow_os_execution) override;

 private:
  std::shared_ptr<PrivacyIoState> state_;
  IMPLEMENT_REFCOUNTING(PrivacyRequestHandler);
};

// SEC-024, schemes Chromium would launch without asking (mailto:, news:,
// snews:): asks the user in a native dialog on its own thread (never blocks
// the UI thread) and, on "Yes", opens |url| with the OS handler. At most one
// dialog at a time; requests while one is open are dropped. |origin| is the
// requesting page's origin (shown in the dialog). Not available on macOS yet:
// such links are blocked there.
void ConfirmAndLaunchExternal(const std::string& origin, const std::string& url);

}  // namespace veyra
