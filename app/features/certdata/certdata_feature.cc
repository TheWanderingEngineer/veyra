// "certdata" feature (PRIV-004; docs/bridge/certdata.md): keeps the
// process-wide CertDataUpdater running while this profile runs and answers
//   certdata.status  {}  -> CertDataStatus (certdata_updater.h)
// for veyra://settings.

#include "app/features/certdata/certdata_updater.h"
#include "app/features/feature.h"

namespace veyra {
namespace {

class CertDataFeature : public Feature {
 public:
  std::string_view name() const override { return "certdata"; }

  void Start(FeatureHost&) override {
    CertDataUpdater::Get().AddUser();
    started_ = true;
  }

  void Shutdown() override {
    if (started_) CertDataUpdater::Get().RemoveUser();
    started_ = false;
  }

  bool AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const override {
    return page_host == "settings" && cmd == "certdata.status";
  }

  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override {
    if (request.cmd == "certdata.status") {
      ReplyDictionary(callback, CertDataUpdater::Get().Status());
    } else {
      ReplyError(callback, 404, "unknown command");
    }
  }

 private:
  bool started_ = false;
};

}  // namespace

VEYRA_REGISTER_FEATURE(CertDataFeature);

}  // namespace veyra
