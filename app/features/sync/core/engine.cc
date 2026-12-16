// Engine: lifecycle, collections and the sync loop (docs/SYNC_PROTOCOL.md 10, 12). Account flows are in
// engine_account.cc.

#include "app/features/sync/core/engine.h"

#include <algorithm>

#include "app/features/sync/core/engine_internal.h"
#include "app/services/crypto/crypto.h"

namespace veyra::sync {

namespace {

constexpr size_t kMaxBatchOps = 500;
constexpr size_t kMaxBatchBytes = 4u << 20;
constexpr int kMaxConflictsInARow = 5;
constexpr int kMaxRetryMs = 5 * 60 * 1000;
constexpr int kMaxPollMs = 5 * 60 * 1000;
constexpr int kApplyTimeoutMs = 60 * 1000;
constexpr char kOldEpoch[] = "older key epoch";
constexpr char kNewerEpoch[] = "newer key epoch";

uint64_t ParseU64(const std::string& s) {
  uint64_t v = 0;
  for (char c : s) {
    if (c < '0' || c > '9') return 0;
    v = v * 10 + static_cast<uint64_t>(c - '0');
  }
  return v;
}

bool ValidWireName(const std::string& s) {
  if (s.empty() || s.size() > 32 || s[0] < 'a' || s[0] > 'z') return false;
  for (char c : s) {
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
  }
  return true;
}

}  // namespace

std::string FlowErrorText(const ApiError& err, const std::string& fallback) {
  if (err.status == 0) {
    if (err.code == "cancelled") return "Cancelled.";
    return "Can't reach the sync server. Check the address and your connection (Tailscale).";
  }
  if (err.code == "login_failed") return "Wrong username or password.";
  if (err.code == "username_taken") return "That username is taken. Pick another one.";
  if (err.code == "invalid_username") return "That username isn't allowed.";
  if (err.code == "registration_closed") return "This sync server doesn't accept new accounts.";
  if (err.code == "locked_out" || err.code == "rate_limited") {
    return "Too many attempts. Try again in " +
           std::to_string(std::max<uint32_t>(1, (err.retry_after_seconds + 59) / 60)) + " min.";
  }
  if (err.code == "bad_signature") return "That recovery key doesn't match this account.";
  if (err.code == "not_found") return fallback.empty() ? "Not found on the sync server." : fallback;
  if (err.code == "unsupported_protocol") return "This sync server speaks a different protocol version.";
  if (err.code == "quota_exceeded") return "The sync server's storage quota for this account is full.";
  return fallback.empty() ? err.message : fallback;
}

Engine::Engine(Env* env, Transport* transport, EngineConfig config)
    : env_(env),
      transport_(transport),
      config_(std::move(config)),
      store_(std::make_unique<SyncStore>(config_.db_path)),
      api_(transport, env),
      clock_([env] { return env->NowMs(); }) {
  next_server_ = config_.default_server;
  api_.SetOnRevoked([this](const std::string& code) { OnRevoked(code); });
  api_.SetOnUsername([this](const std::string& username) {
    // A device added by pairing learns the username with its first token.
    if (signed_in() && account_.username.empty() && !username.empty()) {
      account_.username = username;
      store_->SetKv("username", username);
      Notify();
    }
  });
}

Engine::~Engine() {
  Shutdown();
  *alive_ = false;
}

std::function<void()> Engine::Guard(std::function<void()> f) {
  std::weak_ptr<bool> alive = alive_;
  return [this, alive, f = std::move(f)] {
    auto a = alive.lock();
    if (a && *a && !shut_down_) f();
  };
}

// ---------------------------------------------------------------- lifecycle

void Engine::Start(std::function<void()> ready) {
  std::weak_ptr<bool> alive = alive_;
  Env* env = env_;
  store_->Load([this, alive, env, ready](StoreSnapshot snap) {
    auto shared = std::make_shared<StoreSnapshot>(std::move(snap));
    env->PostToMain([this, alive, shared, ready] {
      auto a = alive.lock();
      if (!a || !*a || shut_down_) return;
      OnLoaded(std::move(*shared), ready);
    });
  });
}

void Engine::OnLoaded(StoreSnapshot snap, std::function<void()> ready) {
  loaded_ = true;
  const auto kv = [&](const char* k) {
    auto it = snap.kv.find(k);
    return it == snap.kv.end() ? std::string() : it->second;
  };
  account_.server = kv("server");
  account_.server_id = kv("server_id");
  account_.account_id = kv("account_id");
  account_.device_id = kv("device_id");
  account_.username = kv("username");
  account_.device_name = kv("device_name");
  account_.epoch = static_cast<uint32_t>(ParseU64(kv("epoch")));
  if (!kv("next_server").empty()) next_server_ = kv("next_server");
  removed_ = kv("removed") == "1";
  clock_.Restore(ParseU64(kv("hlc")));
  if (const std::string m = kv("metered_mode"); m == "all" || m == "none") metered_mode_ = m;
  if (const std::string r = kv("rotation"); !r.empty()) {
    const size_t colon = r.find(':');
    rotation_state_ = r.substr(0, colon);
    rotation_epoch_ = colon == std::string::npos ? 0 : static_cast<uint32_t>(ParseU64(r.substr(colon + 1)));
    if (rotation_state_ != "prepared" && rotation_state_ != "keys_put" && rotation_state_ != "reset") {
      rotation_state_.clear();
    }
  }
  rotation_interrupted_ = kv("rotation_interrupted") == "1";
  collections_ = std::move(snap.collections);
  profile_settings_ = std::move(snap.profiles);
  log_ = std::move(snap.log);
  prev_device_id_ = kv("previous_device_id");
  prev_account_id_ = kv("previous_account_id");
  if (!account_.device_id.empty()) {
    int os_error = 0;
    const veyra::crypto::KeystoreStatus keys = LoadKeys(&os_error);
    UseLoadedKeys(keys, os_error);
  } else {
    status_state_ = removed_ ? "removed" : "signed_out";
    if (removed_) status_message_ = "This device was removed from sync.";
  }
  if (ready) ready();
  Notify();
}

veyra::crypto::KeystoreStatus Engine::LoadKeys(int* os_error) {
  using veyra::crypto::KeystoreItem;
  using veyra::crypto::KeystoreStatus;
  veyra::crypto::Wipe(sign_sk_);
  veyra::crypto::Wipe(box_sk_);
  veyra::crypto::Wipe(ark_);
  veyra::crypto::Wipe(prev_ark_);
  veyra::crypto::Wipe(vault_);
  veyra::crypto::Wipe(pending_recovery_key_);
  box_pub_.clear();
  // An error on any item means "the keystore refuses us now": the rest is not asked for (on macOS
  // each refused item can be one more Keychain prompt), what did read is dropped again, nothing is
  // deleted.
  bool error = false;
  auto read = [&](const char* name) {
    if (error) return KeystoreItem{};
    KeystoreItem item = env_->KeyRead(name);
    if (item.error()) {
      error = true;
      if (os_error && !*os_error) *os_error = item.os_error;
    }
    return item;
  };
  KeystoreItem sign = read(kKeySign);
  KeystoreItem box = read(kKeyBox);
  KeystoreItem ark = read(kKeyArk);
  KeystoreItem prev = read(kKeyArkPrev);
  KeystoreItem vault = read(kKeyVault);
  KeystoreItem pending = read(kKeyRecoveryPending);
  KeystoreStatus result = KeystoreStatus::kOk;
  if (error) {
    result = KeystoreStatus::kError;
  } else {
    if (sign.ok()) sign_sk_ = std::move(sign.value);
    if (box.ok()) box_sk_ = std::move(box.value);
    if (ark.ok() && ark.value.size() == 4 + kKeySize) {
      const Bytes& a = ark.value;
      const uint32_t epoch = (static_cast<uint32_t>(a[0]) << 24) | (static_cast<uint32_t>(a[1]) << 16) |
                             (static_cast<uint32_t>(a[2]) << 8) | a[3];
      ark_.assign(a.begin() + 4, a.end());
      if (epoch != account_.epoch) account_.epoch = epoch;
    }
    if (prev.ok() && prev.value.size() == 4 + kKeySize) prev_ark_.assign(prev.value.begin() + 4, prev.value.end());
    if (vault.ok()) vault_ = std::move(vault.value);
    if (box_sk_.size() == 32) box_pub_ = BoxPublicFromSecret(box_sk_);
    if (pending.ok()) pending_recovery_key_.assign(pending.value.begin(), pending.value.end());
    // Read fine but missing or the wrong size (a damaged item reads as kError, not here): the
    // enrollment can't be used.
    if (ark_.empty() || sign_sk_.size() != 64) result = KeystoreStatus::kNotFound;
  }
  for (KeystoreItem* item : {&sign, &box, &ark, &prev, &vault, &pending}) veyra::crypto::Wipe(item->value);
  if (result != KeystoreStatus::kOk) {
    veyra::crypto::Wipe(sign_sk_);
    veyra::crypto::Wipe(box_sk_);
    veyra::crypto::Wipe(ark_);
    veyra::crypto::Wipe(prev_ark_);
    veyra::crypto::Wipe(vault_);
    veyra::crypto::Wipe(pending_recovery_key_);
    box_pub_.clear();
  }
  return result;
}

void Engine::UseLoadedKeys(veyra::crypto::KeystoreStatus keys, int os_error) {
  using veyra::crypto::KeystoreStatus;
  if (keys == KeystoreStatus::kOk) {
    keys_locked_ = false;
    status_message_.clear();
    StartSyncing();
    return;
  }
  if (keys == KeystoreStatus::kError) {
    // The keys are there but the OS keystore refused them now (macOS: the app's signature changed
    // after an update, Deny, a locked keychain; Windows: DPAPI failed). Wiping would destroy an
    // enrollment that still works: keep everything, don't sync, and try again on "Sync now" or at
    // the next start.
    if (!keys_locked_) {
      AddLog("error", "",
             "Couldn't read the sync keys from the OS keystore (error " + std::to_string(os_error) +
                 "); not syncing until they can be read. Nothing was deleted.");
    }
    keys_locked_ = true;
    status_state_ = "error";
    status_message_ = kKeysLockedMessage;
    last_error_ms_ = env_->NowMs();
    return;
  }
  // Definitely missing (another OS user, the keystore was cleared): the enrollment is unusable.
  // The server still lists it: remembered, and removed after the next sign-in (no stale copy).
  AddLog("error", "", "The sync keys of this device are missing; signed out.");
  RememberPreviousDevice();
  keys_locked_ = false;
  WipeLocal(false);
  status_message_ = "Sync keys were missing on this device, so it was signed out. Sign in again.";
}

void Engine::RememberPreviousDevice() {
  if (account_.device_id.empty() || account_.account_id.empty()) return;
  prev_device_id_ = account_.device_id;
  prev_account_id_ = account_.account_id;
  SavePreviousDevice();
}

void Engine::SavePreviousDevice() {
  if (prev_device_id_.empty()) {
    store_->DeleteKv("previous_device_id");
    store_->DeleteKv("previous_account_id");
  } else {
    store_->SetKv("previous_device_id", prev_device_id_);
    store_->SetKv("previous_account_id", prev_account_id_);
  }
}

void Engine::RemovePreviousDevice() {
  if (prev_device_id_.empty() || removing_prev_ || !signed_in()) return;
  if (prev_account_id_ != account_.account_id) return;  // another account: kept for when it comes back
  if (prev_device_id_ == account_.device_id) {
    prev_device_id_.clear();
    prev_account_id_.clear();
    SavePreviousDevice();
    return;
  }
  removing_prev_ = true;
  const std::string id = prev_device_id_;
  std::weak_ptr<bool> alive = alive_;
  RemoveDevice(id, [this, alive, id](const ApiError* err) {
    auto a = alive.lock();
    if (!a || !*a || shut_down_) return;
    removing_prev_ = false;
    if (err && (err->status == 0 || err->status >= 500 || err->status == 401)) return;  // next key check
    if (id != prev_device_id_) return;
    if (!err) {
      AddLog("info", "", "Removed this device's previous enrollment from the account (its keys were lost).");
    } else if (err->status != 404) {
      AddLog("error", "", "Could not remove this device's previous enrollment: " + err->message);
    }
    prev_device_id_.clear();
    prev_account_id_.clear();
    SavePreviousDevice();
    if (!err) NotifyDevicesChanged();
  });
}

void Engine::NotifyDevicesChanged() {
  if (shut_down_) return;
  auto copy = observers_;
  for (Observer* o : copy) {
    if (observers_.count(o)) o->OnDevicesChanged();
  }
}

void Engine::SaveAccount() {
  store_->SetKv("server", account_.server);
  store_->SetKv("server_id", account_.server_id);
  store_->SetKv("account_id", account_.account_id);
  store_->SetKv("device_id", account_.device_id);
  store_->SetKv("username", account_.username);
  store_->SetKv("device_name", account_.device_name);
  store_->SetKv("epoch", std::to_string(account_.epoch));
}

void Engine::Adopt(const Enrollment& e) {
  StopSyncing();
  // Fresh state for a fresh account: nothing synced yet, every collection starts with a full merge.
  store_->WipeAccount();
  if (metered_mode_ != "except_history") store_->SetKv("metered_mode", metered_mode_);  // an install setting
  SavePreviousDevice();  // removed once this enrollment syncs (RemovePreviousDevice)
  keys_locked_ = false;
  collections_.clear();
  keys_cache_.clear();
  account_ = {};
  account_.server = e.server;
  account_.server_id = e.server_id;
  account_.account_id = e.account_id;
  account_.device_id = e.device_id;
  account_.username = e.username;
  account_.device_name = e.device_name;
  account_.epoch = e.epoch;
  sign_sk_ = e.sign.sk;
  box_sk_ = e.box.sk;
  box_pub_ = e.box.pub;
  ark_ = e.ark;
  vault_ = e.vault;
  Bytes ark_item;
  AppendU32(ark_item, e.epoch);
  Append(ark_item, e.ark);
  const bool ok = env_->KeyPut(kKeySign, sign_sk_) && env_->KeyPut(kKeyBox, box_sk_) &&
                  env_->KeyPut(kKeyArk, ark_item) && (vault_.empty() || env_->KeyPut(kKeyVault, vault_));
  veyra::crypto::Wipe(ark_item);
  if (!ok) AddLog("error", "", "Could not store the sync keys in the OS keystore.");
  env_->KeyDelete(kKeyArkPrev);
  env_->KeyDelete(kKeyRotation);
  veyra::crypto::Wipe(prev_ark_);
  rotation_state_.clear();
  rotation_epoch_ = 0;
  rotation_interrupted_ = false;
  rotation_busy_ = false;
  notes_.clear();
  removed_ = false;
  status_message_.clear();
  rollback_warning_ = false;
  SaveAccount();
  store_->SetKv("hlc", std::to_string(clock_.last()));
  store_->DeleteKv("removed");
  StartSyncing();
}

void Engine::WipeLocal(bool removed) {
  StopSyncing();
  for (auto& [wire, slot] : slots_) {
    if (slot.started) slot.adapter->Stop();
  }
  slots_.clear();
  pending_.clear();
  for (const char* k : {kKeySign, kKeyBox, kKeyArk, kKeyVault, kKeyRecoveryPending, kKeyArkPrev, kKeyRotation}) {
    env_->KeyDelete(k);
  }
  veyra::crypto::Wipe(sign_sk_);
  veyra::crypto::Wipe(box_sk_);
  veyra::crypto::Wipe(ark_);
  veyra::crypto::Wipe(prev_ark_);
  veyra::crypto::Wipe(vault_);
  veyra::crypto::Wipe(pending_recovery_key_);
  rotation_state_.clear();
  rotation_epoch_ = 0;
  rotation_interrupted_ = false;
  rotation_busy_ = false;
  notes_.clear();
  box_pub_.clear();
  keys_cache_.clear();
  collections_.clear();
  store_->WipeAccount();
  if (metered_mode_ != "except_history") store_->SetKv("metered_mode", metered_mode_);  // an install setting
  SavePreviousDevice();  // an install fact, like the metered mode (RememberPreviousDevice)
  keys_locked_ = false;
  const std::string server = account_.server;
  account_ = {};
  if (!server.empty()) {
    next_server_ = server;
    store_->SetKv("next_server", server);
  }
  api_.ClearDevice();
  removed_ = removed;
  if (removed) store_->SetKv("removed", "1");
  status_state_ = removed ? "removed" : "signed_out";
  status_message_ = removed ? "This device was removed from sync." : "";
  Notify();
}

void Engine::Shutdown() {
  if (shut_down_) return;
  StopSyncing();
  for (auto& [wire, slot] : slots_) {
    if (slot.started) slot.adapter->Stop();
  }
  slots_.clear();
  if (loaded_) store_->SetKv("hlc", std::to_string(clock_.last()));
  shut_down_ = true;
  pairing_.reset();
  store_->Shutdown();
  veyra::crypto::Wipe(sign_sk_);
  veyra::crypto::Wipe(box_sk_);
  veyra::crypto::Wipe(ark_);
  veyra::crypto::Wipe(prev_ark_);
  veyra::crypto::Wipe(vault_);
}

void Engine::Notify() {
  if (shut_down_) return;
  auto copy = observers_;
  for (Observer* o : copy) {
    if (observers_.count(o)) o->OnSyncChanged();
  }
}

void Engine::AddLog(const std::string& kind, const std::string& collection,
                    const std::string& message) {
  LogEntry e{env_->NowMs(), kind, collection, message};
  log_.insert(log_.begin(), e);
  if (log_.size() > 300) log_.resize(300);
  store_->AppendLog(e);
}

void Engine::SetError(const std::string& message) {
  status_state_ = "error";
  status_message_ = message;
  last_error_ms_ = env_->NowMs();
}

EngineStatus Engine::Status() const {
  EngineStatus s;
  s.state = loaded_ ? status_state_ : "loading";
  s.message = status_message_;
  s.server = signed_in() || keys_locked_ ? account_.server : next_server_;
  s.username = account_.username;
  s.account_id = account_.account_id;
  s.device_id = account_.device_id;
  s.device_name = account_.device_name.empty() ? config_.device_name : account_.device_name;
  s.last_sync_ms = last_sync_ms_;
  for (const auto& [wire, c] : collections_) s.last_sync_ms = std::max(s.last_sync_ms, c.last_sync_ms);
  s.last_error_ms = last_error_ms_;
  s.stream_connected = stream_connected_;
  s.rollback_warning = rollback_warning_;
  s.recovery_kit_pending = !pending_recovery_key_.empty();
  s.pending_changes = outbox_size_for_testing();
  for (const auto& [wire, slot] : slots_) {
    s.collections.push_back(wire);
    auto c = collections_.find(wire);
    if (MeteredDeferred(slot) || (c != collections_.end() && MeteredUploadDeferred(slot, c->second))) {
      s.deferred.push_back(wire);
    }
  }
  s.epoch = account_.epoch;
  s.rotation_pending = signed_in() && rotation_pending();
  s.metered_mode = metered_mode_;
  s.on_metered = on_metered_;
  s.keys_locked = keys_locked_;
  return s;
}

EngineInternals Engine::Internals() const {
  EngineInternals in;
  in.status = Status();
  in.server_id = account_.server_id;
  in.stream_connected = stream_connected_;
  in.last_event_ms = stream_last_data_ms_;
  in.reconnect_delay_ms = stream_backoff_ms_;
  in.poll_delay_ms = poll_delay_ms_;
  for (const auto& [wire, slot] : slots_) {
    CollectionDiagnostics d;
    d.name = wire;
    d.type = slot.type;
    if (auto it = collections_.find(wire); it != collections_.end()) {
      const CollectionState& c = it->second;
      d.last_seq = c.last_seq;
      d.max_seen_seq = c.max_seen_seq;
      for (const auto& [rid, r] : c.records) d.records += r.version > 0;
      d.pending = static_cast<int>(c.outbox.size());
      for (const auto& [rid, e] : c.outbox) {
        if (e.conflicts >= kMaxConflictsInARow) ++d.stuck;
        if (!d.oldest_pending_ms || (e.created_ms && e.created_ms < d.oldest_pending_ms)) d.oldest_pending_ms = e.created_ms;
      }
      d.full_resync = c.resync;
      d.last_sync_ms = c.last_sync_ms;
      d.deferred = MeteredDeferred(slot) || MeteredUploadDeferred(slot, c);
    }
    if (auto n = notes_.find(wire); n != notes_.end()) {
      d.last_error = n->second.last_error;
      d.last_error_ms = n->second.last_error_ms;
    }
    in.collections.push_back(std::move(d));
  }
  return in;
}

bool Engine::ResetCollection(const std::string& wire, std::string* why) {
  if (!syncing_ || !keys_ok_ || rotation_busy_) {
    *why = "Sync is not connected right now.";
    return false;
  }
  if (!FindSlot(wire)) {
    *why = "This device does not sync that collection.";
    return false;
  }
  AddLog("info", wire, "Reset requested on this device: deleting the collection on the server.");
  api_.Call("DELETE", "/v1/collections/" + wire, nullptr, true, [this, wire](const ApiError* err, const Bytes&) {
    if (!syncing_) return;
    if (err && err->status != 404) {
      NoteError(wire, err->code + ": " + err->message);
      AddLog("error", wire, "Reset failed: " + err->message);
      Notify();
      return;
    }
    // Uploaded again from this device's data (CollectAll after a full read of the now empty
    // collection); the other devices get 410 and merge theirs back (SYNC-046).
    CollectionState& c = collections_[wire];
    c.records.clear();
    c.outbox.clear();
    c.resync = true;
    c.last_seq = 0;
    store_->DeleteCollection(wire);
    store_->SaveCollection(wire, c);
    notes_.erase(wire);
    MarkDirty(wire);
    Pump();
    Notify();
  });
  return true;
}

void Engine::NoteError(const std::string& wire, const std::string& message) {
  if (wire.empty()) return;
  CollectionNote& n = notes_[wire];
  n.last_error = message;
  n.last_error_ms = env_->NowMs();
}

// ---------------------------------------------------------------- metered networks (SYNC-014)

bool Engine::MeteredDeferred(const Slot& s) const {
  if (!on_metered_ || metered_mode_ == "all") return false;
  if (metered_mode_ == "none") return true;
  return s.type == "history";  // history_deletes is small and carries deletes: it never waits
}

bool Engine::MeteredUploadDeferred(const Slot& s, const CollectionState& c) const {
  if (!on_metered_ || metered_mode_ == "all") return false;
  if (MeteredDeferred(s)) return true;
  // A large first upload (first sync, reset, key rotation) waits too; ordinary edits do not.
  constexpr size_t kLargeUpload = 1u << 20;
  size_t bytes = 0;
  for (const auto& [rid, e] : c.outbox) bytes += e.payload.size();
  return bytes > kLargeUpload;
}

void Engine::SetNetworkMetered(bool metered) {
  if (metered == on_metered_) return;
  on_metered_ = metered;
  AddLog("info", "", metered ? "Metered network: history (and large uploads) wait." : "Unmetered network again.");
  if (!metered && syncing_) {
    for (auto& [wire, slot] : slots_) MarkDirty(wire);
    Pump();
  }
  Notify();
}

bool Engine::SetMeteredMode(const std::string& mode, std::string* why) {
  if (mode != "all" && mode != "except_history" && mode != "none") {
    *why = "unknown mode";
    return false;
  }
  const bool relaxed = (mode == "all" && metered_mode_ != "all") || (mode == "except_history" && metered_mode_ == "none");
  metered_mode_ = mode;
  store_->SetKv("metered_mode", mode);
  if (relaxed && syncing_) {
    for (auto& [wire, slot] : slots_) MarkDirty(wire);
    Pump();
  }
  Notify();
  return true;
}

int Engine::outbox_size_for_testing() const {
  size_t n = 0;
  for (const auto& [wire, c] : collections_) n += c.outbox.size();
  return static_cast<int>(n);
}

const CollectionState* Engine::collection_for_testing(const std::string& wire) const {
  auto it = collections_.find(wire);
  return it == collections_.end() ? nullptr : &it->second;
}

bool Engine::SetServer(const std::string& url, std::string* why) {
  if (signed_in() || keys_locked_) {
    *why = "Sign out before changing the sync server.";
    return false;
  }
  const bool http = url.rfind("http://", 0) == 0, https = url.rfind("https://", 0) == 0;
  if ((!http && !https) || url.size() > 512 || url.find('@') != std::string::npos ||
      url.find('#') != std::string::npos || url.find('?') != std::string::npos ||
      url.size() <= (http ? 7u : 8u)) {
    *why = "Enter an address like http://100.74.232.97:8788/";
    return false;
  }
  next_server_ = url;
  store_->SetKv("next_server", url);
  Notify();
  return true;
}

// ---------------------------------------------------------------- profiles / slots

void Engine::SetProfilesAdapter(std::unique_ptr<CollectionAdapter> adapter) {
  if (profiles_adapter_) {
    auto it = slots_.find("profiles");
    if (it != slots_.end() && it->second.started) it->second.adapter->Stop();
    if (it != slots_.end()) slots_.erase(it);
  }
  profiles_adapter_ = std::move(adapter);
  RebuildSlots();
}

void Engine::AddAccountAdapter(std::unique_ptr<CollectionAdapter> adapter) {
  if (!adapter || adapter->per_profile()) return;
  const std::string type = adapter->type();
  if (type == "profiles" || !ValidWireName(type)) return;
  if (auto it = slots_.find(type); it != slots_.end()) {
    if (it->second.started) it->second.adapter->Stop();
    pending_.erase(type);
    dirty_.erase(type);
    slots_.erase(it);
  }
  account_adapters_[type] = std::move(adapter);
  RebuildSlots();
}

void Engine::AttachProfile(const std::string& profile_dir,
                           std::vector<std::unique_ptr<CollectionAdapter>> adapters,
                           std::function<std::string()> sync_id) {
  DetachProfile(profile_dir);
  ProfileEntry& e = profiles_[profile_dir];
  e.adapters = std::move(adapters);
  e.sync_id = std::move(sync_id);
  RebuildSlots();
}

void Engine::DetachProfile(const std::string& profile_dir) {
  auto it = profiles_.find(profile_dir);
  if (it == profiles_.end()) return;
  ProfileEntry gone = std::move(it->second);
  profiles_.erase(it);
  RebuildSlots();  // Stops the adapters before they are destroyed with |gone|.
}

ProfileSyncSettings Engine::ProfileSettings(const std::string& profile_dir) const {
  auto it = profile_settings_.find(profile_dir);
  if (it != profile_settings_.end()) return it->second;
  // Default: on with every type. A profile only syncs once it is linked to an account profile (it has a
  // sync ID: the profiles adapter links the Default profile at the first sync, "Sync this profile" links
  // others), so this switch is the user's way to pause a linked profile.
  ProfileSyncSettings s;
  s.enabled = true;
  for (const char* t : kProfileTypes) s.types.push_back(t);
  return s;
}

void Engine::SetProfileSync(const std::string& profile_dir, bool enabled,
                            const std::vector<std::string>& types) {
  ProfileSyncSettings s;
  s.enabled = enabled;
  for (const char* t : kProfileTypes) {
    if (std::find(types.begin(), types.end(), t) != types.end()) s.types.push_back(t);
  }
  profile_settings_[profile_dir] = s;
  store_->SaveProfile(profile_dir, s);
  RebuildSlots();
  Pump();
  Notify();
}

void Engine::RefreshCollections() {
  RebuildSlots();
  Pump();
}

Engine::Slot* Engine::FindSlot(const std::string& wire) {
  auto it = slots_.find(wire);
  return it == slots_.end() ? nullptr : &it->second;
}

void Engine::RebuildSlots() {
  std::map<std::string, Slot> want;
  if (loaded_ && signed_in() && syncing_) {
    if (profiles_adapter_) {
      want["profiles"] = Slot{"profiles", profiles_adapter_->type(), "", profiles_adapter_.get()};
    }
    for (auto& [type, adapter] : account_adapters_) want[type] = Slot{type, type, "", adapter.get()};
    for (auto& [dir, entry] : profiles_) {
      const ProfileSyncSettings s = ProfileSettings(dir);
      if (!s.enabled || !entry.sync_id) continue;
      const std::string sid = entry.sync_id();
      for (auto& adapter : entry.adapters) {
        if (!adapter) continue;
        const std::string type = adapter->type();
        std::string wire = type;
        if (adapter->per_profile()) {
          if (sid.empty()) continue;
          const std::string sw = type == "history_deletes" ? "history" : type;
          if (std::find(s.types.begin(), s.types.end(), sw) == s.types.end()) continue;
          wire = type + "_" + sid;
        }
        if (!ValidWireName(wire) || want.count(wire)) continue;
        want[wire] = Slot{wire, type, dir, adapter.get()};
      }
    }
  }
  for (auto it = slots_.begin(); it != slots_.end();) {
    auto w = want.find(it->first);
    if (w == want.end() || w->second.adapter != it->second.adapter) {
      if (it->second.started) it->second.adapter->Stop();
      pending_.erase(it->first);
      dirty_.erase(it->first);
      it = slots_.erase(it);
    } else {
      ++it;
    }
  }
  for (auto& [wire, slot] : want) {
    if (slots_.count(wire)) continue;
    Slot& s = slots_[wire] = slot;
    if (!collections_.count(wire)) {
      collections_[wire] = CollectionState{};
      store_->SaveCollection(wire, collections_[wire]);
    }
    std::weak_ptr<bool> alive = alive_;
    const std::string w = wire;
    s.adapter->Start(this, [this, alive, w](OutgoingRecord rec) {
      auto a = alive.lock();
      if (a && *a && !shut_down_) OnLocalChange(w, std::move(rec));
    });
    s.started = true;
    MarkDirty(wire);
  }
}

const Bytes& Engine::RootKey(const Slot& s) const {
  return s.type == "passwords" ? vault_ : ark_;
}

CollectionKeys Engine::KeysFor(const Slot& s) const {
  auto it = keys_cache_.find(s.wire);
  if (it != keys_cache_.end()) return it->second;
  CollectionKeys k = DeriveCollectionKeys(RootKey(s), s.wire, account_.epoch);
  keys_cache_[s.wire] = k;
  return k;
}

std::string Engine::PlainHash(const Bytes& plain) { return B64u(Blake2b(plain, {}, 16)); }

// ---------------------------------------------------------------- local changes / outbox

void Engine::OnLocalChange(const std::string& wire, OutgoingRecord rec) {
  if (!FindSlot(wire)) return;
  if (rec.natural_id.empty()) return;
  // Into the outbox (and sync.db) at once: adapters treat a handed-over record as taken care of, so a
  // crash during the debounce must not lose it. Only the upload waits for the debounce (SYNC-004).
  Enqueue(wire, rec);
  MarkDirty(wire);
  if (flush_scheduled_) return;
  flush_scheduled_ = true;
  env_->PostDelayed(config_.debounce_ms, Guard([this] {
    flush_scheduled_ = false;
    FlushPending();
  }));
}

void Engine::FlushPending() {
  // Records are already in the outbox (OnLocalChange); start the upload.
  store_->SetKv("hlc", std::to_string(clock_.last()));
  Pump();
  Notify();
}

void Engine::Encrypt(const Slot& s, OutboxEntry& e) {
  const CollectionKeys k = KeysFor(s);
  // zstd for bodies of 512 bytes or more when that is smaller (3.2, SYNC-013).
  e.payload = SealRecordCompressed(k.enc, account_.epoch, s.wire, e.record_id, e.expected_version + 1, e.plain);
}

void Engine::Enqueue(const std::string& wire, const OutgoingRecord& rec) {
  Slot* s = FindSlot(wire);
  if (!s || RootKey(*s).size() != kKeySize) {
    if (s) AddLog("error", wire, "No key for this collection (vault key missing); change not uploaded.");
    return;
  }
  const CollectionKeys k = KeysFor(*s);
  CollectionState& c = collections_[wire];
  OutboxEntry e;
  e.record_id = RecordId(k.id, rec.natural_id);
  e.natural_id = rec.natural_id;
  e.op_id = veyra::crypto::RandomBytes(16);
  auto rs = c.records.find(e.record_id);
  e.expected_version = rs == c.records.end() ? 0 : rs->second.version;
  e.deleted = rec.deleted;
  e.ttl_seconds = rec.ttl_seconds;
  e.plain = rec.plain_record;
  e.created_ms = env_->NowMs();
  Encrypt(*s, e);
  store_->PutOutbox(wire, e);
  c.outbox[e.record_id] = std::move(e);
}

std::optional<IncomingRecord> Engine::DecryptRecord(const Slot& s, const api::Record& r,
                                                    std::string* why) {
  const auto epoch = EnvelopeEpoch(r.payload);
  if (!epoch) {
    *why = "malformed envelope";
    return std::nullopt;
  }
  if (*epoch < account_.epoch) {
    // Written under a key replaced by a rotation (3.6): its record ID belongs to the old epoch too,
    // and the writer uploads the same data again under the new key. Not an integrity error.
    *why = kOldEpoch;
    return std::nullopt;
  }
  if (*epoch > account_.epoch) {
    *why = kNewerEpoch;  // A rotation this device has not learned yet: the caller checks the keys.
    return std::nullopt;
  }
  const CollectionKeys k = KeysFor(s);
  auto plain = OpenRecord(k.enc, s.wire, r.record_id, r.version, r.payload);
  if (!plain) {
    *why = "decryption failed";
    return std::nullopt;
  }
  api::PlainRecordHeader h;
  if (!h.Decode(*plain)) {
    *why = "unreadable record";
    return std::nullopt;
  }
  if (h.deleted != r.deleted) {
    *why = "deleted flag differs from the encrypted record";
    return std::nullopt;
  }
  if (h.hlc) clock_.Observe(h.hlc);
  return IncomingRecord{std::move(*plain), r.deleted};
}

// ---------------------------------------------------------------- sync loop

void Engine::StartSyncing() {
  if (!signed_in()) return;
  syncing_ = true;
  keys_ok_ = false;
  removed_ = false;
  status_state_ = "syncing";
  api_.SetServer(account_.server);
  api_.SetDevice(account_.server_id, account_.device_id, sign_sk_);
  RebuildSlots();
  CheckKeys([this](bool ok) {
    if (!ok) return;
    for (auto& [wire, slot] : slots_) MarkDirty(wire);
    Pump();
    OpenStream();
    RemovePreviousDevice();
  });
  Notify();
}

void Engine::StopSyncing() {
  syncing_ = false;
  keys_ok_ = false;
  ++stream_generation_;
  ++poll_generation_;
  stream_.reset();
  stream_connected_ = false;
  dirty_.clear();
  busy_.clear();
  for (auto& [wire, slot] : slots_) {
    if (slot.started) slot.adapter->Stop();
  }
  slots_.clear();
  pending_.clear();
}

void Engine::SyncNow() {
  if (keys_locked_ && loaded_ && !shut_down_) {
    // "Try again": read the keys once more. Still refused: stays as it is; definitely gone: signed
    // out as at a start; readable: syncs.
    int os_error = 0;
    const veyra::crypto::KeystoreStatus keys = LoadKeys(&os_error);
    UseLoadedKeys(keys, os_error);
    Notify();
    return;
  }
  if (!syncing_) return;
  for (auto& [wire, c] : collections_) {
    for (auto& [rid, e] : c.outbox) e.conflicts = 0;
  }
  retry_delay_ms_ = 0;
  status_state_ = "syncing";
  Notify();
  // "Sync now" always checks the key bundle first: it notices a rotated key, a removed device or a
  // deleted account even when no collection has anything to do.
  CheckKeys([this](bool ok) {
    if (!ok || !syncing_) return;
    if (!stream_ && !stream_connected_) OpenStream();
    for (auto& [wire, slot] : slots_) MarkDirty(wire);
    Pump();
    RemovePreviousDevice();
    Notify();
  });
}

void Engine::MarkDirty(const std::string& wire) {
  if (slots_.count(wire)) dirty_.insert(wire);
}

void Engine::Pump() {
  if (!syncing_ || !keys_ok_ || !busy_.empty() || rotation_busy_) return;
  while (!dirty_.empty()) {
    // "profiles" first: the per-profile collections are named after the sync IDs it assigns.
    auto first = dirty_.count("profiles") ? dirty_.find("profiles") : dirty_.begin();
    // Then the universal clipboard (SYNC-019): a copy should reach the other devices within seconds, not after a
    // history or bookmarks cycle that happens to be due at the same time.
    if (*first != "profiles") {
      auto clip = std::find_if(dirty_.begin(), dirty_.end(),
                               [](const std::string& w) { return w.rfind("clipboard_", 0) == 0; });
      // Next the small collections a person watches change on the other screen: pinned tabs (SYNC-050) and ambient
      // mixes (AMB-011) go before history or bookmarks that happen to be due at the same time.
      if (clip == dirty_.end()) {
        clip = std::find_if(dirty_.begin(), dirty_.end(), [](const std::string& w) {
          return w.rfind("pinnedtabs_", 0) == 0 || w.rfind("ambient_", 0) == 0 || w.rfind("spaces_", 0) == 0;
        });
      }
      if (clip != dirty_.end()) first = clip;
    }
    const std::string wire = *first;
    dirty_.erase(first);
    Slot* slot = FindSlot(wire);
    if (!slot) continue;
    // Metered network (SYNC-014): marked dirty again when the network or the setting changes.
    if (MeteredDeferred(*slot)) continue;
    busy_ = wire;
    if (status_state_ != "error" || status_message_.empty()) status_state_ = "syncing";
    const CollectionState& c = collections_[wire];
    Download(wire, c.resync ? 0 : c.last_seq, c.resync);
    return;
  }
  if (status_state_ == "syncing") {
    status_state_ = "ok";
    if (!rollback_warning_) status_message_.clear();
    Notify();
  }
}

void Engine::Download(const std::string& wire, uint64_t since, bool full, uint64_t purged,
                      int restarts) {
  std::string path = "/v1/collections/" + wire + "/changes?since=" + std::to_string(since) +
                     "&limit=1000";
  // Later pages of a full read carry the purge horizon of its first page: the server then pages on
  // instead of answering 410, unless compaction ran in between (server 0.2.1, SYNC_PROTOCOL 6).
  if (full && since > 0) path += "&purged=" + std::to_string(purged);
  api_.Call("GET", path, nullptr, true, [this, wire, since, full, purged, restarts](const ApiError* err,
                                                                                    const Bytes& body) {
    if (!syncing_ || busy_ != wire) return;
    Slot* s = FindSlot(wire);
    if (!s) {
      CycleDone(wire, nullptr);
      return;
    }
    CollectionState& c = collections_[wire];
    if (err) {
      if (err->status == 410 && full && since > 0) {
        // Compaction between two pages of a full read: start it again from 0. A server that keeps
        // answering 410 here (older than 0.2.1, which ignores |purged|) would make that loop forever:
        // after two restarts, stop this collection with an error and try again later.
        if (restarts < 2) {
          AddLog("info", wire, "The server compacted during a full resync; starting it again.");
          Download(wire, 0, true, 0, restarts + 1);
          return;
        }
        AddLog("error", wire, "Full resync could not page past the server's purge horizon.");
        ApiError e{410, "resync_paging", "The sync server could not page a full resync of " + wire + ".", 0};
        CycleDone(wire, &e);
        return;
      }
      if (err->status == 410) {
        // Compaction removed tombstones we may not have seen: full resync with merge (6, 12.4).
        AddLog("info", wire, "Server asked for a full resync.");
        c.resync = true;
        c.last_seq = 0;
        store_->SaveCollection(wire, c);
        Download(wire, 0, true, 0, restarts);
        return;
      }
      CycleDone(wire, err);
      return;
    }
    api::ChangesResponse resp;
    if (!resp.Decode(body)) {
      ApiError e{200, "bad_response", "The sync server sent an unreadable answer.", 0};
      CycleDone(wire, &e);
      return;
    }
    if (resp.seq < c.max_seen_seq) {
      rollback_warning_ = true;
      status_message_ = "The sync server presented older data than before (restored backup?).";
      AddLog("rollback", wire,
             "Collection head " + std::to_string(resp.seq) + " below seen " +
                 std::to_string(c.max_seen_seq));
    }
    c.max_seen_seq = std::max(c.max_seen_seq, resp.seq);
    std::vector<IncomingRecord> incoming;
    // Server versions and hashes of the decrypted records: recorded only once the adapter applied
    // them (ApplyResult::applied), so a record it could not store is downloaded and merged again.
    std::vector<std::pair<std::string, RecordState>> staged;
    int old_epoch = 0;
    bool newer_epoch = false;
    if (full && since == 0) full_seen_[wire].clear();
    for (const api::Record& r : resp.records) {
      if (full) full_seen_[wire].insert(r.record_id);
      RecordState& rs = c.records[r.record_id];
      if (r.version < rs.max_version) {
        rollback_warning_ = true;
        status_message_ = "The sync server presented older data than before (restored backup?).";
        AddLog("rollback", wire, "Record version " + std::to_string(r.version) + " below seen " +
                                     std::to_string(rs.max_version));
      }
      rs.max_version = std::max(rs.max_version, r.version);
      std::string why;
      auto rec = DecryptRecord(*s, r, &why);
      if (!rec) {
        if (why == kNewerEpoch) {
          newer_epoch = true;
          break;
        }
        if (why == kOldEpoch) {
          ++old_epoch;
        } else {
          AddLog("integrity", wire, "Record ignored: " + why);
        }
        rs.version = r.version;
        store_->SaveRecord(wire, r.record_id, rs);
        continue;
      }
      RecordState next_rs = rs;
      next_rs.version = r.version;
      next_rs.plain_hash = PlainHash(rec->plain_record);
      staged.emplace_back(r.record_id, next_rs);
      // A pending local write of the same record is re-based on the downloaded version (12.3).
      auto ob = c.outbox.find(r.record_id);
      if (ob != c.outbox.end() && ob->second.expected_version != r.version) {
        OutgoingRecord local{ob->second.natural_id, ob->second.plain, ob->second.deleted,
                             ob->second.ttl_seconds};
        OutgoingRecord merged = s->adapter->MergeConflict(local, *rec);
        ob->second.plain = merged.plain_record;
        ob->second.deleted = merged.deleted;
        ob->second.expected_version = r.version;
        ob->second.op_id = veyra::crypto::RandomBytes(16);
        Encrypt(*s, ob->second);
        store_->PutOutbox(wire, ob->second);
      }
      incoming.push_back(std::move(*rec));
    }
    if (newer_epoch) {
      // Written under a key this device does not have yet (another device rotated): learn it first;
      // the rotation turns every collection into a full resync, so nothing here is lost.
      AddLog("info", wire, "Records under a newer key epoch: checking the account key.");
      if (busy_ == wire) busy_.clear();
      keys_ok_ = false;
      CheckKeys([this](bool ok) {
        if (ok) Pump();
      });
      return;
    }
    if (old_epoch) {
      notes_[wire].old_epoch_skipped += old_epoch;
      AddLog("info", wire, "Skipped " + std::to_string(old_epoch) + " records of an older key epoch.");
    }
    const uint64_t next = std::max(resp.next_since, since);
    const uint64_t horizon = since == 0 ? resp.purged_seq : purged;
    auto after = [this, wire, full, next, horizon, restarts, more = resp.more,
                  staged = std::move(staged)](ApplyResult result) {
      if (!syncing_ || busy_ != wire || !FindSlot(wire)) return;
      if (!result.applied) {
        DeferCycle(wire, "The local data store was not available; these changes are downloaded again later.");
        return;
      }
      CollectionState& cur = collections_[wire];
      for (const auto& [rid, rs] : staged) {
        cur.records[rid] = rs;
        store_->SaveRecord(wire, rid, rs);
      }
      for (const OutgoingRecord& r : result.upload) Enqueue(wire, r);
      if (more) {
        Download(wire, next, full, horizon, restarts);
        return;
      }
      CollectionState& cs = collections_[wire];
      cs.last_seq = next;
      store_->SaveCollection(wire, cs);
      FinishDownload(wire, full);
    };
    if (incoming.empty()) {
      after(ApplyResult{});
      return;
    }
    // An adapter that never answers (its store shut down with writes queued) must not stall the whole
    // loop: after a minute the cycle is deferred and a late answer is ignored.
    const int gen = ++apply_generation_;
    env_->PostDelayed(kApplyTimeoutMs, Guard([this, wire, gen] {
      if (gen != apply_generation_ || busy_ != wire) return;
      ++apply_generation_;
      DeferCycle(wire, "The local data store did not answer; retrying later.");
    }));
    std::weak_ptr<bool> alive = alive_;
    s->adapter->ApplyRemoteResult(std::move(incoming), [this, alive, after, gen](ApplyResult result) {
      auto a = alive.lock();
      if (!a || !*a || shut_down_ || gen != apply_generation_) return;
      ++apply_generation_;
      after(std::move(result));
    });
  });
}

void Engine::DeferCycle(const std::string& wire, const std::string& why) {
  if (busy_ == wire) busy_.clear();
  AddLog("error", wire, why);
  NoteError(wire, why);
  dirty_.erase(wire);
  retry_delay_ms_ = std::min(kMaxRetryMs, std::max(2000, retry_delay_ms_ * 2));
  // The retry marks every collection dirty again (ScheduleRetry -> Pump after keys check / conflicts).
  env_->PostDelayed(retry_delay_ms_, Guard([this, wire] {
    MarkDirty(wire);
    Pump();
  }));
  Pump();
  Notify();
}

void Engine::FinishDownload(const std::string& wire, bool full) {
  Slot* s = FindSlot(wire);
  if (!s) {
    CycleDone(wire, nullptr);
    return;
  }
  if (!full) {
    Upload(wire);
    return;
  }
  // Records the full read did not return are no longer on the server (reset, compaction): forget
  // them, so the comparison below uploads the local copies again (with expected version 0).
  {
    CollectionState& c = collections_[wire];
    const std::set<std::string>& seen = full_seen_[wire];
    for (auto it = c.records.begin(); it != c.records.end();) {
      if (seen.count(it->first)) {
        ++it;
        continue;
      }
      if (auto ob = c.outbox.find(it->first); ob != c.outbox.end() && ob->second.expected_version != 0) {
        ob->second.expected_version = 0;
        ob->second.op_id = veyra::crypto::RandomBytes(16);
        Encrypt(*s, ob->second);
        store_->PutOutbox(wire, ob->second);
      }
      store_->SaveRecord(wire, it->first, RecordState{});
      it = c.records.erase(it);
    }
    full_seen_.erase(wire);
  }
  // First sync / reset: upload every local item the server lacks or holds differently (12.4).
  std::weak_ptr<bool> alive = alive_;
  s->adapter->CollectAll([this, alive, wire](std::vector<OutgoingRecord> all) {
    auto a = alive.lock();
    if (!a || !*a || shut_down_ || !syncing_ || busy_ != wire) return;
    Slot* slot = FindSlot(wire);
    if (!slot) {
      CycleDone(wire, nullptr);
      return;
    }
    CollectionState& c = collections_[wire];
    const CollectionKeys k = KeysFor(*slot);
    int queued = 0;
    for (const OutgoingRecord& r : all) {
      const std::string rid = RecordId(k.id, r.natural_id);
      auto rs = c.records.find(rid);
      if (rs != c.records.end() && rs->second.plain_hash == PlainHash(r.plain_record) &&
          !c.outbox.count(rid)) {
        continue;  // The server already has exactly this.
      }
      if (rs == c.records.end() && r.deleted) continue;  // Nothing to delete there.
      Enqueue(wire, r);
      ++queued;
    }
    c.resync = false;
    store_->SaveCollection(wire, c);
    if (queued) AddLog("info", wire, "First sync: " + std::to_string(queued) + " local items to upload.");
    Upload(wire);
  });
}

void Engine::Upload(const std::string& wire) {
  Slot* s = FindSlot(wire);
  if (!s) {
    CycleDone(wire, nullptr);
    return;
  }
  CollectionState& c = collections_[wire];
  if (MeteredUploadDeferred(*s, c)) {
    // Over 1 MiB waiting on a metered network (a first upload): kept in the outbox until unmetered.
    CycleDone(wire, nullptr);
    return;
  }
  api::BatchRequest req;
  std::vector<std::pair<std::string, Bytes>> sent;  // record ID, op ID
  size_t bytes = 0;
  for (auto& [rid, e] : c.outbox) {
    if (e.conflicts >= kMaxConflictsInARow) continue;
    if (req.ops.size() >= kMaxBatchOps || bytes + e.payload.size() > kMaxBatchBytes) break;
    api::WriteOp op;
    op.op_id = e.op_id;
    op.record_id = rid;
    op.expected_version = e.expected_version;
    op.deleted = e.deleted;
    op.payload = e.payload;
    op.ttl_seconds = e.ttl_seconds;
    bytes += e.payload.size();
    ++e.attempts;
    sent.emplace_back(rid, e.op_id);
    req.ops.push_back(std::move(op));
  }
  if (req.ops.empty()) {
    CycleDone(wire, nullptr);
    return;
  }
  const Bytes body = req.Encode();
  api_.Call("POST", "/v1/collections/" + wire + "/batch", &body, true,
            [this, wire, sent](const ApiError* err, const Bytes& rb) {
              if (!syncing_ || busy_ != wire) return;
              Slot* slot = FindSlot(wire);
              if (!slot) {
                CycleDone(wire, nullptr);
                return;
              }
              if (err) {
                CycleDone(wire, err);
                return;
              }
              api::BatchResponse resp;
              if (!resp.Decode(rb) || resp.results.size() != sent.size()) {
                ApiError e{200, "bad_response", "The sync server sent an unreadable answer.", 0};
                CycleDone(wire, &e);
                return;
              }
              CollectionState& c = collections_[wire];
              c.max_seen_seq = std::max(c.max_seen_seq, resp.seq);
              std::vector<IncomingRecord> server_copies;
              bool retry = false;
              for (size_t i = 0; i < sent.size(); ++i) {
                const std::string& rid = sent[i].first;
                const api::WriteResult& res = resp.results[i];
                RecordState& rs = c.records[rid];
                auto it = c.outbox.find(rid);
                const bool same = it != c.outbox.end() && it->second.op_id == sent[i].second;
                if (res.status == api::WriteResult::kApplied) {
                  rs.version = res.version;
                  rs.max_version = std::max(rs.max_version, res.version);
                  if (same) {
                    rs.plain_hash = PlainHash(it->second.plain);
                    c.outbox.erase(it);
                    store_->DeleteOutbox(wire, rid);
                  } else if (it != c.outbox.end()) {
                    // Superseded by a newer local change while in flight: re-base that one.
                    it->second.expected_version = res.version;
                    Encrypt(*slot, it->second);
                    store_->PutOutbox(wire, it->second);
                    retry = true;
                  }
                  store_->SaveRecord(wire, rid, rs);
                } else if (res.status == api::WriteResult::kConflict) {
                  if (it == c.outbox.end()) continue;
                  OutboxEntry& e = it->second;
                  ++e.conflicts;
                  if (res.has_current) {
                    rs.version = res.current.version;
                    rs.max_version = std::max(rs.max_version, res.current.version);
                    std::string why;
                    auto cur = DecryptRecord(*slot, res.current, &why);
                    if (cur) {
                      rs.plain_hash = PlainHash(cur->plain_record);
                      OutgoingRecord local{e.natural_id, e.plain, e.deleted, e.ttl_seconds};
                      OutgoingRecord merged = slot->adapter->MergeConflict(local, *cur);
                      e.plain = merged.plain_record;
                      e.deleted = merged.deleted;
                      server_copies.push_back(std::move(*cur));
                      AddLog("conflict", wire, "Merged a concurrent change.");
                    } else {
                      AddLog("integrity", wire, "Conflict with an unreadable record: " + why);
                    }
                    e.expected_version = res.current.version;
                  } else {
                    rs.version = 0;  // The record no longer exists on the server.
                    e.expected_version = 0;
                  }
                  store_->SaveRecord(wire, rid, rs);
                  e.op_id = veyra::crypto::RandomBytes(16);
                  Encrypt(*slot, e);
                  store_->PutOutbox(wire, e);
                  if (e.conflicts >= kMaxConflictsInARow) {
                    AddLog("conflict", wire, "Gave up after 5 conflicts in a row; retrying later.");
                  } else {
                    retry = true;
                  }
                } else {
                  AddLog("error", wire, "Write rejected: " + (res.error.empty() ? std::string("unknown") : res.error));
                  if (same) {
                    c.outbox.erase(it);
                    store_->DeleteOutbox(wire, rid);
                  }
                }
              }
              // More to send (a full batch, or merged conflicts)?
              bool more = retry;
              for (const auto& [rid, e] : c.outbox) {
                if (e.conflicts < kMaxConflictsInARow) more = true;
              }
              auto next = [this, wire, more] {
                if (!syncing_ || busy_ != wire) return;
                if (more) {
                  Upload(wire);
                } else {
                  CycleDone(wire, nullptr);
                }
              };
              if (server_copies.empty()) {
                next();
                return;
              }
              // Local state learns the server's copy too (collection_adapter.h, MergeConflict).
              std::weak_ptr<bool> alive = alive_;
              // Not applied (store unavailable): the merged upload already carries the server's values,
              // and the record comes back with the next download (its seq is above last_seq).
              slot->adapter->ApplyRemoteResult(std::move(server_copies),
                                               [this, alive, wire, next](ApplyResult result) {
                                                 auto a = alive.lock();
                                                 if (!a || !*a || shut_down_) return;
                                                 if (FindSlot(wire) && result.applied) {
                                                   for (const OutgoingRecord& r : result.upload) Enqueue(wire, r);
                                                 }
                                                 next();
                                               });
            });
}

void Engine::CycleDone(const std::string& wire, const ApiError* err) {
  if (busy_ == wire) busy_.clear();
  const int64_t now = env_->NowMs();
  if (err) {
    last_error_ms_ = now;
    if (err->status == 401 && (err->code == "device_revoked" || err->code == "unauthorized")) {
      return;  // OnRevoked took over.
    }
    MarkDirty(wire);
    NoteError(wire, err->code + ": " + err->message);
    if (err->status == 0) {
      status_state_ = "offline";
      status_message_ = "Can't reach the sync server. Changes are kept and sent later.";
    } else if (err->status == 507) {
      SetError("The sync server's storage quota for this account is full.");
      dirty_.erase(wire);
    } else if (err->status != 429) {
      SetError("Sync failed: " + err->message);
      AddLog("error", wire, err->code + ": " + err->message);
    }
    const int base = err->retry_after_seconds > 0 ? static_cast<int>(err->retry_after_seconds) * 1000 : 0;
    retry_delay_ms_ = std::min(kMaxRetryMs, std::max({2000, retry_delay_ms_ * 2, base}));
    ScheduleRetry(retry_delay_ms_);
    Notify();
    return;
  }
  if (auto it = collections_.find(wire); it != collections_.end() && FindSlot(wire)) {
    it->second.last_sync_ms = now;
    store_->SaveCollection(wire, it->second);
  }
  last_sync_ms_ = now;
  retry_delay_ms_ = 0;
  // The profiles adapter may have assigned sync IDs: per-profile collections can start now.
  if (wire == "profiles") RebuildSlots();
  if (status_state_ == "offline" || status_state_ == "error") {
    status_state_ = "syncing";
    status_message_.clear();
  }
  store_->SetKv("hlc", std::to_string(clock_.last()));
  Pump();
  Notify();
}

void Engine::ScheduleRetry(int64_t delay_ms) {
  if (retry_scheduled_) return;
  retry_scheduled_ = true;
  env_->PostDelayed(delay_ms, Guard([this] {
    retry_scheduled_ = false;
    if (!syncing_) return;
    if (!keys_ok_) {
      CheckKeys([this](bool ok) {
        if (!ok) return;
        for (auto& [wire, slot] : slots_) MarkDirty(wire);
        Pump();
        if (!stream_) OpenStream();
      });
      return;
    }
    for (auto& [wire, c] : collections_) {
      for (auto& [rid, e] : c.outbox) e.conflicts = 0;
    }
    Pump();
  }));
}

void Engine::AdoptRotatedKeys(uint32_t epoch, const Bytes& ark, const Bytes& vault) {
  // The previous ARK still verifies the other devices' certificates until they write new ones.
  if (ark_.size() == kKeySize) {
    prev_ark_ = ark_;
    Bytes prev;
    AppendU32(prev, account_.epoch);
    Append(prev, prev_ark_);
    env_->KeyPut(kKeyArkPrev, prev);
    veyra::crypto::Wipe(prev);
  }
  ark_ = ark;
  account_.epoch = epoch;
  Bytes item;
  AppendU32(item, epoch);
  Append(item, ark_);
  if (!env_->KeyPut(kKeyArk, item)) AddLog("error", "", "Could not store the new account key in the OS keystore.");
  veyra::crypto::Wipe(item);
  if (vault.size() == kKeySize) {
    vault_ = vault;
    env_->KeyPut(kKeyVault, vault_);
  }
  store_->SetKv("epoch", std::to_string(account_.epoch));
  keys_cache_.clear();
  // Record IDs change with the epoch: forget per-record state, merge everything again (12.4). The
  // outbox goes too (sealed under the old keys); CollectAll hands the adapters' current state over.
  for (auto& [wire, c] : collections_) {
    c.records.clear();
    c.outbox.clear();
    c.resync = true;
    c.last_seq = 0;
    store_->DeleteCollection(wire);
    store_->SaveCollection(wire, c);
  }
  for (auto& [wire, slot] : slots_) MarkDirty(wire);
}

void Engine::WriteOwnCert() {
  if (sign_sk_.size() != 64 || box_pub_.size() != 32) return;
  api::SetCertRequest cert;
  const Bytes sign_pub(sign_sk_.begin() + 32, sign_sk_.end());  // libsodium: seed || public key
  cert.cert = DeviceCert(ark_, sign_pub, box_pub_);
  const Bytes body = cert.Encode();
  api_.Call("PUT", "/v1/devices/self/cert", &body, true, [this](const ApiError* err, const Bytes&) {
    if (err) AddLog("error", "", "Could not write this device's certificate: " + err->message);
  });
}

void Engine::CheckKeys(std::function<void(bool)> done) {
  api_.Call("GET", "/v1/keys", nullptr, true, [this, done](const ApiError* err, const Bytes& body) {
    if (!syncing_) return;
    if (err) {
      if (err->status == 401 && (err->code == "device_revoked" || err->code == "unauthorized")) return;
      if (err->status == 0) {
        status_state_ = "offline";
        status_message_ = "Can't reach the sync server. Changes are kept and sent later.";
      } else {
        SetError("Sync failed: " + err->message);
      }
      last_error_ms_ = env_->NowMs();
      retry_delay_ms_ = std::min(kMaxRetryMs, std::max(2000, retry_delay_ms_ * 2));
      ScheduleRetry(retry_delay_ms_);
      Notify();
      done(false);
      return;
    }
    api::GetKeysResponse keys;
    if (!keys.Decode(body)) {
      SetError("The sync server sent an unreadable key bundle.");
      Notify();
      done(false);
      return;
    }
    const api::KeyBundle& b = keys.bundle;
    // A rotation this device started and did not finish (engine_rotation.cc).
    if (!rotation_state_.empty() && ResumeRotation(keys, done)) return;
    if (b.epoch == account_.epoch && b.key_check == KeyCheck(ark_)) {
      if (vault_.empty() && b.vault_wrap.size() == 72) {
        if (auto v = UnwrapKey(VaultWrapKey(ark_), b.vault_wrap, kVaultWrapLabel, b.epoch)) {
          vault_ = *v;
          env_->KeyPut(kKeyVault, vault_);
        }
      }
      keys_ok_ = true;
      done(true);
      return;
    }
    // Key rotation (3.6): the new ARK sealed to this device's box key.
    if (keys.has_sealed_for_me && keys.sealed_for_me.epoch == b.epoch && box_sk_.size() == 32) {
      auto ark = OpenSealed(keys.sealed_for_me.sealed, box_pub_, box_sk_);
      if (ark && ark->size() == kKeySize && KeyCheck(*ark) == b.key_check && b.epoch > account_.epoch) {
        AddLog("info", "", "The account key was rotated (epoch " + std::to_string(b.epoch) + "); doing a full resync.");
        // The vault key is rotated with the ARK (3.6): wrapped under the new ARK's vault wrap key.
        Bytes vault = vault_;
        if (b.vault_wrap.size() == 72) {
          if (auto v = UnwrapKey(VaultWrapKey(*ark), b.vault_wrap, kVaultWrapLabel, b.epoch)) vault = *v;
        }
        AdoptRotatedKeys(b.epoch, *ark, vault);
        veyra::crypto::Wipe(*ark);
        veyra::crypto::Wipe(vault);
        WriteOwnCert();  // Our certificate under the new ARK (only we can write it: 3.5).
        keys_ok_ = true;
        done(true);
        return;
      }
    }
    SetError("Key mismatch: this device's account key doesn't match the sync server's. Sign out and sign in again.");
    AddLog("error", "", "Key check failed (epoch " + std::to_string(b.epoch) + ").");
    Notify();
    done(false);
  });
}

void Engine::OnHeads(const std::map<std::string, uint64_t>& heads) {
  for (auto& [wire, slot] : slots_) {
    CollectionState& c = collections_[wire];
    auto h = heads.find(wire);
    if (h != heads.end()) {
      if (h->second > c.last_seq || c.resync || !c.outbox.empty()) MarkDirty(wire);
      if (h->second < c.max_seen_seq) {
        rollback_warning_ = true;
        status_message_ = "The sync server presented older data than before (restored backup?).";
        AddLog("rollback", wire, "Collection head went back to " + std::to_string(h->second));
      }
    } else if (c.resync || !c.outbox.empty() || c.max_seen_seq > 0) {
      MarkDirty(wire);
    }
  }
  Pump();
}

void Engine::OnRevoked(const std::string& code) {
  if (!signed_in() || leaving_) return;
  AddLog("error", "", "This device was removed from sync (" + code + ").");
  WipeLocal(true);
}

// ---------------------------------------------------------------- event stream

void Engine::OpenStream() {
  if (!syncing_ || stream_) return;
  const int gen = ++stream_generation_;
  api_.Token([this, gen](const ApiError* err, const std::string& token) {
    if (!syncing_ || gen != stream_generation_) return;
    if (err) {
      OnStreamEnd();
      return;
    }
    sse_ = SseParser();
    std::weak_ptr<bool> alive = alive_;
    auto ok = [this, alive, gen] {
      auto a = alive.lock();
      return a && *a && !shut_down_ && gen == stream_generation_;
    };
    stream_ = transport_->OpenEvents(
        api_.server(), token,
        [this, ok](int status) {
          if (!ok()) return;
          if (status == 200) {
            stream_connected_ = true;
            stream_last_data_ms_ = env_->NowMs();
            StreamWatchdog(stream_generation_);
            stream_backoff_ms_ = 0;
            Notify();
          } else if (status == 401) {
            api_.ForgetToken();
          }
        },
        [this, ok](std::string_view chunk) {
          if (ok()) OnStreamData(chunk);
        },
        [this, ok] {
          if (ok()) OnStreamEnd();
        });
  });
}

void Engine::StreamWatchdog(int generation) {
  env_->PostDelayed(30000, Guard([this, generation] {
    if (generation != stream_generation_ || !stream_connected_) return;
    if (env_->NowMs() - stream_last_data_ms_ > 75000) {
      // No ping for three intervals: the connection died silently. Reconnect.
      ++stream_generation_;
      OnStreamEnd();
      return;
    }
    StreamWatchdog(generation);
  }));
}

void Engine::OnStreamData(std::string_view chunk) {
  stream_last_data_ms_ = env_->NowMs();
  for (const SseEvent& ev : sse_.Feed(chunk)) {
    if (ev.name == "hello") {
      std::map<std::string, uint64_t> heads;
      if (ParseHelloEvent(ev.data, &heads)) OnHeads(heads);
    } else if (ev.name == "change") {
      std::string coll;
      uint64_t seq = 0;
      if (ParseChangeEvent(ev.data, &coll, &seq)) {
        auto it = collections_.find(coll);
        if (FindSlot(coll) && (it == collections_.end() || seq > it->second.last_seq)) {
          MarkDirty(coll);
          Pump();
        }
      }
    } else if (ev.name == "keys") {
      keys_ok_ = false;
      CheckKeys([this](bool ok) {
        if (ok) Pump();
      });
    } else if (ev.name == "devices") {
      NotifyDevicesChanged();
    } else if (ev.name == "pairing") {
      std::string id, state;
      if (ParsePairingEvent(ev.data, &id, &state) && pairing_ && pairing_->initiator &&
          pairing_->pairing_id == id) {
        PairingPollInitiator();
      }
    } else if (ev.name == "revoked") {
      OnRevoked("device_revoked");
      return;
    }
    if (!syncing_) return;
  }
}

void Engine::OnStreamEnd() {
  stream_connected_ = false;
  // Destroying the stream inside its own callback is not allowed: defer.
  env_->PostDelayed(0, Guard([this] {
    stream_.reset();
    if (!syncing_) return;
    stream_backoff_ms_ = std::min(kMaxRetryMs, std::max(1000, stream_backoff_ms_ * 2));
    const int64_t jitter = static_cast<int64_t>(veyra::crypto::RandomBytes(1)[0]) * stream_backoff_ms_ / 1024;
    const int gen = stream_generation_;
    env_->PostDelayed(stream_backoff_ms_ + jitter, Guard([this, gen] {
      if (gen == stream_generation_ && !stream_) OpenStream();
    }));
    SchedulePoll();
  }));
  Notify();
}

void Engine::SchedulePoll() {
  const int gen = ++poll_generation_;
  env_->PostDelayed(poll_delay_ms_, Guard([this, gen] {
    if (gen != poll_generation_) return;
    Poll();
  }));
}

void Engine::Poll() {
  if (!syncing_ || stream_connected_) return;
  api_.Call("GET", "/v1/collections", nullptr, true, [this](const ApiError* err, const Bytes& body) {
    if (!syncing_) return;
    api::CollectionsResponse resp;
    if (!err && resp.Decode(body)) {
      std::map<std::string, uint64_t> heads;
      bool changed = false;
      for (const auto& c : resp.collections) {
        heads[c.name] = c.seq;
        auto it = collections_.find(c.name);
        if (FindSlot(c.name) && it != collections_.end() && c.seq > it->second.last_seq) changed = true;
      }
      poll_delay_ms_ = changed ? 60000 : std::min(kMaxPollMs, poll_delay_ms_ * 2);
      OnHeads(heads);
    }
    if (!stream_connected_) SchedulePoll();
  });
}

}  // namespace veyra::sync
