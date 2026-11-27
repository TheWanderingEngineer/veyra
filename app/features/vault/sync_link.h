// AccountLink (app/features/vault/core/account_link.h) over the process-wide Veyra Sync engine
// (app/features/sync/sync_service.h): account, device, ARKs of the current and previous epoch, the device's bearer
// tokens, device names, the metered state, and change notifications. Also installs the rotation hook into the sync
// engine (VAULT_SPEC §11.2). UI thread only. Covers: VLT-001, VLT-019

#pragma once

#include <map>
#include <set>
#include <string>

#include "app/features/sync/core/engine.h"
#include "app/features/vault/core/account_link.h"

namespace veyra::vault {

class SyncLink : public AccountLink, public sync::Engine::Observer {
 public:
  explicit SyncLink(sync::Engine* engine);
  ~SyncLink() override;

  // Forwards rotations of this device to |hook| (the Vault engine). Null removes it.
  void SetRotationHook(RotationHook* hook);
  // The sync engine is about to go away (app quit): no calls into it afterwards.
  void Detach();

  // AccountLink
  AccountInfo Info() const override;
  std::optional<Bytes> Ark(uint32_t epoch) const override;
  void Token(std::function<void(const std::string& err_code, const std::string& token)> done) override;
  void ForgetToken() override;
  std::map<std::string, std::string> DeviceNames() const override { return names_; }
  bool Metered() const override;
  bool MeteredPauseAll() const override;
  void AddObserver(AccountLink::Observer* o) override { observers_.insert(o); }
  void RemoveObserver(AccountLink::Observer* o) override { observers_.erase(o); }

  // sync::Engine::Observer
  void OnSyncChanged() override;
  void OnDevicesChanged() override;

 private:
  void RefreshDevices();

  sync::Engine* engine_;
  std::set<AccountLink::Observer*> observers_;
  std::map<std::string, std::string> names_;
  // What observers saw last (account changes are reported only when something they use changed).
  std::string last_key_;
  bool last_metered_ = false;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

}  // namespace veyra::vault
