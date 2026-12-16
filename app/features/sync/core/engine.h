// The Veyra Sync client engine (docs/SYNC_PROTOCOL.md 5, 7, 8, 10, 12; docs/SYNC_ACCOUNTS_SPEC.md): one
// account per install, the account flows (register, sign in, recovery / forgot password, change
// password, pairing on both sides, devices, sign out, delete account), and the sync loop (outbox,
// download / upload / full resync, conflicts, rollback detection, HLC, debounce, event stream with
// polling fallback). Data types are driven only through CollectionAdapter (collection_adapter.h).
//
// Threading: everything runs on the main sequence (the browser UI thread), as do all adapter calls;
// Argon2id runs through Env::RunInBackground; storage is written behind on SyncStore's DbWorker.
// No CEF dependency (the browser glue is app/features/sync/sync_feature.cc and cef_env.cc).
// Covers: SYNC-001..SYNC-011, SYNC-020..SYNC-030, SYNC-040, SYNC-041, SYNC-044, SYNC-046 (partly)

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "app/features/sync/collection_adapter.h"
#include "app/features/sync/core/api.h"
#include "app/features/sync/core/api_client.h"
#include "app/features/sync/core/env.h"
#include "app/features/sync/core/hlc.h"
#include "app/features/sync/core/protocol_crypto.h"
#include "app/features/sync/core/sse.h"
#include "app/features/sync/core/sync_store.h"

