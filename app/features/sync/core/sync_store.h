// Local sync state, SQLite <user data root>/Veyra/sync.db (docs/SYNC_PROTOCOL.md 12.1, docs/ARCHITECTURE.md
// storage table). One file per install (the account is per install; per-profile state is keyed by the
// profile directory and by wire collection names "<type>_<sync id>"):
//   kv          account fields (server URL/ID, account/device IDs, username, epoch, HLC, ...)
//   collections last_seq, max_seen_seq (rollback detection, SYNC-028), resync flag, last sync time
//   records     per record: last known server version, highest version seen, plain-record hash
//   outbox      pending writes: op_id + encrypted payload stored before the first attempt (SYNC-007),
//               plus the plain record (to merge after a CONFLICT)
//   profiles    per local profile: "Sync this profile" and the enabled data types
//   log         recent conflicts, integrity errors and failures (SYNC-010, SYNC-044), last 300
// Keys never go here: device keys, ARK and vault key live in the OS keystore (crypto.h, ARC-022).
//
// All reads happen once (Load); afterwards the engine works on its in-memory copy and every change is
// written behind on the store's DbWorker thread, in order. Binary values are base64 text.

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "app/services/db/db_worker.h"

namespace veyra::sync {

using Bytes = std::vector<uint8_t>;

struct RecordState {
  uint64_t version = 0;      // last known server version (0 = not on the server)
  uint64_t max_version = 0;  // highest version ever seen (rollback detection)
  std::string plain_hash;    // hash of the last plain record exchanged with the server
};

struct OutboxEntry {
  std::string record_id;
  std::string natural_id;
  Bytes op_id;
  uint64_t expected_version = 0;
  bool deleted = false;
  uint32_t ttl_seconds = 0;
  Bytes payload;  // envelope for version expected_version + 1
  Bytes plain;    // the PlainRecord inside it
  int attempts = 0;
  int conflicts = 0;  // CONFLICTs in a row (backs off after 5, SYNC_PROTOCOL 5)
  int64_t created_ms = 0;
};

struct CollectionState {
  uint64_t last_seq = 0;
  uint64_t max_seen_seq = 0;
  bool resync = true;  // next download is a full resync with merge (12.4)
  int64_t last_sync_ms = 0;
  std::map<std::string, RecordState> records;  // by record ID
  std::map<std::string, OutboxEntry> outbox;   // by record ID
};

struct ProfileSyncSettings {
  bool enabled = false;
  std::vector<std::string> types;  // enabled data types ("bookmarks", "history", ...)
};

struct LogEntry {
  int64_t time_ms = 0;
  std::string kind;  // "conflict", "integrity", "error", "rollback", "info"
  std::string collection;
  std::string message;
};

struct StoreSnapshot {
  std::map<std::string, std::string> kv;
  std::map<std::string, CollectionState> collections;
  std::map<std::string, ProfileSyncSettings> profiles;
  std::vector<LogEntry> log;
};

class SyncStore {
 public:
  // |path| ":memory:" in tests.
  explicit SyncStore(const std::string& path);
  ~SyncStore();

  // Reads everything on the DB thread; |done| receives it on that thread (the caller posts it on).
  void Load(std::function<void(StoreSnapshot)> done);

  void SetKv(const std::string& key, const std::string& value);
  void DeleteKv(const std::string& key);
  void SaveCollection(const std::string& name, const CollectionState& c);  // without records/outbox
  void DeleteCollection(const std::string& name);                          // with records/outbox
  void SaveRecord(const std::string& collection, const std::string& record_id, const RecordState& r);
  void PutOutbox(const std::string& collection, const OutboxEntry& e);
  void DeleteOutbox(const std::string& collection, const std::string& record_id);
  void SaveProfile(const std::string& profile_dir, const ProfileSyncSettings& s);
  void AppendLog(const LogEntry& e);
  // Sign out / device removed: everything except the profile switches.
  void WipeAccount();

  // Blocks until queued writes ran (tests, shutdown).
  void Flush();
  void Shutdown();

 private:
  std::unique_ptr<db::DbWorker> worker_;
};

}  // namespace veyra::sync
