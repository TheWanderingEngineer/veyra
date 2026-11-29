// Engine: key rotation started by this device (docs/SYNC_PROTOCOL.md 3.6, SYNC-027). Receiving a
// rotation is in engine.cc (CheckKeys: sealed_for_me).
//
// State machine (sync.db kv "rotation" = "<state>:<new epoch>"; the new keys of "prepared" in the
// keystore item sync.rotation = u32be(epoch) || ARK || vault key || recovery key text):
//
//   ""  --RotateKeys: password checked, new ARK / vault key / recovery key made-->  "prepared"
//   "prepared" --PUT /v1/keys applied--> new keys adopted, own certificate written --> "keys_put"
//   "keys_put" --> "reset": DELETE /v1/collections/{c} for every collection of the account
//   "reset" --all deleted--> ""  (every collection does a full resync and uploads under the new epoch;
//                                 the new recovery kit waits to be confirmed like at registration)
//
// Crash or network failure:
//   - "prepared": at the next key check, if the server's bundle has the new epoch and its key check
//     matches the stored new ARK, the PUT went through: carry on from "keys_put". Otherwise the new
//     keys never reached the server: they are dropped and status.rotation_pending stays set
//     (rotation_interrupted_) until the user runs the rotation again (password needed again). The
//     sealed keys include this device's own, so even a lost keystore item cannot strand it.
//   - "keys_put" / "reset": the new ARK is this device's key already; the resets run again (DELETE is
//     idempotent; a collection another device refilled meanwhile is emptied again and refilled by
//     the 410 full resyncs that follow, nothing is lost). No password needed.
// The sync loop waits (rotation_busy_) while collections are being reset.

#include <algorithm>
#include <cstdio>

#include "app/features/sync/core/engine.h"
#include "app/features/sync/core/engine_internal.h"
#include "app/services/crypto/crypto.h"

namespace veyra::sync {

namespace {

constexpr char kNoMemory[] =
    "Couldn't derive the keys (Argon2id needs 256 MB of free memory). Close some tabs and try again.";

bool IsDeviceId(const std::string& s) {
  if (s.empty() || s.size() > 64) return false;
  for (char c : s) {
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) {
      return false;
    }
  }
  return true;
}

}  // namespace

struct Engine::RotationKeys {
  uint32_t epoch = 0;
  Bytes ark;
  Bytes vault;
  std::string recovery_key;
  Bytes recovery_salt;
  PassKeys recovery;
  PassKeys login;
  bool has_login = false;
  bool derive_ok = false;
  api::GetKeysResponse keys;  // the bundle the new one replaces

  Bytes Serialize() const {
    Bytes b;
    AppendU32(b, epoch);
    Append(b, ark);
    Append(b, vault);
    Append(b, ToBytes(recovery_key));
    return b;
  }
  bool Parse(const Bytes& b) {
    if (b.size() < 4 + 2 * kKeySize + 1) return false;
    epoch = (static_cast<uint32_t>(b[0]) << 24) | (static_cast<uint32_t>(b[1]) << 16) |
            (static_cast<uint32_t>(b[2]) << 8) | b[3];
    ark.assign(b.begin() + 4, b.begin() + 4 + kKeySize);
    vault.assign(b.begin() + 4 + kKeySize, b.begin() + 4 + 2 * kKeySize);
    recovery_key.assign(b.begin() + 4 + 2 * kKeySize, b.end());
    return epoch > 0;
  }
  ~RotationKeys() {
    veyra::crypto::Wipe(ark);
    veyra::crypto::Wipe(vault);
    veyra::crypto::Wipe(recovery_key);
  }
};

void Engine::SetRotationState(const std::string& state, uint32_t epoch) {
  rotation_state_ = state;
  rotation_epoch_ = state.empty() ? 0 : epoch;
  if (state.empty()) {
    store_->DeleteKv("rotation");
  } else {
    store_->SetKv("rotation", state + ":" + std::to_string(epoch));
  }
  store_->Flush();  // Written before the next request leaves (crash safety).
}

