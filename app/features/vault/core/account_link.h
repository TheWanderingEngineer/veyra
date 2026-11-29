// What Veyra Vault needs from Veyra Sync (docs/VAULT_SPEC.md §11.2): the account, the device, the ARK of
// the current and the previous key epoch, bearer tokens (shared with the sync engine's ApiClient), device
// names, the metered-network state, and notifications when any of that changes. Implemented over
// sync::Engine in app/features/vault/sync_link.cc; a fake in tests. Keeps the Vault engine CEF-free and
// independent of the sync engine's internals.
// CONTRACT HEADER (2026-11-27). Main sequence (UI thread) only. Covers: VLT-001, VLT-019

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>

#include "app/features/vault/core/vault_types.h"

namespace veyra::vault {

struct AccountInfo {
  bool signed_in = false;
  std::string server;      // base URL without trailing '/'
  std::string server_id;
  std::string account_id;
  std::string device_id;
  std::string device_name;
  uint32_t epoch = 0;      // current ARK epoch
  bool server_has_vault = false;  // GET /v1/info lists "vault" in features
  // The sync engine finished loading its state: before that, signed_in false means "not known yet" (the Vault
  // must not wipe its local data on a sign-out it only imagined).
  bool ready = true;
  // Sync is enrolled but its keys can't be read from the OS keystore right now (sync::Engine::keys_locked):
  // signed_in is false, yet this is not a sign-out. The Vault waits (state "error"), wiping nothing.
  bool keys_locked = false;
};

class AccountLink {
 public:
  class Observer {
   public:
    virtual ~Observer() = default;
    // Signed in or out, device removed, account deleted, server changed, epoch changed.
    virtual void OnAccountChanged() = 0;
    // The device list (names) changed.
    virtual void OnDevicesChanged() {}
    // The OS reports a (non-)metered network, or Sync's metered mode changed.
    virtual void OnMeteredChanged() {}
  };

  virtual ~AccountLink() = default;
  virtual AccountInfo Info() const = 0;
  // The ARK of |epoch| if this device holds it: the current one, or the previous one kept after a rotation
  // (SYNC_PROTOCOL §3.5/§3.6). Never logged, never stored by the Vault.
  virtual std::optional<Bytes> Ark(uint32_t epoch) const = 0;
  // A valid bearer token (fetched or cached by the sync engine; one per device). |err_code| "" on success,
  // else "network", "device_revoked", "token_expired", ...
  virtual void Token(std::function<void(const std::string& err_code, const std::string& token)> done) = 0;
  // Called after a 401 token_expired so the next Token() fetches a new one.
  virtual void ForgetToken() = 0;
  // device ID -> current name (from the sync engine's cached device list; may be incomplete).
  virtual std::map<std::string, std::string> DeviceNames() const = 0;
  // True while large transfers should wait (metered network per Sync's mode, §11.6).
  virtual bool Metered() const = 0;
  // Sync's mode "none" (nothing on metered networks).
  virtual bool MeteredPauseAll() const = 0;
  virtual void AddObserver(Observer* o) = 0;
  virtual void RemoveObserver(Observer* o) = 0;
};

// Installed into the sync engine (engine_rotation.cc) by the Vault service: called after a rotation's new
// keys are adopted and before the collection resets (§4.2, §11.2). The Vault re-seals its keyring under
// |new_ark| (adding a generation) and calls |done(true)|; done(false) (network, 5xx) keeps the rotation
// pending, retried at the sync engine's next key check. Must be idempotent: a keyring already at |new_epoch|,
// no keyring yet (404: the Vault was never used), or a server without the Vault are successes without writing.
class RotationHook {
 public:
  virtual ~RotationHook() = default;
  virtual void OnArkRotated(const Bytes& prev_ark, uint32_t prev_epoch, const Bytes& new_ark,
                            uint32_t new_epoch, std::function<void(bool ok)> done) = 0;
};

}  // namespace veyra::vault
