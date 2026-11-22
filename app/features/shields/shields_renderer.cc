#include "app/features/shields/shields_renderer.h"

#include <string>

#include "app/services/shields/shields_service.h"

namespace veyra {
namespace {

constexpr char kGpcSwitch[] = "veyra-gpc";

// Accessor property on Navigator.prototype, like a native attribute.
constexpr char kGpcScript[] = R"JS((() => {
  try {
    const d = Object.getOwnPropertyDescriptor(Navigator.prototype, 'globalPrivacyControl');
    if (d && !d.configurable) return;
    Object.defineProperty(Navigator.prototype, 'globalPrivacyControl', {
      get: Object.getOwnPropertyDescriptor({ get globalPrivacyControl() { return true; } },
                                           'globalPrivacyControl').get,
      enumerable: true,
      configurable: true,
    });
  } catch (e) {}
})();)JS";

bool IsWebFrameUrl(const std::string& url) {
  return url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0 ||
         url == "about:blank" || url == "about:srcdoc";
}

}  // namespace

void AppendShieldsChildSwitches(CefRefPtr<CefCommandLine> command_line) {
  if (!command_line) return;
  if (command_line->GetSwitchValue("type").ToString() != "renderer") return;
  if (shields::ShieldsService::Get().renderer_gpc()) command_line->AppendSwitch(kGpcSwitch);
}

void InstallShieldsRendererHooks(CefRefPtr<CefFrame> frame,
                                 CefRefPtr<CefV8Context> context) {
  static const bool gpc =
      CefCommandLine::GetGlobalCommandLine()->HasSwitch(kGpcSwitch);
  if (!gpc || !frame || !context) return;
  if (!IsWebFrameUrl(frame->GetURL().ToString())) return;
  CefRefPtr<CefV8Value> result;
  CefRefPtr<CefV8Exception> exception;
  context->Eval(kGpcScript, CefString(), 0, result, exception);
}

}  // namespace veyra