bool Engine::RotateKeys(const std::string& password, const std::string& remove_device_id, std::string* why) {
  if (!signed_in()) {
    *why = "Not signed in.";
    return false;
  }
  if (!remove_device_id.empty() && (!IsDeviceId(remove_device_id) || remove_device_id == account_.device_id)) {
    *why = "Unknown device.";
    return false;
  }
  // The new keys are on the server already: only the collection resets are left (no password).
  if (rotation_state_ == "keys_put" || rotation_state_ == "reset") {
    if (!BeginFlow("rotate", why)) return false;
    FlowStep("working", 0.7);
    RotationReset(rotation_epoch_);
    return true;
  }
  if (!keys_ok_) {
    *why = "Sync is not connected right now.";
    return false;
  }
  auto nfc = NormalizeNfc(password);
  if (!nfc) {
    *why = "The password contains invalid characters.";
    return false;
  }
  if (!account_.username.empty() && nfc->empty()) {
    *why = "Enter the account password.";
    return false;
  }
  if (!BeginFlow("rotate", why)) return false;
  const int gen = flow_generation_;
  std::string pw = *nfc;
  veyra::crypto::Wipe(*nfc);
  rotation_remove_ = remove_device_id;
  if (remove_device_id.empty()) {
    RotationPrepare(std::move(pw));
    return true;
  }
  // 1. Revoke the device (7.4), then rotate so it gets nothing new it could read (3.6).
  api_.Call("DELETE", "/v1/devices/" + remove_device_id, nullptr, true,
            [this, gen, pw](const ApiError* err, const Bytes&) mutable {
              if (gen != flow_generation_) return;
              if (err && err->status != 404) {
                veyra::crypto::Wipe(pw);
                FlowFailApi(*err, "");
                return;
              }
              AddLog("info", "", "Removed a device; rotating the account key.");
              auto copy = observers_;
              for (Observer* o : copy) {
                if (observers_.count(o)) o->OnDevicesChanged();
              }
              RotationPrepare(std::move(pw));
            });
  return true;
}

void Engine::RotationPrepare(std::string pw) {
  const int gen = flow_generation_;
  FlowStep("working", 0.1);
  api_.Call("GET", "/v1/keys", nullptr, true, [this, gen, pw](const ApiError* err, const Bytes& body) mutable {
    if (gen != flow_generation_) return;
    auto rk = std::make_shared<RotationKeys>();
    if (err) {
      veyra::crypto::Wipe(pw);
      FlowFailApi(*err, "");
      return;
    }
    if (!rk->keys.Decode(body) || rk->keys.bundle.epoch != account_.epoch ||
        rk->keys.bundle.key_check != KeyCheck(ark_)) {
      veyra::crypto::Wipe(pw);
      FlowFail("The account key changed on the server; let sync finish and try again.");
      return;
    }
    const api::KeyBundle& b = rk->keys.bundle;
    rk->has_login = b.has_login;
    rk->epoch = b.epoch + 1;
    if (rk->has_login && (!KdfParamsOk(b.login.opslimit, b.login.memlimit) || b.login.salt.size() != kSaltSize)) {
      veyra::crypto::Wipe(pw);
      FlowFail("The sync server asked for unsafe key-derivation settings; stopped.");
      return;
    }
    if (rk->has_login && pw.empty()) {
      FlowFail("Enter the account password.");
      return;
    }
    const api::KeySlot login = b.login;
    const uint64_t ops = config_.kdf_opslimit, mem = config_.kdf_memlimit;
    FlowStep("deriving", 0.2);
    env_->RunInBackground(
        [rk, pw, login, ops, mem]() mutable {
          if (rk->has_login) {
            // The login slot keeps its salt, limits and auth key (3.4): the new ARK is wrapped under
            // the same login wrap key, which needs the password. The server accepts that without a
            // signature (7.6: only wrapped_ark changes).
            auto l = DeriveLogin(pw, login.salt, login.opslimit, login.memlimit);
            veyra::crypto::Wipe(pw);
            if (!l) return;
            rk->login = std::move(*l);
          }
          rk->ark = veyra::crypto::RandomBytes(kKeySize);
          rk->vault = veyra::crypto::RandomBytes(kKeySize);
          Bytes raw = veyra::crypto::RandomBytes(20);
          rk->recovery_key = EncodeRecoveryKey(raw);
          veyra::crypto::Wipe(raw);
          rk->recovery_salt = veyra::crypto::RandomBytes(kSaltSize);
          auto r = DeriveRecovery(rk->recovery_key, rk->recovery_salt, ops, mem);
          if (!r) return;
          rk->recovery = std::move(*r);
          rk->derive_ok = true;
        },
        Guard([this, gen, rk, login] {
          if (gen != flow_generation_) return;
          if (!rk->derive_ok) {
            FlowFail(kNoMemory);
            return;
          }
          if (rk->has_login && rk->login.auth.pub != login.auth_pub) {
            FlowFail("The password is wrong.");
            return;
          }
          // Kept before anything reaches the server, so a crash after the PUT can finish (header).
          if (!env_->KeyPut(kKeyRotation, rk->Serialize())) {
            FlowFail("Could not store the new keys in the OS keystore.");
            return;
          }
          SetRotationState("prepared", rk->epoch);
          FlowStep("working", 0.4);
          RotationPutKeys(rk, 0);
        }));
  });
}

