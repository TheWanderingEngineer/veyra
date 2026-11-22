// "about" feature: version information for the settings page's About section
// and for bug reports. Also the smallest working example of a feature.
//
// Bridge (docs/bridge/about.md):
//   about.version {} -> {veyra, cef, chromium}   callers: sidebar, veyra://settings, veyra://newtab

#include "app/features/feature.h"
#include "app/platform/update_platform.h"
#include "app/services/update/update_policy.h"
#include "include/cef_version.h"
#include "veyra_build_config.h"  // VEYRA_VERSION: project(VERSION) in CMakeLists.txt (UPD-008)

namespace veyra {
namespace {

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
    // The update test hook may override it (development builds only).
    out->SetString("veyra", update::RunningVersion(VEYRA_VERSION, platform::ExecutablePath(),
                                                   VEYRA_UPDATE_TEST_HOOKS != 0));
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