namespace veyra::sync {

// Data types a profile can switch on (Settings -> Sync). "history" also covers "history_deletes".
inline constexpr const char* kProfileTypes[] = {"bookmarks", "history", "tabs", "settings",
                                                "passwords",
                                                "sharedgroups",  // mirrored tab groups
                                                "readinglist",
                                                "clipboard",   // universal clipboard (SYNC-019)
                                                "ambient",     // ambient mixes (AMB-011)
                                                "pinnedtabs",  // pinned tabs (SYNC-050)
                                                "spaces"};     // the list of spaces (WS-002)

struct EngineConfig {
  std::string db_path = ":memory:";
  std::string default_server;  // VEYRA_SYNC_DEFAULT_SERVER
  std::string device_name = "Veyra";
  // Argon2id limits written for new password / recovery slots (v1: 3, 256 MiB). Tests lower them.
  uint64_t kdf_opslimit = kArgonOpsLimit;
  uint64_t kdf_memlimit = kArgonMemLimit;
  // Refuse to derive with parameters a server sends outside ops 2..16, mem 64 MiB..1 GiB (protocol
  // 3.1). Tests turn this off to use cheap limits.
  bool strict_kdf_limits = true;
  int debounce_ms = 300;
  int pairing_poll_ms = 1000;
};

// What Settings -> Sync shows.
struct EngineStatus {
  // "loading" | "signed_out" | "signing_in" | "ok" | "syncing" | "offline" | "error" | "removed"
  std::string state = "loading";
  std::string message;  // one user-visible sentence for errors / warnings ("" when fine)
  std::string server;   // server URL (also when signed out: the last / default one)
  std::string username;
  std::string account_id;
  std::string device_id;
  std::string device_name;
  int64_t last_sync_ms = 0;
  int64_t last_error_ms = 0;
  bool stream_connected = false;
  bool rollback_warning = false;  // "Server presented older data" (SYNC-028)
  bool recovery_kit_pending = false;
  int pending_changes = 0;  // outbox entries
  std::vector<std::string> collections;  // active wire collections
  uint32_t epoch = 0;              // key epoch (3.6)
  bool rotation_pending = false;   // a key rotation started here is not finished (3.6)
  std::string metered_mode = "except_history";  // "all" | "except_history" | "none" (SYNC-014)
  bool on_metered = false;         // the OS reports a metered network now
  std::vector<std::string> deferred;  // wire collections waiting for an unmetered network
  // The device is enrolled but its keys could not be read from the OS keystore (access refused,
  // keychain locked; not "missing"). State "error" with a message; nothing syncs, nothing is wiped.
  // "Sync now" (Engine::SyncNow) tries again, as does every start.
  bool keys_locked = false;
};

// The status message while the keys can't be read (keys_locked).
#if defined(__APPLE__)
inline constexpr char kKeysLockedMessage[] =
    "Veyra couldn't unlock its sync keys in the macOS Keychain. Try again. Nothing was deleted.";
#else
inline constexpr char kKeysLockedMessage[] =
    "Veyra couldn't unlock its sync keys in the Windows keystore. Try again. Nothing was deleted.";
#endif

// One collection in veyra://sync-internals (SYNC-010). No record contents.
struct CollectionDiagnostics {
  std::string name;  // wire name
  std::string type;
  uint64_t last_seq = 0;
  uint64_t max_seen_seq = 0;
  int records = 0;        // records whose server version this device knows
  int pending = 0;        // outbox entries
  int stuck = 0;          // outbox entries backed off after 5 conflicts in a row
  int64_t oldest_pending_ms = 0;
  bool full_resync = false;
  int64_t last_sync_ms = 0;
  bool deferred = false;  // metered network
  std::string last_error;
  int64_t last_error_ms = 0;
};

struct EngineInternals {
  EngineStatus status;
  std::string server_id;
  bool stream_connected = false;
  int64_t last_event_ms = 0;   // last data on the event stream
  int reconnect_delay_ms = 0;  // current stream backoff
  int poll_delay_ms = 0;       // polling interval while the stream is down
  std::vector<CollectionDiagnostics> collections;
};

// A running account flow (one at a time) for the dialogs.
struct FlowState {
  // "" (none) | "register" | "signin" | "recover" | "change_password" | "pair_show" | "pair_join" |
  // "delete" | "signout" | "rotate"
  std::string kind;
  // "working" | "deriving" (Argon2id) | "recovery_kit" | "new_password" | "show_code" | "compare"
  // | "waiting" | "done" | "error"
  std::string step;
  double progress = 0;  // 0..1 while working
  std::string error;    // user-visible, step "error"
  std::string recovery_key;  // step "recovery_kit" (cleared once confirmed)
  std::string kit_text;      // the recovery kit as text (save as file)
  std::string code;          // pairing code shown on the existing device ("K7Q2-9XMD")
  std::string sas;           // 6-digit comparison string ("482 913")
  std::string peer_name;     // the other device's name in a pairing
};

struct DeviceView {
  std::string device_id;
  std::string name;
  std::string platform;
  int64_t created_at_ms = 0;
  int64_t last_seen_ms = 0;
  bool current = false;
  bool revoked = false;
  bool verified = false;  // certificate valid under our ARK (3.5)
  std::string enrolled_via;
  // An old copy of another listed device: the ID of that newer enrollment, else "". See MarkOldCopies.
  std::string replaced_by;
};

// The "old copy" rule (an install that lost its keys and signed in again leaves its old enrollment
// on the account; new cases are removed automatically, Engine::RemovePreviousDevice, this is the
// safety net for the ones left from before): a device that is not revoked, not this device, idle
// for over kOldCopyIdleMs at |now_ms|, and whose last activity (last_seen, else created) is before
// the creation of another non-revoked device with the same name and platform, is an old copy of
// that newer device; |replaced_by| names the newest such device. The idle time matters because the
// server records last_seen only about once a minute (and a running device may make no request for
// a while): two real devices with the same name used side by side are never marked. Old copies are
// hidden from "Tabs from other devices" and send-tab targets; Settings -> Sync labels them "old
// copy" next to Remove.
inline constexpr int64_t kOldCopyIdleMs = 24LL * 3600 * 1000;
void MarkOldCopies(std::vector<DeviceView>& devices, int64_t now_ms);

class Engine : public SyncClock {
 public:
  class Observer {
   public:
    virtual ~Observer() = default;
    virtual void OnSyncChanged() = 0;  // status or flow changed
    virtual void OnDevicesChanged() {}
  };

  Engine(Env* env, Transport* transport, EngineConfig config);
  ~Engine() override;
  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;

  // Loads sync.db and the keystore, then syncs if signed in. |ready| (optional) after loading.
  void Start(std::function<void()> ready = nullptr);
  // Stops adapters, streams and timers; flushes the store. No callbacks afterwards.
  void Shutdown();
  bool loaded() const { return loaded_; }