void Engine::RotationPutKeys(std::shared_ptr<RotationKeys> rk, int attempt) {
  const int gen = flow_generation_;
  // The devices that get the new ARK: every non-revoked device with a valid certificate (3.5),
  // this one included (crash safety). Unverified devices never get it.
  api_.Call("GET", "/v1/devices", nullptr, true, [this, gen, rk, attempt](const ApiError* err, const Bytes& body) {
    if (gen != flow_generation_) return;
    api::DevicesResponse devs;
    if (err || !devs.Decode(body)) {
      SetRotationState("", 0);
      env_->KeyDelete(kKeyRotation);
      if (err) {
        FlowFailApi(*err, "");
      } else {
        FlowFail("The sync server sent an unreadable answer.");
      }
      return;
    }
    api::PutKeysRequest req;
    req.expected_version = rk->keys.version;
    api::KeyBundle& nb = req.bundle;
    nb = rk->keys.bundle;
    nb.epoch = rk->epoch;
    nb.has_recovery = true;
    nb.recovery.kdf = kKdfArgon2id13;
    nb.recovery.opslimit = config_.kdf_opslimit;
    nb.recovery.memlimit = config_.kdf_memlimit;
    nb.recovery.salt = rk->recovery_salt;
    nb.recovery.wrapped_ark = WrapKey(rk->recovery.wrap_key, rk->ark, kRecoveryWrapLabel, rk->epoch);
    nb.recovery.auth_pub = rk->recovery.auth.pub;
    nb.key_check = KeyCheck(rk->ark);
    nb.vault_wrap = WrapKey(VaultWrapKey(rk->ark), rk->vault, kVaultWrapLabel, rk->epoch);
    if (rk->has_login) {
      nb.login.wrapped_ark = WrapKey(rk->login.wrap_key, rk->ark, kLoginWrapLabel, rk->epoch);
    }
    int sealed = 0, skipped = 0;
    for (const api::Device& d : devs.devices) {
      if (d.revoked || d.box_pub.size() != 32) continue;
      const bool verified = VerifyDeviceCert(ark_, d.sign_pub, d.box_pub, d.cert) ||
                            (!prev_ark_.empty() && VerifyDeviceCert(prev_ark_, d.sign_pub, d.box_pub, d.cert));
      if (!verified) {
        ++skipped;
        continue;
      }
      api::SealedKey sk;
      sk.device_id = d.device_id;
      sk.epoch = rk->epoch;
      sk.sealed = SealToDevice(rk->ark, d.box_pub);
      req.sealed.push_back(std::move(sk));
      if (d.device_id != account_.device_id) ++sealed;
    }
    if (skipped) AddLog("info", "", "Key rotation: " + std::to_string(skipped) + " unverified device(s) left out.");
    const Bytes put = req.Encode();
    FlowStep("working", 0.5);
    api_.Call("PUT", "/v1/keys", &put, true, [this, gen, rk, attempt, sealed](const ApiError* err2, const Bytes&) {
      if (gen != flow_generation_) return;
      if (err2 && err2->status == 409 && attempt == 0) {
        // The bundle changed meanwhile (e.g. a password change): build on the new one once.
        api_.Call("GET", "/v1/keys", nullptr, true, [this, gen, rk](const ApiError* err3, const Bytes& body3) {
          if (gen != flow_generation_) return;
          api::GetKeysResponse k;
          if (err3 || !k.Decode(body3) || k.bundle.epoch != account_.epoch || k.bundle.key_check != KeyCheck(ark_) ||
              (rk->has_login && k.bundle.login.auth_pub != rk->keys.bundle.login.auth_pub)) {
            SetRotationState("", 0);
            env_->KeyDelete(kKeyRotation);
            FlowFail("The account changed at the same time; try again.");
            return;
          }
          rk->keys = k;
          RotationPutKeys(rk, 1);
        });
        return;
      }
      if (err2) {
        if (err2->status == 0 || err2->status >= 500) {
          // It may or may not have been applied: the next key check finds out ("prepared", header).
          FlowFailApi(*err2, "");
          keys_ok_ = false;
          ScheduleRetry(5000);
          return;
        }
        SetRotationState("", 0);
        env_->KeyDelete(kKeyRotation);
        FlowFailApi(*err2, err2->status == 409 ? "The account changed at the same time; try again." : "");
        return;
      }
      AddLog("info", "", "New account key (epoch " + std::to_string(rk->epoch) + ") sent to " +
                             std::to_string(sealed) + " other device(s).");
      // 2. Adopt the new keys here; the new recovery key is the only one now: keep it as the pending kit.
      pending_recovery_key_ = rk->recovery_key;
      env_->KeyPut(kKeyRecoveryPending, ToBytes(rk->recovery_key));
      AdoptRotatedKeys(rk->epoch, rk->ark, rk->vault);
      SetRotationState("keys_put", rk->epoch);
      env_->KeyDelete(kKeyRotation);
      if (rotation_interrupted_) {
        rotation_interrupted_ = false;
        store_->DeleteKv("rotation_interrupted");
      }
      WriteOwnCert();
      FlowStep("working", 0.7);
      // 3. Reset every collection and upload again under the new epoch.
      RotationReset(rk->epoch);
    });
  });
}

