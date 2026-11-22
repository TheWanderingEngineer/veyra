// "network" feature: the OS's internet connectivity for the sidebar's offline
// indicator (UI-042). Platform code: app/platform/network_status.h.
//
// Bridge (docs/bridge/network.md):
//   network.status {} -> {online: bool, known: bool}   callers: sidebar
//   event network.changed {online: bool}                 on every change

#include "app/features/feature.h"
#include "app/platform/network_status.h"
#include "include/base/cef_logging.h"

namespace veyra {
namespace {

class NetworkFeature : public Feature {
 public:
  std::string_view name() const override { return "network"; }

  void Start(FeatureHost& host) override {
    host_ = &host;
    platform::StartConnectivityMonitor([this](bool online) {
      if (known_ && online == online_) return;
      known_ = true;
      online_ = online;
      LOG(WARNING) << "Network connectivity: "
                   << (online ? "online" : "offline");
      CefRefPtr<CefDictionaryValue> data = CefDictionaryValue::Create();
      data->SetBool("online", online);
      if (host_) host_->Broadcast("network.changed", data);
    });
  }

  void Shutdown() override {
    platform::StopConnectivityMonitor();
    host_ = nullptr;
  }

  void HandleCommand(const BridgeRequest& request,
                     BridgeCallback callback) override {
    if (request.cmd != "network.status") {
      ReplyError(callback, 404, "unknown command");
      return;
    }
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    out->SetBool("online", !known_ || online_);
    out->SetBool("known", known_);
    ReplyDictionary(callback, out);
  }

 private:
  FeatureHost* host_ = nullptr;
  bool known_ = false;
  bool online_ = true;
};

}  // namespace

VEYRA_REGISTER_FEATURE(NetworkFeature);

}  // namespace veyra
