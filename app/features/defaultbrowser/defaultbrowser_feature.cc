// "defaultbrowser" feature: the Settings > Default browser row (ONB-002).
// Windows 11 does not let apps make themselves the default browser, so
// "Make default" opens Settings > Apps > Default apps on Veyra's page, where
// the user confirms. The state is read from the user's UserChoice keys each
// time the page asks (it re-asks when it gets the focus back).
//
// Bridge (docs/bridge/defaultbrowser.md), veyra://settings only:
//   defaultbrowser.getState {} -> {supported, installed, registered, state, isDefault}
//   defaultbrowser.openSettings {} -> {ok: true}   (409 if not registered)

#include "app/features/defaultbrowser/defaultbrowser.h"
#include "app/features/feature.h"
#include "app/platform/shell_integration.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"

namespace veyra {
namespace {

class DefaultBrowserFeature : public Feature {
 public:
  std::string_view name() const override { return "defaultbrowser"; }

  bool AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const override {
    return page_host == "settings" &&
           (cmd == "defaultbrowser.getState" || cmd == "defaultbrowser.openSettings");
  }

  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override {
    if (request.cmd == "defaultbrowser.getState") {
      ReplyDictionary(callback, StateValue(defaultbrowser::CurrentStatus()));
    } else if (request.cmd == "defaultbrowser.openSettings") {
      OpenSettings(callback);
    } else {
      ReplyError(callback, 404, "unknown command");
    }
  }

 private:
  static CefRefPtr<CefDictionaryValue> StateValue(const defaultbrowser::Status& s) {
    CefRefPtr<CefDictionaryValue> v = CefDictionaryValue::Create();
    v->SetBool("supported", s.supported);
    v->SetBool("installed", s.installed);
    v->SetBool("registered", s.registered);
    v->SetString("state", shell::DefaultStateName(s.state));
    v->SetBool("isDefault", s.state == shell::DefaultState::kDefault);
    return v;
  }

  static void OpenSettings(BridgeCallback callback) {
    const defaultbrowser::Status s = defaultbrowser::CurrentStatus();
    if (!s.supported || !s.registered) {
      ReplyError(callback, 409, "Veyra is not registered with Windows: install it first");
      return;
    }
#if VEYRA_TEST_HOOKS
    if (CefCommandLine::GetGlobalCommandLine()->HasSwitch(defaultbrowser::kDryRunSwitch)) {
      LOG(WARNING) << "defaultbrowser: dry run, would open " << shell::kDefaultAppsUri;
      ReplyOk(callback);
      return;
    }
#endif
    if (!platform::OpenDefaultAppsSettings()) {
      ReplyError(callback, 500, "Windows Settings could not be opened");
      return;
    }
    ReplyOk(callback);
  }
};

}  // namespace

VEYRA_REGISTER_FEATURE(DefaultBrowserFeature);

}  // namespace veyra