bool Engine::ResumeRotation(const api::GetKeysResponse& keys, std::function<void(bool)> done) {
  const api::KeyBundle& b = keys.bundle;
  if (rotation_state_ == "prepared") {
    RotationKeys rk;
    veyra::crypto::KeystoreItem item = env_->KeyRead(kKeyRotation);
    if (item.error()) {
      // The new keys may be in there (and on the server): never drop them on a refused read. Not
      // syncing until they can be read (the next key check tries again).
      SetError(kKeysLockedMessage);
      AddLog("error", "", "Couldn't read the key rotation in progress from the OS keystore (error " +
                              std::to_string(item.os_error) + "); trying again later.");
      retry_delay_ms_ = std::min(5 * 60 * 1000, std::max(5000, retry_delay_ms_ * 2));
      ScheduleRetry(retry_delay_ms_);
      Notify();
      done(false);
      return true;
    }
    const bool parsed = item.ok() && rk.Parse(item.value);
    veyra::crypto::Wipe(item.value);
    if (parsed && b.epoch == rk.epoch && b.key_check == KeyCheck(rk.ark)) {
      AddLog("info", "", "Finishing a key rotation that was interrupted after the new key reached the server.");
      pending_recovery_key_ = rk.recovery_key;
      env_->KeyPut(kKeyRecoveryPending, ToBytes(rk.recovery_key));
      AdoptRotatedKeys(rk.epoch, rk.ark, rk.vault);
      SetRotationState("keys_put", rk.epoch);
      env_->KeyDelete(kKeyRotation);
      WriteOwnCert();
      RotationReset(rk.epoch);
      keys_ok_ = true;
      done(true);
      return true;
    }
    // Our own rotation is still on its way to the server (this session): leave it alone.
    if (flow_.kind == "rotate" && flow_.step != "done" && flow_.step != "error") return false;
    // The new keys never reached the server (or another device rotated meanwhile): drop them; the
    // user runs the rotation again.
    env_->KeyDelete(kKeyRotation);
    SetRotationState("", 0);
    rotation_interrupted_ = true;
    store_->SetKv("rotation_interrupted", "1");
    AddLog("error", "", "A key rotation was interrupted before it reached the server; run it again.");
    return false;
  }
  if (rotation_state_ == "keys_put" || rotation_state_ == "reset") {
    if (b.epoch == account_.epoch && b.key_check == KeyCheck(ark_)) {
      RotationReset(account_.epoch);
      keys_ok_ = true;
      done(true);
      return true;
    }
    SetRotationState("", 0);  // The bundle moved on (another rotation): the normal path takes over.
    rotation_busy_ = false;
  }
  return false;
}

