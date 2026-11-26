// Process-wide Veyra Sync service: the one sync Engine of this install (one account per install,
// docs/SYNC_ACCOUNTS_SPEC.md A), with its CEF Env/Transport. Like UpdateClient, every profile's
// `sync` feature registers as a listener: it attaches that profile's adapters and forwards
// sync.changed to the profile's windows. The engine starts with the first listener and shuts down
// when the last one leaves (app quit).
//
// Storage: <user data root>/Veyra/sync.db (account and sync state, app/features/sync/core/sync_store.h)
// and the OS keystore (device keys, ARK, vault key; Windows files under <user data root>/Keystore).
// UI thread only. This is the one deliberate process-wide state of a feature: the account belongs to
// the install, not to a profile.

#pragma once

#include <memory>
#include <set>
#include <string>

#include "app/features/sync/core/engine.h"

namespace veyra {
class FeatureHost;
}

namespace veyra::sync {

class CefEnv;
class CefTransport;

class SyncService : public Engine::Observer {
 public:
  class Listener {
   public:
    virtual ~Listener() = default;
    virtual void OnSyncChanged() = 0;
    virtual void OnSyncDevicesChanged() {}
  };

  static SyncService& Get();

  // |profile_dir| is the profile's directory name ("Default", "Profile-work").
  void AddListener(Listener* listener, FeatureHost& host, const std::string& profile_dir);
  void RemoveListener(Listener* listener, const std::string& profile_dir);

  // Null before the first listener.
  Engine* engine() { return engine_.get(); }

  // Engine::Observer
  void OnSyncChanged() override;
  void OnDevicesChanged() override;

 private:
  SyncService();
  ~SyncService() override;
  void Init();

  std::unique_ptr<CefEnv> env_;
  std::unique_ptr<CefTransport> transport_;
  std::unique_ptr<Engine> engine_;
  std::set<Listener*> listeners_;
  bool notify_scheduled_ = false;
};

}  // namespace veyra::sync