  void AddObserver(Observer* o) { observers_.insert(o); }
  void RemoveObserver(Observer* o) { observers_.erase(o); }

  // ---- profiles and adapters ----
  // The profiles adapter (account-wide "profiles" collection), once per install.
  void SetProfilesAdapter(std::unique_ptr<CollectionAdapter> adapter);
  // Another account-wide adapter (per_profile() false, e.g. "send_tab"): synced under its type name while
  // signed in, like "profiles". One per type; a second one of the same type replaces the first.
  void AddAccountAdapter(std::unique_ptr<CollectionAdapter> adapter);
  // A loaded profile's adapters. |sync_id| answers the profile's current sync ID ("" = none yet).
  void AttachProfile(const std::string& profile_dir,
                     std::vector<std::unique_ptr<CollectionAdapter>> adapters,
                     std::function<std::string()> sync_id);
  void DetachProfile(const std::string& profile_dir);
  ProfileSyncSettings ProfileSettings(const std::string& profile_dir) const;
  void SetProfileSync(const std::string& profile_dir, bool enabled,
                      const std::vector<std::string>& types);
  // Sync IDs may have changed (the profiles adapter assigned one): re-evaluates collections.
  void RefreshCollections();

  // ---- status ----
  EngineStatus Status() const;
  const FlowState& flow() const { return flow_; }
  const std::vector<LogEntry>& log() const { return log_; }
  bool signed_in() const { return !account_.device_id.empty() && !ark_.empty(); }
  // Enrolled, but the keys could not be read from the OS keystore (EngineStatus::keys_locked):
  // signed_in() is false, yet nothing is wiped; other features must not treat it as signed out.
  bool keys_locked() const { return keys_locked_; }
  // Syncs now; while keys_locked() it first tries to read the keys again (the "Try again" action).
  void SyncNow();
  // The server URL used for the next sign-in / registration.
  bool SetServer(const std::string& url, std::string* why);

  // ---- account flows (return false with |why| when refused right away) ----
  bool Register(const std::string& server, const std::string& username, const std::string& password,
                const std::string& password_again, std::string* why);
  bool SignIn(const std::string& server, const std::string& username, const std::string& password,
              std::string* why);
  // |who| is the username or the account ID from the recovery kit.
  bool Recover(const std::string& server, const std::string& who, const std::string& recovery_key,
               std::string* why);
  // After Recover of an account with a password: set a new one (forgot password).
  bool SetNewPassword(const std::string& password, const std::string& password_again,
                      std::string* why);
  bool ConfirmRecoveryKitSaved();
  // The recovery kit text while the user has not confirmed saving it ("" otherwise).
  std::string PendingKitText() const;
  bool ChangePassword(const std::string& current, const std::string& password,
                      const std::string& password_again, std::string* why);
  bool StartPairing(std::string* why);                                     // existing device
  bool JoinPairing(const std::string& server, const std::string& code, std::string* why);  // new
  bool ConfirmPairing(std::string* why);  // existing device, after comparing the 6 digits
  void CancelFlow();                      // also cancels a pairing on the server
  void DismissFlow();                     // closes a finished / failed flow
  void ListDevices(std::function<void(const ApiError*, std::vector<DeviceView>)> done);
  void RemoveDevice(const std::string& device_id, std::function<void(const ApiError*)> done);
  void SignOut(std::function<void(const ApiError*)> done);
  bool DeleteAccount(const std::string& password, std::string* why);

  // ---- key rotation (3.6, SYNC-027; engine_rotation.cc) ----
  // New ARK and vault key, epoch + 1, new recovery key (flow "rotate" ends in step "recovery_kit"),
  // the login slot re-wrapped (|password| checks against it; "" for accounts without a username),
  // sealed to every other verified device, every collection reset and uploaded again. With
  // |remove_device_id| that device is removed first. Also finishes an interrupted rotation
  // (rotation_pending()); a rotation whose key bundle was already written needs no password.
  bool RotateKeys(const std::string& password, const std::string& remove_device_id, std::string* why);
  bool rotation_pending() const { return !rotation_state_.empty() || rotation_interrupted_; }