std::optional<Bytes> Engine::ArkForEpoch(uint32_t epoch) const {
  if (epoch == account_.epoch && ark_.size() == kKeySize) return ark_;
  if (prev_ark_.size() != kKeySize) return std::nullopt;
  // The previous ARK's epoch is stored with it (keystore item sync.ark-prev = u32be(epoch) || ARK).
  // A refused read answers "not held now" (the Vault retries later); nothing acts on it destructively.
  veyra::crypto::KeystoreItem item = env_->KeyRead(kKeyArkPrev);
  Bytes prev = item.ok() ? std::move(item.value) : Bytes{};
  std::optional<Bytes> out;
  if (prev.size() == 4 + kKeySize) {
    const uint32_t e = (static_cast<uint32_t>(prev[0]) << 24) | (static_cast<uint32_t>(prev[1]) << 16) |
                       (static_cast<uint32_t>(prev[2]) << 8) | prev[3];
    if (e == epoch) out = Bytes(prev.begin() + 4, prev.end());
  }
  veyra::crypto::Wipe(prev);
  return out;
}

void Engine::RotationReset(uint32_t epoch) {
  // Veyra Vault first (VAULT_SPEC 4.2, 11.2): only this device surely holds both ARKs now. Once the collections are
  // being reset ("reset") the keyring was re-sealed already.
  if (rotation_state_ == "keys_put" && rotation_hook_ && prev_ark_.size() == kKeySize) {
    rotation_busy_ = true;
    std::optional<Bytes> prev;
    uint32_t prev_epoch = 0;
    veyra::crypto::KeystoreItem read = env_->KeyRead(kKeyArkPrev);
    if (read.error()) {
      // Without the previous ARK the Vault keyring can't be re-sealed: pause as when the hook fails
      // (stays "keys_put"; the next key check carries on), never skip the re-seal.
      // The sync loop keeps waiting (rotation_busy_) and the read is tried again in 30 s.
      AddLog("error", "", "Key rotation paused: the previous account key could not be read from the OS keystore (error " +
                              std::to_string(read.os_error) + ").");
      env_->PostDelayed(30000, Guard([this, epoch] {
        if (rotation_state_ == "keys_put" && rotation_epoch_ == epoch && syncing_) RotationReset(epoch);
      }));
      return;
    }
    Bytes item = read.ok() ? std::move(read.value) : Bytes{};
    if (item.size() == 4 + kKeySize) {
      prev_epoch = (static_cast<uint32_t>(item[0]) << 24) | (static_cast<uint32_t>(item[1]) << 16) |
                   (static_cast<uint32_t>(item[2]) << 8) | item[3];
      prev = Bytes(item.begin() + 4, item.end());
    }
    veyra::crypto::Wipe(item);
    if (prev && prev_epoch < epoch) {
      const int gen = flow_generation_;
      const bool with_flow = flow_.kind == "rotate" && flow_.step != "done" && flow_.step != "error";
      std::weak_ptr<bool> alive = alive_;
      rotation_hook_(*prev, prev_epoch, ark_, epoch, [this, alive, epoch, gen, with_flow](bool ok) {
        auto a = alive.lock();
        if (!a || !*a || shut_down_) return;
        if (ok) return RotationResetCollections(epoch);
        AddLog("error", "", "Key rotation paused: the Vault keyring could not be re-sealed yet.");
        rotation_busy_ = false;  // stays "keys_put": the next key check carries on (no password needed)
        keys_ok_ = false;
        ScheduleRetry(5000);
        if (with_flow && gen == flow_generation_) {
          FlowFail("The key rotation is paused (the server could not be reached). It finishes on its own once the server is reachable.");
        }
      });
      veyra::crypto::Wipe(*prev);
      return;
    }
  }
  RotationResetCollections(epoch);
}

