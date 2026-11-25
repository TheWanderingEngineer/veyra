#include "app/features/privacy/privacy_request_handler.h"

#include <thread>

#include "app/features/privacy/core/privacy_policy.h"
#include "app/platform/shell_integration.h"
#include "include/base/cef_logging.h"

#if defined(OS_WIN)
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#endif

namespace veyra {
namespace {

using privacy::ProtocolAction;

const char* ActionName(ProtocolAction action) {
  switch (action) {
    case ProtocolAction::kBlock:
      return "block";
    case ProtocolAction::kChromiumPrompt:
      return "chromium-prompt";
    default:
      return "veyra-prompt";
  }
}

// The confirmation's question (ConfirmAndLaunchExternal, both platforms).
std::string ExternalLaunchQuestion(const std::string& origin, const std::string& url) {
  const std::string scheme = privacy::SchemeOf(url);
  const std::string app = scheme == "mailto" ? "your email app" : "your news reader";
  const std::string who = origin.empty() ? std::string("A page") : origin;
  return who + " wants to open " + app + " with this link:\n\n" + url.substr(0, 300) +
         (url.size() > 300 ? "..." : "") + "\n\nOpen it?";
}

#if defined(OS_WIN)
// One confirmation at a time (Windows message box, ConfirmAndLaunchExternal).
std::atomic<bool> g_prompt_open{false};

std::wstring Wide(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring out(static_cast<size_t>(n > 0 ? n : 0), L'\0');
  if (n > 0) {
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
  }
  return out;
}
#endif

}  // namespace

PrivacyRequestHandler::PrivacyRequestHandler(std::shared_ptr<PrivacyIoState> state)
    : state_(std::move(state)) {}

CefResourceRequestHandler::ReturnValue PrivacyRequestHandler::OnBeforeResourceLoad(
    CefRefPtr<CefBrowser> browser,
    CefRefPtr<CefFrame> frame,
    CefRefPtr<CefRequest> request,
    CefRefPtr<CefCallback> callback) {
  const auto mode = static_cast<privacy::ReferrerMode>(state_->referrer_mode.load());
  if (mode == privacy::ReferrerMode::kChromium) return RV_CONTINUE;
  const std::string referrer = request->GetReferrerURL().ToString();
  if (referrer.empty()) return RV_CONTINUE;
  const privacy::ReferrerDecision d = privacy::CapReferrer(
      mode, referrer, static_cast<privacy::RefPolicy>(request->GetReferrerPolicy()),
      request->GetURL().ToString());
  if (d.change) {
    request->SetReferrer(d.referrer, static_cast<cef_referrer_policy_t>(d.policy));
  }
  return RV_CONTINUE;
}

void PrivacyRequestHandler::OnProtocolExecution(CefRefPtr<CefBrowser> browser,
                                                CefRefPtr<CefFrame> frame,
                                                CefRefPtr<CefRequest> request,
                                                bool& allow_os_execution) {
  const std::string url = request->GetURL().ToString();
  const std::string scheme = privacy::SchemeOf(url);
  const ProtocolAction action = privacy::ClassifyExternalProtocol(url);
  // Requests without a tab (service workers, CefURLRequest) never launch
  // anything: there is nobody to ask.
  const bool from_page = browser && frame;
  // Only the scheme is logged: URLs stay out of the default log (REL-007).
  LOG(WARNING) << "privacy: external protocol \"" << scheme << "\": " << ActionName(action)
               << (from_page ? "" : " (no page: blocked)");
  if (state_->test_mode.load()) {
    // Tests never hand anything to the OS (no app may start on the desktop).
    std::lock_guard<std::mutex> lock(state_->mutex);
    state_->protocol_log.push_back(scheme + " " + ActionName(action));
    allow_os_execution = false;
    return;
  }
  switch (action) {
    case ProtocolAction::kBlock:
      allow_os_execution = false;
      break;
    case ProtocolAction::kChromiumPrompt:
      // Chromium's ExternalProtocolHandler then asks "Open <app>?" (with
      // "Always allow <site> to open links of this type"), and refuses
      // launches without a user gesture after the first one, from sandboxed
      // frames and from fenced frames.
      allow_os_execution = from_page;
      break;
    case ProtocolAction::kVeyraPrompt:
      // Chromium would launch these without asking (its hard-coded allow
      // list): Veyra asks first, and launches itself.
      allow_os_execution = false;
      if (from_page) ConfirmAndLaunchExternal(privacy::OriginOf(frame->GetURL().ToString()), url);
      break;
  }
}

void ConfirmAndLaunchExternal(const std::string& origin, const std::string& url) {
  if (!privacy::IsLaunchableUrl(url)) {
    LOG(WARNING) << "privacy: external link refused (not a plain mailto/news URL)";
    return;
  }
#if defined(OS_WIN)
  bool expected = false;
  if (!g_prompt_open.compare_exchange_strong(expected, true)) {
    LOG(WARNING) << "privacy: external link ignored (a confirmation is already open)";
    return;
  }
  // A plain message box on its own thread: it never blocks Chromium's UI
  // thread (a nested modal loop there would stall every window), and
  // MessageBoxW needs no common-controls manifest.
  std::thread([origin, url] {
    const std::string scheme = privacy::SchemeOf(url);
    const std::string text = ExternalLaunchQuestion(origin, url);
    const int answer = MessageBoxW(nullptr, Wide(text).c_str(), L"Open external app? - Veyra",
                                   MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION |
                                       MB_SETFOREGROUND | MB_TASKMODAL);
    if (answer == IDYES) {
      const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
      const HINSTANCE result =
          ShellExecuteW(nullptr, L"open", Wide(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
      if (reinterpret_cast<INT_PTR>(result) <= 32) {
        LOG(WARNING) << "privacy: no app opened the " << scheme << " link";
      }
      if (SUCCEEDED(com)) CoUninitialize();
    }
    g_prompt_open.store(false);
  }).detach();
#elif defined(OS_MAC)
  // A sheet on the front window (or a plain alert without one), answered
  // asynchronously; the system's handler opens the link on "Open".
  if (!platform::ConfirmAndOpenExternalUrl("Open external app?", ExternalLaunchQuestion(origin, url),
                                           url)) {
    LOG(WARNING) << "privacy: external link ignored (a confirmation is already open)";
  }
#else
  (void)origin;
  LOG(WARNING) << "privacy: external link blocked (confirmation not available on this platform)";
#endif
}

}  // namespace veyra
