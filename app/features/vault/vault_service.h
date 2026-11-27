// Process-wide Veyra Vault service: the one VaultEngine of this install (one Vault per sync account, shared by every
// profile and window, VLT-001), on the sync engine's account (SyncLink) with its own CEF Env / Transport, local files
// under <user data root>/Veyra/vault. Every profile's "vault" and "stash" features register as listeners and turn
// engine events into bridge events for their windows. The engine follows the sync engine's life (created once the
// sync engine runs, shut down right before it goes). UI thread only.
// Covers: VLT-001, VLT-024, STH-001

#pragma once

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "app/features/vault/core/vault_engine.h"
#include "include/cef_drag_data.h"

namespace veyra::sync {
class CefEnv;
class CefTransport;
class Engine;
}  // namespace veyra::sync

namespace veyra::vault {

class LocalFileIo;
class SyncLink;

class VaultService : public VaultEngine::Observer {
 public:
  static VaultService& Get();

  void AddListener(VaultEngine::Observer* listener);
  void RemoveListener(VaultEngine::Observer* listener);
  // Null while Sync is not running (before it starts, at quit).
  VaultEngine* engine() { return engine_.get(); }

  // ---- drops (VAULT_SPEC 11.6): drag data recorded at OnDragEnter, matched by the page's vault.drop ----
  void RecordDrag(int window_id, int browser_id, bool sidebar, CefRefPtr<CefDragData> data);
  // The recorded drag of that browser (<= 2 minutes old) if it matches |files| (count; names when given). The
  // recorded data is used once.
  bool TakeDrop(int window_id, int browser_id, bool sidebar, const DropExpectation& expected,
                VaultEngine::NativeInput* out);

  // VaultEngine::Observer (fan-out to the listeners)
  void OnVaultStatus(const VaultStatus& status) override;
  void OnVaultChanged(uint64_t seq, const std::vector<std::string>& ids, bool remote) override;
  void OnTransfers(const std::vector<TransferView>& changed, const std::vector<std::string>& removed) override;
  void OnNotice(const Notice& notice) override;
  void OnStashChanged(int count, int64_t next_expiry_ms, uint32_t ttl_seconds) override;

 private:
  VaultService();
  ~VaultService() override;
  void OnSyncEngine(sync::Engine* engine);
  void OnSyncEngineGoing();

  struct Drag {
    int64_t at_ms = 0;
    int window_id = 0;
    int browser_id = 0;
    bool sidebar = false;
    VaultEngine::NativeInput input;
    std::vector<std::string> names;  // file names as the page will see them
  };

  bool hooked_ = false;
  std::unique_ptr<sync::CefEnv> env_;
  std::unique_ptr<sync::CefTransport> transport_;
  std::unique_ptr<LocalFileIo> files_;
  std::unique_ptr<SyncLink> link_;
  std::unique_ptr<VaultEngine> engine_;
  std::set<VaultEngine::Observer*> listeners_;
  std::vector<Drag> drags_;
};

}  // namespace veyra::vault
