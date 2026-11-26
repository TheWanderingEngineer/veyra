// Contract between the sync engine (app/features/sync: crypto, transport, outbox, accounts) and the
// per-data-type adapters (app/features/sync/collections: encode/decode PlainRecord, merge rules,
// reading and writing Veyra's own stores). Protocol: docs/SYNC_PROTOCOL.md sections 4, 5, 12, 13.
// Extend it; do not change existing declarations without updating both sides.
//
// Wire collection names: account-wide types ("profiles", "send_tab") use the type name; per-profile
// types use "<type>_<sync id>", where <sync id> is the profile's 8-character sync ID
// ([a-z2-7]{8}, column sync_id in profiles.db, assigned by the profiles adapter), e.g.
// "bookmarks_k7q29xmd". Each wire collection has its own keys (3.1), derived from the wire name.
// The "passwords_<sync id>" collections use the vault key instead of the ARK.
//
// Threading: every call happens on the browser UI thread; |done| callbacks must also be called on
// the UI thread (adapters may hop to their store's DB thread in between).

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace veyra {
class FeatureHost;
}

namespace veyra::sync {

using Bytes = std::vector<uint8_t>;

// Writer identity and Hybrid Logical Clock (section 5), owned by the engine.
class SyncClock {
 public:
  virtual ~SyncClock() = default;
  // A new HLC, greater than every HLC this device issued or observed.
  virtual uint64_t Now() = 0;
  // Remember a downloaded HLC (so the next Now() is greater).
  virtual void Observe(uint64_t remote_hlc) = 0;
  // This device's sync device ID (b64u, from enrollment).
  virtual std::string device_id() const = 0;
};

// A record to upload, before encryption.
struct OutgoingRecord {
  std::string natural_id;  // input of the record-ID hash (3.3)
  Bytes plain_record;      // serialized PlainRecord (proto/veyra/sync/v1/records.proto)
  bool deleted = false;    // must equal PlainRecord.deleted
  uint32_t ttl_seconds = 0;
};

// A downloaded record after decryption.
struct IncomingRecord {
  Bytes plain_record;
  bool server_deleted = false;
};

// What ApplyRemoteResult reports.
struct ApplyResult {
  // The records whose merged result differs from the server's copy (to upload).
  std::vector<OutgoingRecord> upload;
  // False: the adapter could not apply the records because its store is unavailable (not loaded
  // yet, closed, a database error). The engine then neither advances the collection's last_seq nor
  // records the server versions of these records, ignores |upload|, and downloads the same records
  // again after a backoff. Records that only failed to parse are not a failure (they are skipped).
  bool applied = true;
};

class CollectionAdapter {
 public:
  virtual ~CollectionAdapter() = default;

  // Data type (section 13), e.g. "bookmarks". The engine builds the wire name from it.
  virtual std::string type() const = 0;
  // False for account-wide types ("profiles", "send_tab").
  virtual bool per_profile() const { return true; }

  // Begin reporting local changes through |sink| (as many times as there are changes; the engine
  // debounces and batches). Stop() ends reporting; no call after Stop() returns.
  virtual void Start(SyncClock* clock, std::function<void(OutgoingRecord)> sink) = 0;
  virtual void Stop() = 0;

  // Apply downloaded records (in sequence order) to local state, merging with local changes.
  // |done| gets the records whose merged result differs from the server's copy (to upload).
  // Bodies that do not parse are skipped (the adapter logs them).
  // Adapters override ApplyRemote or ApplyRemoteResult (at least one: each default calls the other).
  virtual void ApplyRemote(std::vector<IncomingRecord> records,
                           std::function<void(std::vector<OutgoingRecord>)> done) {
    ApplyRemoteResult(std::move(records), [done = std::move(done)](ApplyResult r) {
      done(r.applied ? std::move(r.upload) : std::vector<OutgoingRecord>{});
    });
  }
  // The same, able to report "store unavailable" (ApplyResult::applied = false). The engine calls
  // this one; the default forwards to ApplyRemote (always applied).
  virtual void ApplyRemoteResult(std::vector<IncomingRecord> records,
                                 std::function<void(ApplyResult)> done) {
    ApplyRemote(std::move(records), [done = std::move(done)](std::vector<OutgoingRecord> up) {
      done(ApplyResult{std::move(up), true});
    });
  }

  // After a CONFLICT (section 5): merge a pending local record with the server's current copy and
  // return what to upload instead. Pure and synchronous (must not touch local stores; the engine
  // calls ApplyRemote with the server copy as well).
  virtual OutgoingRecord MergeConflict(const OutgoingRecord& local,
                                       const IncomingRecord& server) = 0;

  // Every local item (tombstones within retention included) for a first sync or reset (12.4).
  virtual void CollectAll(std::function<void(std::vector<OutgoingRecord>)> done) = 0;
};

// Implemented by the collections side (app/features/sync/collections).

// The per-profile adapters (bookmarks, history, history_deletes, settings, passwords, tabs) of the
// profile whose features run on |host|. |profile_dir| is the profile's directory name.
std::vector<std::unique_ptr<CollectionAdapter>> CreateProfileAdapters(FeatureHost& host,
                                                                      const std::string& profile_dir);

// The account-wide "profiles" adapter: syncs the list of synced profiles (name, color, avatar,
// order), assigns sync IDs and creates local profiles for account profiles this device lacks.
std::unique_ptr<CollectionAdapter> CreateProfilesAdapter();

// The account-wide "send_tab" adapter (send tab to device, SYNC-012; send_tab_sync.h), once per
// install. Its received tabs live in <user data root>/Veyra/send_tab.db.
std::unique_ptr<CollectionAdapter> CreateSendTabAdapter();

// The sync ID of a local profile ("" if it has none yet), and the local profile directory of a
// sync ID ("" if not on this device).
std::string SyncIdForProfileDir(const std::string& profile_dir);
std::string ProfileDirForSyncId(const std::string& sync_id);

}  // namespace veyra::sync