void Engine::RotationResetCollections(uint32_t epoch) {
  rotation_busy_ = true;
  if (rotation_state_ != "reset") SetRotationState("reset", epoch);
  // Local state was reset by AdoptRotatedKeys; after a restart do it again (nothing was uploaded
  // under the new epoch while rotation_busy_ held the loop).
  for (auto& [wire, c] : collections_) {
    if (!c.resync || c.last_seq != 0 || !c.records.empty()) {
      c.records.clear();
      c.outbox.clear();
      c.resync = true;
      c.last_seq = 0;
      store_->DeleteCollection(wire);
      store_->SaveCollection(wire, c);
    }
  }
  const int gen = flow_generation_;
  const bool with_flow = flow_.kind == "rotate" && flow_.step != "done" && flow_.step != "error";
  api_.Call("GET", "/v1/collections", nullptr, true, [this, gen, epoch, with_flow](const ApiError* err, const Bytes& body) {
    api::CollectionsResponse resp;
    auto fail = [this, gen, with_flow](const ApiError& e) {
      // Stays "reset": the next key check carries on (no password needed).
      rotation_busy_ = false;
      keys_ok_ = false;
      ScheduleRetry(5000);
      if (with_flow && gen == flow_generation_) {
        FlowFail("The key rotation is paused (" + FlowErrorText(e, "") + "). It finishes on its own once the server is reachable.");
      }
    };
    if (err) {
      fail(*err);
      return;
    }
    if (!resp.Decode(body)) {
      fail(ApiError{200, "bad_response", "unreadable answer", 0});
      return;
    }
    auto names = std::make_shared<std::vector<std::string>>();
    for (const api::CollectionInfo& c : resp.collections) names->push_back(c.name);
    // Deletes one after another; each request holds the step function alive, the function itself only
    // a weak reference (no cycle).
    auto step = std::make_shared<std::function<void(size_t)>>();
    std::weak_ptr<std::function<void(size_t)>> weak = step;
    *step = [this, gen, epoch, with_flow, names, weak, fail](size_t i) {
      if (i >= names->size()) {
        rotation_busy_ = false;
        SetRotationState("", 0);
        AddLog("info", "", "Key rotation finished (epoch " + std::to_string(epoch) + "): " +
                               std::to_string(names->size()) + " collection(s) reset; uploading again.");
        if (with_flow && gen == flow_generation_) {
          if (pending_recovery_key_.empty()) {
            FlowStep("done", 1);  // Resumed after the new kit was confirmed already.
          } else {
            flow_.recovery_key = pending_recovery_key_;
            flow_.kit_text = KitText(pending_recovery_key_);
            FlowStep("recovery_kit", 1);
          }
        }
        for (auto& [wire, slot] : slots_) MarkDirty(wire);
        Pump();
        Notify();
        return;
      }
      if (with_flow && gen == flow_generation_) {
        FlowStep("working", 0.7 + 0.3 * static_cast<double>(i) / static_cast<double>(names->size()));
      }
      api_.Call("DELETE", "/v1/collections/" + (*names)[i], nullptr, true,
                [self = weak.lock(), i, fail](const ApiError* err2, const Bytes&) {
                  if (err2 && err2->status != 404) {
                    fail(*err2);
                    return;
                  }
                  if (self) (*self)(i + 1);
                });
    };
    (*step)(0);
  });
}

}  // namespace veyra::sync