  // ---- metered networks (SYNC-014) ----
  // The OS's current view (platform/network_status.h StartMeteredMonitor).
  void SetNetworkMetered(bool metered);
  // "all" | "except_history" (default: history waits, as do first uploads over 1 MiB) | "none".
  bool SetMeteredMode(const std::string& mode, std::string* why);

  // ---- diagnostics (veyra://sync-internals, SYNC-010) ----
  EngineInternals Internals() const;
  // "Reset this collection" (SYNC-046): deletes it on the server, then uploads this device's copy
  // again; the other devices get 410 and merge theirs back.
  bool ResetCollection(const std::string& wire, std::string* why);

  // ---- SyncClock ----
  uint64_t Now() override { return clock_.Tick(); }
  void Observe(uint64_t remote_hlc) override { clock_.Observe(remote_hlc); }
  std::string device_id() const override { return account_.device_id; }

  // ---- Veyra Vault (app/features/vault/sync_link.cc; docs/VAULT_SPEC.md 11.2) ----
  // What the Vault needs from the account: IDs, the server, the ARK of the current or the previous epoch (after a
  // rotation), bearer tokens of this device (shared with the engine's ApiClient), the metered state.
  struct AccountView {
    std::string server, server_id, account_id, device_id, device_name;
    uint32_t epoch = 0;
  };
  AccountView account_view() const {
    return {account_.server, account_.server_id, account_.account_id, account_.device_id, account_.device_name,
            account_.epoch};
  }
  // The ARK of |epoch| if this device holds it (the current one, or the previous one kept after a rotation).
  std::optional<Bytes> ArkForEpoch(uint32_t epoch) const;
  void Token(std::function<void(const ApiError*, const std::string&)> done) { api_.Token(std::move(done)); }
  void ForgetToken() { api_.ForgetToken(); }
  bool on_metered() const { return on_metered_; }
  const std::string& metered_mode() const { return metered_mode_; }
  // Called by a rotation this device runs, after the new keys are adopted and before the collections are reset
  // (engine_rotation.cc): the Vault re-seals its keyring under the new ARK. done(false) keeps the rotation pending
  // (retried at the next key check, like an unfinished reset). Unset: the rotation goes on as before.
  using RotationHook = std::function<void(const Bytes& prev_ark, uint32_t prev_epoch, const Bytes& new_ark,
                                          uint32_t new_epoch, std::function<void(bool ok)> done)>;
  void SetRotationHook(RotationHook hook) { rotation_hook_ = std::move(hook); }

  // Tests.
  SyncStore& store_for_testing() { return *store_; }
  int outbox_size_for_testing() const;
  const CollectionState* collection_for_testing(const std::string& wire) const;
  ApiClient& api_for_testing() { return api_; }
  const std::string& previous_device_id_for_testing() const { return prev_device_id_; }

 private:
  struct Account {
    std::string server;
    std::string server_id;
    std::string account_id;
    std::string device_id;
    std::string username;
    std::string device_name;
    uint32_t epoch = 0;
  };
  struct Slot {
    std::string wire;
    std::string type;
    std::string profile_dir;  // "" for account-wide
    CollectionAdapter* adapter = nullptr;
    bool started = false;
  };
  struct ProfileEntry {
    std::vector<std::unique_ptr<CollectionAdapter>> adapters;
    std::function<std::string()> sync_id;
  };
  struct Pending {  // local changes waiting for the debounce
    std::map<std::string, OutgoingRecord> by_natural_id;
  };
  // Keys and IDs of an enrollment in progress (not adopted yet).
  struct Enrollment;
  struct PairingSession;

