// "update" feature (UPD-001, UPD-006; docs/bridge/update.md): the bridge
// commands of the process-wide UpdateClient for one profile, and its
// update.changed events for that profile's windows.
//
//   update.status        {}                       -> UpdateStatus
//   update.check         {}                       -> UpdateStatus | 409 reason
//   update.restart       {}                       -> {ok} | 409
//   update.setChannel    {channel: stable|dev}    -> UpdateStatus
//   update.setFeedUrl    {url: string ≤ 512}      -> UpdateStatus | 400 | 409
//   update.setAutoCheck  {enabled: bool}          -> UpdateStatus
// Callers: the sidebar and veyra://settings.

#include "app/features/feature.h"
#include "app/features/update/update_client.h"
#include "app/services/update/manifest.h"

namespace veyra {
namespace {

constexpr size_t kMaxUrlLength = 512;

class UpdateFeature : public Feature, public UpdateClient::Listener {
 public:
  std::string_view name() const override { return "update"; }

  void Start(FeatureHost& host) override {
    host_ = &host;
    UpdateClient::Get().AddListener(this);
  }

  void Shutdown() override {
    UpdateClient::Get().RemoveListener(this);
    host_ = nullptr;
  }

  void OnUpdateStatusChanged(CefRefPtr<CefDictionaryValue> status) override {
    if (host_) host_->Broadcast("update.changed", status);
  }

  bool AllowCommandFromPage(std::string_view page_host,
                            std::string_view cmd) const override {
    return page_host == "settings" && cmd.substr(0, 7) == "update.";
  }

  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override {
    UpdateClient& client = UpdateClient::Get();
    const std::string& cmd = request.cmd;
    const CefRefPtr<CefDictionaryValue>& args = request.args;
    std::string why;
    if (cmd == "update.status") {
      ReplyDictionary(callback, client.Status());
    } else if (cmd == "update.check") {
      if (!client.CheckNow(&why)) {
        ReplyError(callback, 409, why);
        return;
      }
      ReplyDictionary(callback, client.Status());
    } else if (cmd == "update.restart") {
      if (!client.Restart(&why)) {
        ReplyError(callback, 409, why);
        return;
      }
      ReplyOk(callback);
    } else if (cmd == "update.setChannel") {
      const auto channel = args->GetType("channel") == VTYPE_STRING
                               ? update::ParseChannel(args->GetString("channel").ToString())
                               : std::nullopt;
      if (!channel) {
        ReplyError(callback, 400, "expected {channel: \"stable\" | \"dev\"}");
        return;
      }
      client.SetChannel(*channel);
      ReplyDictionary(callback, client.Status());
    } else if (cmd == "update.setFeedUrl") {
      if (args->GetType("url") != VTYPE_STRING) {
        ReplyError(callback, 400, "expected {url: string}");
        return;
      }
      const std::string url = args->GetString("url").ToString();
      if (url.size() > kMaxUrlLength) {
        ReplyError(callback, 400, "address too long");
        return;
      }
      if (!client.SetFeedUrl(url, &why)) {
        ReplyError(callback, update::IsValidFeedUrl(url) ? 409 : 400, why);
        return;
      }
      ReplyDictionary(callback, client.Status());
    } else if (cmd == "update.setAutoCheck") {
      if (args->GetType("enabled") != VTYPE_BOOL) {
        ReplyError(callback, 400, "expected {enabled: boolean}");
        return;
      }
      client.SetAutoCheck(args->GetBool("enabled"));
      ReplyDictionary(callback, client.Status());
    } else {
      ReplyError(callback, 404, "unknown command");
    }
  }

 private:
  FeatureHost* host_ = nullptr;
};

}  // namespace

VEYRA_REGISTER_FEATURE(UpdateFeature);

}  // namespace veyra
