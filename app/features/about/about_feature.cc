// "about" feature: version information for the settings page's About section
// and for bug reports. Also the smallest working example of a feature.
//
// Bridge (docs/bridge/about.md):
//   about.version {} -> {veyra, cef, chromium}   callers: sidebar, veyra://settings, veyra://newtab

#include "app/features/feature.h"
#include "include/cef_version.h"

namespace veyra {
namespace {

#ifndef VEYRA_VERSION
#define VEYRA_VERSION "0.1.0"
#endif

class AboutFeature : public Feature {
 public:
  std::string_view name() const override { return "about"; }

  bool AllowCommandFromPage(std::string_view page_host,
                            std::string_view cmd) const override {
    return (page_host == "settings" || page_host == "newtab") &&
           cmd == "about.version";
  }

  void HandleCommand(const BridgeRequest& request,
                     BridgeCallback callback) override {
    if (request.cmd != "about.version") {
      ReplyError(callback, 404, "unknown command");
      return;
    }
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    out->SetString("veyra", VEYRA_VERSION);
    out->SetString("cef", CEF_VERSION);
    out->SetString("chromium", std::to_string(CHROME_VERSION_MAJOR) + "." +
                                   std::to_string(CHROME_VERSION_MINOR) + "." +
                                   std::to_string(CHROME_VERSION_BUILD) + "." +
                                   std::to_string(CHROME_VERSION_PATCH));
    ReplyDictionary(callback, out);
  }
};

}  // namespace

VEYRA_REGISTER_FEATURE(AboutFeature);

}  // namespace veyra