  // lifecycle / state
  void OnLoaded(StoreSnapshot snap, std::function<void()> ready);
  // Reads the keystore items: kOk (sign key and ARK there), kNotFound (definitely missing) or kError
  // (some item could not be read: nothing is assumed lost; |os_error| for the log).
  veyra::crypto::KeystoreStatus LoadKeys(int* os_error);
  // After LoadKeys: signs in (kOk), keeps the enrollment and waits (kError), or signs out (kNotFound).
  void UseLoadedKeys(veyra::crypto::KeystoreStatus keys, int os_error);
  // The enrollment of this device is being dropped while the server may still list it (keys
  // missing, a sign-out the server did not hear of): remembered (sync.db kv previous_device_id /
  // previous_account_id, kept through WipeLocal and Adopt) and removed from the account after the
  // next sign-in to the same account (RemovePreviousDevice).
  void RememberPreviousDevice();
  void SavePreviousDevice();
  void RemovePreviousDevice();
  void NotifyDevicesChanged();
  void Adopt(const Enrollment& e);
  void WipeLocal(bool removed);
  void SaveAccount();
  void Notify();
  void SetError(const std::string& message);
  void AddLog(const std::string& kind, const std::string& collection, const std::string& message);
  std::function<void()> Guard(std::function<void()> f);

  // collections
  void RebuildSlots();
  Slot* FindSlot(const std::string& wire);
  const Bytes& RootKey(const Slot& s) const;
  CollectionKeys KeysFor(const Slot& s) const;
  void OnLocalChange(const std::string& wire, OutgoingRecord rec);
  void FlushPending();
  void Enqueue(const std::string& wire, const OutgoingRecord& rec);
  void Encrypt(const Slot& s, OutboxEntry& e);
  std::optional<IncomingRecord> DecryptRecord(const Slot& s, const api::Record& r, std::string* why);
  static std::string PlainHash(const Bytes& plain);

  // sync loop
  void StartSyncing();
  void StopSyncing();
  void MarkDirty(const std::string& wire);
  void Pump();
  // |purged|: the purge horizon of the first page of a full read (sent with its later pages);
  // |restarts|: full reads restarted after a 410 between pages.
  void Download(const std::string& wire, uint64_t since, bool full, uint64_t purged = 0,
                int restarts = 0);
  void FinishDownload(const std::string& wire, bool full);
  void Upload(const std::string& wire);
  void CycleDone(const std::string& wire, const ApiError* err);
  void ScheduleRetry(int64_t delay_ms);
  void CheckKeys(std::function<void(bool ok)> done);
  void OnHeads(const std::map<std::string, uint64_t>& heads);
  void OnRevoked(const std::string& code);
  // Download/upload stopped for |wire| without an HTTP error (store unavailable): retry later.
  void DeferCycle(const std::string& wire, const std::string& why);
  void NoteError(const std::string& wire, const std::string& message);
  // Metered network (SYNC-014): this collection waits / its pending upload waits.
  bool MeteredDeferred(const Slot& s) const;
  bool MeteredUploadDeferred(const Slot& s, const CollectionState& c) const;
  // A new ARK (and vault key) for |epoch|: stored, old one kept as "previous" (device certificates
  // until every device re-certified), keys cache and per-record state dropped, full resync.
  void AdoptRotatedKeys(uint32_t epoch, const Bytes& ark, const Bytes& vault);
  void WriteOwnCert();

  // key rotation (engine_rotation.cc)
  struct RotationKeys;
  void SetRotationState(const std::string& state, uint32_t epoch);
  // From CheckKeys: carries on with a rotation recorded in sync.db; true if it handled the bundle.
  bool ResumeRotation(const api::GetKeysResponse& keys, std::function<void(bool)> done);
  void RotationPrepare(std::string password_nfc);
  void RotationPutKeys(std::shared_ptr<RotationKeys> rk, int attempt);
  void RotationReset(uint32_t epoch);
  void RotationResetCollections(uint32_t epoch);

  // events
  void OpenStream();
  void OnStreamData(std::string_view chunk);
  void OnStreamEnd();
  void SchedulePoll();
  void Poll();

  // flows (engine_account.cc)
  bool BeginFlow(const std::string& kind, std::string* why);
  void FlowStep(const std::string& step, double progress = 0);
  void FlowFail(const std::string& message);
  void FlowFailApi(const ApiError& err, const std::string& fallback);
  bool KdfParamsOk(uint64_t ops, uint64_t mem) const;
  void FetchInfo(const std::string& server, std::function<void(const api::ServerInfo&)> next);
  void FinishEnrollment(std::shared_ptr<Enrollment> e, const Bytes& wrap_key,
                        const std::string& slot);
  void ChangeLoginSlot(const Bytes& signer_sk, bool reset, const std::string& password_nfc,
                       std::function<void()> done);
  void PairingPollInitiator();
  void PairingPollJoiner();
  std::string KitText(const std::string& recovery_key) const;

