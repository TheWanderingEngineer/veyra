#include "app/features/sync/core/sync_store.h"

#include <algorithm>

#include "app/features/sync/core/protocol_crypto.h"

namespace veyra::sync {

namespace {

const std::vector<db::Migration>& Migrations() {
  static const std::vector<db::Migration> m = {
      {1,
       "CREATE TABLE kv(key TEXT PRIMARY KEY, value TEXT NOT NULL);"
       "CREATE TABLE collections(name TEXT PRIMARY KEY, last_seq INTEGER NOT NULL,"
       " max_seen_seq INTEGER NOT NULL, resync INTEGER NOT NULL, last_sync_ms INTEGER NOT NULL);"
       "CREATE TABLE records(collection TEXT NOT NULL, record_id TEXT NOT NULL,"
       " version INTEGER NOT NULL, max_version INTEGER NOT NULL, plain_hash TEXT NOT NULL,"
       " PRIMARY KEY(collection, record_id)) WITHOUT ROWID;"
       "CREATE TABLE outbox(collection TEXT NOT NULL, record_id TEXT NOT NULL,"
       " natural_id TEXT NOT NULL, op_id TEXT NOT NULL, expected_version INTEGER NOT NULL,"
       " deleted INTEGER NOT NULL, ttl INTEGER NOT NULL, payload TEXT NOT NULL, plain TEXT NOT NULL,"
       " attempts INTEGER NOT NULL, conflicts INTEGER NOT NULL, created_ms INTEGER NOT NULL,"
       " PRIMARY KEY(collection, record_id)) WITHOUT ROWID;"
       "CREATE TABLE profiles(profile_dir TEXT PRIMARY KEY, enabled INTEGER NOT NULL,"
       " types TEXT NOT NULL);"
       "CREATE TABLE log(id INTEGER PRIMARY KEY AUTOINCREMENT, time_ms INTEGER NOT NULL,"
       " kind TEXT NOT NULL, collection TEXT NOT NULL, message TEXT NOT NULL);"},
  };
  return m;
}

std::string JoinTypes(const std::vector<std::string>& types) {
  std::string s;
  for (const auto& t : types) {
    if (!s.empty()) s += ',';
    s += t;
  }
  return s;
}

// Types added after 0.2.7 (default on): a saved list that does not name one was written before it existed, so it
// gets the type; a type switched off is saved as "-<type>" to tell the two apart.
constexpr const char* kLaterTypes[] = {"sharedgroups", "readinglist", "clipboard", "ambient", "pinnedtabs", "spaces"};

std::vector<std::string> SplitTypes(const std::string& s);

std::vector<std::string> LoadTypes(const std::string& s) {
  const std::vector<std::string> saved = SplitTypes(s);
  std::vector<std::string> out;
  for (const auto& t : saved) {
    if (!t.empty() && t[0] != '-') out.push_back(t);
  }
  for (const char* t : kLaterTypes) {
    const bool on = std::find(saved.begin(), saved.end(), t) != saved.end();
    const bool off = std::find(saved.begin(), saved.end(), std::string("-") + t) != saved.end();
    if (!on && !off) out.push_back(t);
  }
  return out;
}

std::string SaveTypes(std::vector<std::string> types) {
  for (const char* t : kLaterTypes) {
    if (std::find(types.begin(), types.end(), t) == types.end()) types.push_back(std::string("-") + t);
  }
  return JoinTypes(types);
}

std::vector<std::string> SplitTypes(const std::string& s) {
  std::vector<std::string> out;
  size_t start = 0;
  while (start <= s.size()) {
    const size_t comma = s.find(',', start);
    const std::string part = s.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
    if (!part.empty()) out.push_back(part);
    if (comma == std::string::npos) break;
    start = comma + 1;
  }
  return out;
}

Bytes Dec(const std::string& s) { return FromB64(s).value_or(Bytes{}); }

}  // namespace

SyncStore::SyncStore(const std::string& path)
    : worker_(std::make_unique<db::DbWorker>(path, Migrations())) {}

SyncStore::~SyncStore() { Shutdown(); }

void SyncStore::Flush() {
  if (worker_) worker_->Flush();
}

void SyncStore::Shutdown() {
  if (worker_) worker_->Shutdown();
}

void SyncStore::Load(std::function<void(StoreSnapshot)> done) {
  worker_->Post([done = std::move(done)](db::Database& db) {
    StoreSnapshot s;
    if (auto st = db.Prepare("SELECT key, value FROM kv;")) {
      while (st->Step()) s.kv[st->ColumnText(0)] = st->ColumnText(1);
    }
    if (auto st = db.Prepare(
            "SELECT name, last_seq, max_seen_seq, resync, last_sync_ms FROM collections;")) {
      while (st->Step()) {
        CollectionState& c = s.collections[st->ColumnText(0)];
        c.last_seq = static_cast<uint64_t>(st->ColumnInt64(1));
        c.max_seen_seq = static_cast<uint64_t>(st->ColumnInt64(2));
        c.resync = st->ColumnInt64(3) != 0;
        c.last_sync_ms = st->ColumnInt64(4);
      }
    }
    if (auto st = db.Prepare(
            "SELECT collection, record_id, version, max_version, plain_hash FROM records;")) {
      while (st->Step()) {
        RecordState& r = s.collections[st->ColumnText(0)].records[st->ColumnText(1)];
        r.version = static_cast<uint64_t>(st->ColumnInt64(2));
        r.max_version = static_cast<uint64_t>(st->ColumnInt64(3));
        r.plain_hash = st->ColumnText(4);
      }
    }
    if (auto st = db.Prepare(
            "SELECT collection, record_id, natural_id, op_id, expected_version, deleted, ttl,"
            " payload, plain, attempts, conflicts, created_ms FROM outbox;")) {
      while (st->Step()) {
        OutboxEntry e;
        e.record_id = st->ColumnText(1);
        e.natural_id = st->ColumnText(2);
        e.op_id = Dec(st->ColumnText(3));
        e.expected_version = static_cast<uint64_t>(st->ColumnInt64(4));
        e.deleted = st->ColumnInt64(5) != 0;
        e.ttl_seconds = static_cast<uint32_t>(st->ColumnInt64(6));
        e.payload = Dec(st->ColumnText(7));
        e.plain = Dec(st->ColumnText(8));
        e.attempts = st->ColumnInt(9);
        e.conflicts = st->ColumnInt(10);
        e.created_ms = st->ColumnInt64(11);
        s.collections[st->ColumnText(0)].outbox[e.record_id] = std::move(e);
      }
    }
    if (auto st = db.Prepare("SELECT profile_dir, enabled, types FROM profiles;")) {
      while (st->Step()) {
        ProfileSyncSettings& p = s.profiles[st->ColumnText(0)];
        p.enabled = st->ColumnInt64(1) != 0;
        p.types = LoadTypes(st->ColumnText(2));
      }
    }
    if (auto st = db.Prepare(
            "SELECT time_ms, kind, collection, message FROM log ORDER BY id DESC LIMIT 300;")) {
      while (st->Step()) {
        s.log.push_back({st->ColumnInt64(0), st->ColumnText(1), st->ColumnText(2), st->ColumnText(3)});
      }
    }
    done(std::move(s));
  });
}

void SyncStore::SetKv(const std::string& key, const std::string& value) {
  worker_->Post([key, value](db::Database& db) {
    if (auto st = db.Prepare("INSERT OR REPLACE INTO kv(key, value) VALUES (?, ?);")) {
      st->Bind(1, key).Bind(2, value).Run();
    }
  });
}

void SyncStore::DeleteKv(const std::string& key) {
  worker_->Post([key](db::Database& db) {
    if (auto st = db.Prepare("DELETE FROM kv WHERE key = ?;")) st->Bind(1, key).Run();
  });
}

void SyncStore::SaveCollection(const std::string& name, const CollectionState& c) {
  const int64_t last = static_cast<int64_t>(c.last_seq), max = static_cast<int64_t>(c.max_seen_seq);
  const int64_t resync = c.resync ? 1 : 0, when = c.last_sync_ms;
  worker_->Post([name, last, max, resync, when](db::Database& db) {
    if (auto st = db.Prepare(
            "INSERT OR REPLACE INTO collections(name, last_seq, max_seen_seq, resync, last_sync_ms)"
            " VALUES (?, ?, ?, ?, ?);")) {
      st->Bind(1, name).Bind(2, last).Bind(3, max).Bind(4, resync).Bind(5, when).Run();
    }
  });
}

void SyncStore::DeleteCollection(const std::string& name) {
  worker_->Post([name](db::Database& db) {
    db.BeginTransaction();
    for (const char* sql : {"DELETE FROM collections WHERE name = ?;",
                            "DELETE FROM records WHERE collection = ?;",
                            "DELETE FROM outbox WHERE collection = ?;"}) {
      if (auto st = db.Prepare(sql)) st->Bind(1, name).Run();
    }
    db.Commit();
  });
}

void SyncStore::SaveRecord(const std::string& collection, const std::string& record_id,
                           const RecordState& r) {
  const int64_t v = static_cast<int64_t>(r.version), mv = static_cast<int64_t>(r.max_version);
  const std::string hash = r.plain_hash;
  worker_->Post([collection, record_id, v, mv, hash](db::Database& db) {
    if (auto st = db.Prepare(
            "INSERT OR REPLACE INTO records(collection, record_id, version, max_version, plain_hash)"
            " VALUES (?, ?, ?, ?, ?);")) {
      st->Bind(1, collection).Bind(2, record_id).Bind(3, v).Bind(4, mv).Bind(5, hash).Run();
    }
  });
}

void SyncStore::PutOutbox(const std::string& collection, const OutboxEntry& e) {
  const std::string op = B64(e.op_id), payload = B64(e.payload), plain = B64(e.plain);
  const OutboxEntry meta{e.record_id, e.natural_id, {}, e.expected_version, e.deleted,
                         e.ttl_seconds, {}, {}, e.attempts, e.conflicts, e.created_ms};
  worker_->Post([collection, meta, op, payload, plain](db::Database& db) {
    if (auto st = db.Prepare(
            "INSERT OR REPLACE INTO outbox(collection, record_id, natural_id, op_id,"
            " expected_version, deleted, ttl, payload, plain, attempts, conflicts, created_ms)"
            " VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);")) {
      st->Bind(1, collection)
          .Bind(2, meta.record_id)
          .Bind(3, meta.natural_id)
          .Bind(4, op)
          .Bind(5, static_cast<int64_t>(meta.expected_version))
          .Bind(6, meta.deleted ? 1 : 0)
          .Bind(7, static_cast<int64_t>(meta.ttl_seconds))
          .Bind(8, payload)
          .Bind(9, plain)
          .Bind(10, meta.attempts)
          .Bind(11, meta.conflicts)
          .Bind(12, meta.created_ms)
          .Run();
    }
  });
}

void SyncStore::DeleteOutbox(const std::string& collection, const std::string& record_id) {
  worker_->Post([collection, record_id](db::Database& db) {
    if (auto st = db.Prepare("DELETE FROM outbox WHERE collection = ? AND record_id = ?;")) {
      st->Bind(1, collection).Bind(2, record_id).Run();
    }
  });
}

void SyncStore::SaveProfile(const std::string& profile_dir, const ProfileSyncSettings& s) {
  const std::string types = SaveTypes(s.types);
  const int enabled = s.enabled ? 1 : 0;
  worker_->Post([profile_dir, enabled, types](db::Database& db) {
    if (auto st = db.Prepare(
            "INSERT OR REPLACE INTO profiles(profile_dir, enabled, types) VALUES (?, ?, ?);")) {
      st->Bind(1, profile_dir).Bind(2, enabled).Bind(3, types).Run();
    }
  });
}

void SyncStore::AppendLog(const LogEntry& e) {
  worker_->Post([e](db::Database& db) {
    if (auto st = db.Prepare(
            "INSERT INTO log(time_ms, kind, collection, message) VALUES (?, ?, ?, ?);")) {
      st->Bind(1, e.time_ms).Bind(2, e.kind).Bind(3, e.collection).Bind(4, e.message).Run();
    }
    db.Execute("DELETE FROM log WHERE id <= (SELECT MAX(id) - 300 FROM log);");
  });
}

void SyncStore::WipeAccount() {
  worker_->Post([](db::Database& db) {
    db.BeginTransaction();
    db.Execute("DELETE FROM kv; DELETE FROM collections; DELETE FROM records; DELETE FROM outbox;");
    db.Commit();
  });
}

}  // namespace veyra::sync
