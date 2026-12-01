// "network" feature: the OS's internet connectivity for the sidebar's offline
// indicator (UI-042). Platform code: app/platform/network_status.h.
//
// Bridge (docs/bridge/network.md):
//   network.status {} -> {online: bool, known: bool}   callers: sidebar
//   event network.changed {online: bool}                 on every change
//
// Profiles (ADR-0011): every loaded profile runs its own instance, but the
// OS monitor is one per process (platform::StartConnectivityMonitor). So the
// monitor and the last known state live in a small process-wide hub: started
// with the first instance, stopped with the last, and every change is
// broadcast by every instance to its own profile's windows.
//
// Test builds: --veyra-test-network-offline reports "offline" whatever the OS
// says and starts no OS monitor (tests/window/footer_e2e.ps1: the sidebar's
// Offline pill without touching the machine's network).

#include <algorithm>
#include <vector>

#include "app/features/feature.h"
#include "app/platform/network_status.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "veyra_build_config.h"

namespace veyra {
namespace {

class NetworkFeature;

#if VEYRA_TEST_HOOKS  // Test builds only (audit F7).
constexpr char kTestOfflineSwitch[] = "veyra-test-network-offline";
#endif

// UI thread only.
struct ConnectivityHub {
  std::vector<NetworkFeature*> instances;
  bool known = false;
  bool online = true;
};

ConnectivityHub& Hub() {
  static ConnectivityHub* hub = new ConnectivityHub();  // Lives until exit.
  return *hub;
}

class NetworkFeature : public Feature {
 public:
  std::string_view name() const override { return "network"; }

  void Start(FeatureHost& host) override {
    host_ = &host;
    ConnectivityHub& hub = Hub();
    hub.instances.push_back(this);
    if (hub.instances.size() > 1) return;  // The monitor already runs.
#if VEYRA_TEST_HOOKS
    CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
    if (cl && cl->HasSwitch(kTestOfflineSwitch)) {
      hub.known = true;
      hub.online = false;
      return;
    }
#endif
    platform::StartConnectivityMonitor([](bool online) {
      ConnectivityHub& h = Hub();
      if (h.known && online == h.online) return;
      h.known = true;
      h.online = online;
      LOG(WARNING) << "Network connectivity: "
                   << (online ? "online" : "offline");
      for (NetworkFeature* f : h.instances) f->BroadcastStatus();
    });
  }

  void Shutdown() override {
    ConnectivityHub& hub = Hub();
    hub.instances.erase(
        std::remove(hub.instances.begin(), hub.instances.end(), this),
        hub.instances.end());
    if (hub.instances.empty()) {
      platform::StopConnectivityMonitor();
      hub.known = false;
      hub.online = true;
    }
    host_ = nullptr;
  }

  void HandleCommand(const BridgeRequest& request,
                     BridgeCallback callback) override {
    if (request.cmd != "network.status") {
      ReplyError(callback, 404, "unknown command");
      return;
    }
    const ConnectivityHub& hub = Hub();
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    out->SetBool("online", !hub.known || hub.online);
    out->SetBool("known", hub.known);
    ReplyDictionary(callback, out);
  }

  void BroadcastStatus() {
    if (!host_) return;
    CefRefPtr<CefDictionaryValue> data = CefDictionaryValue::Create();
    data->SetBool("online", Hub().online);
    host_->Broadcast("network.changed", data);
  }

 private:
  FeatureHost* host_ = nullptr;
};

}  // namespace

VEYRA_REGISTER_FEATURE(NetworkFeature);

}  // namespace veyra