  Env* env_;
  Transport* transport_;
  EngineConfig config_;
  std::unique_ptr<SyncStore> store_;
  ApiClient api_;
  Hlc clock_;
  bool loaded_ = false;
  bool shut_down_ = false;
  std::set<Observer*> observers_;

  Account account_;
  std::string next_server_;  // server for the next sign-in (signed out)
  Bytes sign_sk_, box_pub_, box_sk_, ark_, vault_;
  Bytes prev_ark_;  // the ARK before the last rotation (device certificates not re-issued yet)
  std::map<std::string, CollectionState> collections_;
  std::map<std::string, ProfileSyncSettings> profile_settings_;
  std::vector<LogEntry> log_;

  std::unique_ptr<CollectionAdapter> profiles_adapter_;
  std::map<std::string, std::unique_ptr<CollectionAdapter>> account_adapters_;  // by type ("send_tab")
  std::map<std::string, ProfileEntry> profiles_;
  std::map<std::string, Slot> slots_;  // by wire name
  mutable std::map<std::string, CollectionKeys> keys_cache_;  // by wire name (current epoch)
  std::map<std::string, Pending> pending_;
  bool flush_scheduled_ = false;

  // loop state
  bool syncing_ = false;  // signed in and running
  bool keys_ok_ = false;
  std::set<std::string> dirty_;
  std::string busy_;  // wire collection being synced, "" = idle
  int retry_delay_ms_ = 0;
  bool retry_scheduled_ = false;
  std::string status_state_ = "loading";
  std::string status_message_;
  int64_t last_error_ms_ = 0;
  int64_t last_sync_ms_ = 0;
  bool rollback_warning_ = false;
  bool removed_ = false;
  bool leaving_ = false;  // sign out / delete account in flight: the server's "revoked" is expected
  bool keys_locked_ = false;  // enrolled, keystore refused the keys (keys_locked())
  std::string prev_device_id_, prev_account_id_;  // RememberPreviousDevice
  bool removing_prev_ = false;

  // per-collection diagnostics (not persisted)
  struct CollectionNote {
    std::string last_error;
    int64_t last_error_ms = 0;
    int old_epoch_skipped = 0;
  };
  std::map<std::string, CollectionNote> notes_;

  // metered networks
  bool on_metered_ = false;
  std::string metered_mode_ = "except_history";

  // key rotation: "" | "prepared" | "keys_put" | "reset" (sync.db kv "rotation" = "<state>:<epoch>";
  // the new keys of "prepared" in the keystore item sync.rotation). engine_rotation.cc.
  std::string rotation_state_;
  uint32_t rotation_epoch_ = 0;
  bool rotation_interrupted_ = false;  // a "prepared" rotation never reached the server: redo it
  bool rotation_busy_ = false;         // resetting collections: the sync loop waits
  std::string rotation_remove_;        // device to remove first (flow in progress)

  // event stream
  std::unique_ptr<Transport::Stream> stream_;
  SseParser sse_;
  bool stream_connected_ = false;
  int stream_backoff_ms_ = 0;
  int64_t stream_last_data_ms_ = 0;  // watchdog: the server pings every 25 s
  void StreamWatchdog(int generation);
  int poll_delay_ms_ = 60000;
  int stream_generation_ = 0;
  int poll_generation_ = 0;
  int apply_generation_ = 0;  // ApplyRemoteResult in flight (timeout)
  // Record IDs a full read in progress returned (12.4): known records it did not return are gone
  // from the server (reset, compaction) and are forgotten, so CollectAll uploads them again.
  std::map<std::string, std::set<std::string>> full_seen_;

  // flows
  FlowState flow_;
  int flow_generation_ = 0;
  std::shared_ptr<PairingSession> pairing_;
  std::shared_ptr<Enrollment> pending_reset_;  // recovery keys kept for "set a new password"
  std::string pending_recovery_key_;

  RotationHook rotation_hook_;  // Veyra Vault keyring re-seal (VAULT_SPEC 11.2)
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

}  // namespace veyra::sync
