// Test harness for the sync collection adapters (SYNC-049): an in-memory server with the v1
// semantics (per-record version CAS, per-collection seq, tombstones, changes?since paging,
// compaction with purged_seq and 410, collection reset), a minimal engine per device (outbox,
// download-then-upload, conflict merge, re-basing pending writes on downloads, full resync after
// 410, batches not applied while a store is unavailable), simulated devices with real stores on in-memory SQLite, fake password
// manager and session, an HLC clock on simulated time with per-device skew. Single-threaded and
// deterministic: every "post to UI" goes to the device's queue, drained by Pump().

#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "app/features/bookmarks/core/bookmark_store.h"
#include "app/features/bookmarks/core/bookmark_sync_access.h"
#include "app/features/history/core/history_store.h"
#include "app/features/history/core/history_sync_access.h"
#include "app/features/passwords/password_sync_source.h"
#include "app/features/session/core/session_sync_access.h"
#include "app/features/sync/collection_adapter.h"
#include "app/features/sync/collections/core/adapter_env.h"
#include "app/features/sync/collections/core/bookmarks_sync.h"
#include "app/features/sync/collections/core/history_sync.h"
#include "app/features/sync/collections/core/merge.h"
#include "app/features/sync/collections/core/passwords_sync.h"
#include "app/features/sync/collections/core/plain_record.h"
#include "app/features/sync/collections/core/profiles_sync.h"
#include "app/features/sync/collections/core/settings_sync.h"
#include "app/features/sync/collections/core/sync_meta_store.h"
#include "app/features/sync/collections/core/sync_util.h"
#include "app/features/sync/collections/core/tabs_sync.h"
#include "app/services/db/database.h"
#include "app/services/prefs/prefs.h"
#include "app/services/profiles/profile_store.h"

namespace veyra::sync::sim {

// ------------------------------------------------------------------ server

class FakeServer {
 public:
  struct Record {
    uint64_t version = 0;
    uint64_t seq = 0;
    bool deleted = false;
    Bytes payload;
    int64_t modified_ms = 0;  // server time of the last write (simulated time when set_clock was called)
  };
  struct Change {
    std::string id;
    Record record;
  };

  // Simulated time for modified_ms (tombstone age, compaction).
  void set_clock(const int64_t* now) { now_ = now; }

  // CAS write (SYNC_PROTOCOL 5). False = CONFLICT, |current| gets the stored record (version 0 and
  // no payload if there is none, e.g. compacted away).
  bool Put(const std::string& coll, const std::string& id, uint64_t expected, const Bytes& payload, bool deleted,
           Record* current) {
    Collection& c = colls_[coll];
    auto it = c.records.find(id);
    const uint64_t stored = it == c.records.end() ? 0 : it->second.version;
    if (stored != expected) {
      *current = it == c.records.end() ? Record() : it->second;
      return false;
    }
    Record& r = c.records[id];
    r.version = expected + 1;
    r.seq = ++c.seq;
    r.deleted = deleted;
    r.payload = payload;
    r.modified_ms = now_ ? *now_ : 0;
    *current = r;
    ++writes_;
    return true;
  }

  // changes?since=S, at most |limit| per page, in seq order. On the last page (more = false)
  // |next| is the collection head (SYNC_PROTOCOL 6), also when the newest records were compacted.
  std::vector<Change> Changes(const std::string& coll, uint64_t since, size_t limit, uint64_t* next, bool* more) const {
    std::vector<Change> out;
    auto c = colls_.find(coll);
    *next = since;
    *more = false;
    if (c == colls_.end()) return out;
    std::vector<Change> all;
    for (const auto& [id, r] : c->second.records) {
      if (r.seq > since) all.push_back({id, r});
    }
    std::sort(all.begin(), all.end(), [](const Change& a, const Change& b) { return a.record.seq < b.record.seq; });
    for (const Change& ch : all) {
      if (out.size() >= limit) {
        *more = true;
        break;
      }
      out.push_back(ch);
      *next = ch.record.seq;
    }
    if (!*more) *next = std::max(*next, c->second.seq);
    return out;
  }

  // 410 resync_required (SYNC_PROTOCOL 6): an incremental read (|purged| unset) with
  // 0 < since < purged_seq, or a full-read continuation whose |purged| (the purged_seq of the
  // read's first page) is no longer the collection's.
  bool Gone(const std::string& coll, uint64_t since, std::optional<uint64_t> purged) const {
    auto c = colls_.find(coll);
    if (c == colls_.end() || since == 0 || since >= c->second.purged_seq) return false;
    return !purged || *purged != c->second.purged_seq;
  }
  uint64_t PurgedSeq(const std::string& coll) const {
    auto c = colls_.find(coll);
    return c == colls_.end() ? 0 : c->second.purged_seq;
  }

  // Compaction (SRV-016): removes tombstones last written before |cutoff_ms| and raises
  // purged_seq to the highest removed seq. Returns how many were removed.
  int Compact(const std::string& coll, int64_t cutoff_ms) {
    auto c = colls_.find(coll);
    if (c == colls_.end()) return 0;
    int removed = 0;
    for (auto it = c->second.records.begin(); it != c->second.records.end();) {
      if (it->second.deleted && it->second.modified_ms < cutoff_ms) {
        c->second.purged_seq = std::max(c->second.purged_seq, it->second.seq);
        it = c->second.records.erase(it);
        ++removed;
      } else {
        ++it;
      }
    }
    return removed;
  }
  int CompactAll(int64_t cutoff_ms) {
    int removed = 0;
    for (auto& [name, c] : colls_) removed += Compact(name, cutoff_ms);
    return removed;
  }
  // Reset (SYNC-046, DELETE /v1/collections/{c}): every record removed, seq kept, purged_seq = seq.
  void Reset(const std::string& coll) {
    Collection& c = colls_[coll];
    c.records.clear();
    c.purged_seq = c.seq;
  }

  const std::map<std::string, Record>& Records(const std::string& coll) const {
    static const std::map<std::string, Record> empty;
    auto c = colls_.find(coll);
    return c == colls_.end() ? empty : c->second.records;
  }
  uint64_t Head(const std::string& coll) const {
    auto c = colls_.find(coll);
    return c == colls_.end() ? 0 : c->second.seq;
  }
  int writes() const { return writes_; }

 private:
  struct Collection {
    uint64_t seq = 0;
    uint64_t purged_seq = 0;
    std::map<std::string, Record> records;
  };
  std::map<std::string, Collection> colls_;
  int writes_ = 0;
  const int64_t* now_ = nullptr;
};

// ------------------------------------------------------------------ clock

class FakeClock : public SyncClock {
 public:
  FakeClock(const int64_t* sim_now, int64_t skew_ms, std::string id) : now_(sim_now), skew_(skew_ms), id_(std::move(id)) {}
  int64_t wall() const { return *now_ + skew_; }
  uint64_t Now() override {
    const uint64_t pt = HlcFromMs(wall());
    last_ = pt > last_ ? pt : last_ + 1;
    return last_;
  }
  void Observe(uint64_t remote) override {
    if (HlcPhysicalMs(remote) > wall() + 24LL * 3600 * 1000) return;  // ignored for the clock
    if (remote > last_) last_ = remote;
  }
  std::string device_id() const override { return id_; }

 private:
  const int64_t* now_;
  int64_t skew_;
  std::string id_;
  uint64_t last_ = 0;
};

// ------------------------------------------------------------------ fakes of the app side

class FakeBookmarkAccess : public bookmarks::BookmarkSyncAccess {
 public:
  explicit FakeBookmarkAccess(db::Database* db) : db_(db) {}
  void PostDb(std::function<void(db::Database*)> task) override { task(available ? db_ : nullptr); }
  void ChangedFromSync() override { ++changed_from_sync; }
  void SetLocalChangeObserver(std::function<void()> observer) override { observer_ = std::move(observer); }
  void LocalChange() {
    if (observer_) observer_();
  }
  int changed_from_sync = 0;
  bool available = true;  // false: the database is unavailable (PostDb gets nullptr)

 private:
  db::Database* db_;
  std::function<void()> observer_;
};

class FakeHistoryAccess : public history::HistorySyncAccess {
 public:
  explicit FakeHistoryAccess(db::Database* db) : db_(db) {}
  void PostDb(std::function<void(db::Database*)> task) override { task(available ? db_ : nullptr); }
  bool available = true;  // false: the database is unavailable (PostDb gets nullptr)
  void ChangedFromSync() override { ++changed_from_sync; }
  void SetLocalChangeObserver(std::function<void()> observer) override { observer_ = std::move(observer); }
  void LocalChange() {
    if (observer_) observer_();
  }
  int changed_from_sync = 0;

 private:
  db::Database* db_;
  std::function<void()> observer_;
};

class FakeSession : public session::SessionSyncAccess {
 public:
  session::SessionData OpenWindows() const override { return data; }
  void SetChangeObserver(std::function<void()> observer) override { observer_ = std::move(observer); }
  void Changed() {
    if (observer_) observer_();
  }
  session::SessionData data;

 private:
  std::function<void()> observer_;
};

class FakePasswords : public passwords::PasswordSyncSource {
 public:
  // Like PasswordsFeature while its vault is locked or its database unavailable: GetAll returns
  // nothing and every ApplyFromSync fails.
  bool locked = false;

  void GetAll(std::function<void(std::vector<passwords::SyncedPassword>)> done) override {
    std::vector<passwords::SyncedPassword> out;
    if (!locked) {
      for (const auto& [id, e] : entries) out.push_back(e);
    }
    done(std::move(out));
  }
  void ApplyFromSync(const passwords::SyncedPassword& entry, std::function<void(bool)> done) override {
    if (locked) {
      done(false);
      return;
    }
    entries[entry.entry_id] = entry;
    ++sync_writes;
    done(true);
  }
  void SetLocalChangeObserver(std::function<void(const passwords::SyncedPassword&)> observer) override {
    observer_ = std::move(observer);
  }

  std::string Add(const std::string& origin, const std::string& user, const std::string& pw, int64_t now) {
    passwords::SyncedPassword e;
    e.entry_id = HexEncode(RandomBytes(16));
    e.origin = origin;
    e.username = user;
    e.password = pw;
    e.created_ms = e.modified_ms = now;
    entries[e.entry_id] = e;
    Notify(e.entry_id);
    return e.entry_id;
  }
  // An entry saved before sync was set up: in the vault, never seen by the sync adapter.
  std::string AddUnsynced(const std::string& origin, const std::string& user, const std::string& pw, int64_t at,
                          const std::string& notes = "") {
    passwords::SyncedPassword e;
    e.entry_id = HexEncode(RandomBytes(16));
    e.origin = origin;
    e.username = user;
    e.password = pw;
    e.notes = notes;
    e.created_ms = e.modified_ms = at;
    entries[e.entry_id] = e;
    return e.entry_id;
  }
  // The vault removes tombstones older than 90 days (VaultStore, kTombstoneKeepMs).
  void PurgeTombstones(int64_t before_ms) {
    for (auto it = entries.begin(); it != entries.end();) {
      it = it->second.deleted && it->second.modified_ms < before_ms ? entries.erase(it) : std::next(it);
    }
  }
  std::vector<std::string> Live() const {
    std::vector<std::string> out;
    for (const auto& [id, e] : entries) {
      if (!e.deleted) out.push_back(id);
    }
    return out;
  }
  int sync_writes = 0;
  void SetPassword(const std::string& id, const std::string& pw, int64_t now) {
    passwords::SyncedPassword& e = entries[id];
    if (e.deleted || e.password == pw) return;
    if (!e.password.empty()) e.history.insert(e.history.begin(), {e.password, now});
    if (e.history.size() > 10) e.history.resize(10);
    e.password = pw;
    e.modified_ms = now;
    Notify(id);
  }
  void SetNotes(const std::string& id, const std::string& notes, int64_t now) {
    passwords::SyncedPassword& e = entries[id];
    if (e.deleted) return;
    e.notes = notes;
    e.modified_ms = now;
    Notify(id);
  }
  void Delete(const std::string& id, int64_t now) {
    passwords::SyncedPassword& e = entries[id];
    if (e.deleted) return;
    e.deleted = true;
    e.password.clear();
    e.notes.clear();
    e.history.clear();
    e.modified_ms = now;
    Notify(id);
  }
  std::map<std::string, passwords::SyncedPassword> entries;

 private:
  void Notify(const std::string& id) {
    if (observer_) observer_(entries[id]);
  }
  std::function<void(const passwords::SyncedPassword&)> observer_;
};

class FakeProfileHost : public ProfileListHost {
 public:
  explicit FakeProfileHost(int64_t now) { store_.Load(":memory:", now); }
  ~FakeProfileHost() override { store_.Shutdown(); }
  profiles::ProfileStore& store() override { return store_; }
  bool DirExists(const std::string&) override { return false; }
  void ProfilesChanged() override { ++changed; }
  void ProfileUnlinked(const profiles::Profile& p) override { unlinked.push_back(p.name); }
  int changed = 0;
  std::vector<std::string> unlinked;

 private:
  profiles::ProfileStore store_;
};

// ------------------------------------------------------------------ device

inline std::unique_ptr<db::Database> OpenMigrated(const std::vector<db::Migration>& migrations) {
  std::unique_ptr<db::Database> db = db::Database::Open(":memory:");
  if (db) db->Migrate(migrations);
  return db;
}

class Device {
 public:
  // Collections of the simulated account (one synced profile per device).
  static std::vector<std::string> Collections() {
    return {"profiles", "bookmarks", "history", "history_deletes", "settings", "passwords", "tabs"};
  }

  Device(int index, FakeServer* server, const int64_t* sim_now, int64_t skew_ms)
      : index_(index),
        server_(server),
        clock_(sim_now, skew_ms, "dev" + std::to_string(index)),
        profile_host_(std::make_shared<FakeProfileHost>(clock_.wall())) {
    bookmarks_db_ = OpenMigrated(bookmarks::BookmarkStore::Migrations());
    history_db_ = OpenMigrated(history::HistoryStore::Migrations());
    meta_db_ = OpenMigrated(SyncMetaStore::Migrations());
    bookmark_access_ = std::make_unique<FakeBookmarkAccess>(bookmarks_db_.get());
    history_access_ = std::make_unique<FakeHistoryAccess>(history_db_.get());
    prefs_.Load(":memory:");
    prefs_.Register("appearance.theme", std::string("system"));
    prefs_.Register("appearance.stickyNewTab", true);
    prefs_.Register("search.suggest", true);
    prefs_.Register("memory.sleepAfter", std::string("30m"));
    prefs_.Register("sounds.volume", int64_t{70});
    prefs_.Register("window.sidebarWidth", int64_t{240});

    AdapterEnv env;
    env.post_ui = [this](std::function<void()> t) { queue_.push_back(std::move(t)); };
    env.now_ms = [this] { return clock_.wall(); };
    auto meta = std::make_shared<SyncMetaStore>([this](std::function<void(db::Database*)> t) { t(meta_db_.get()); },
                                                env.post_ui);
    adapters_["profiles"] = CreateProfilesAdapterWith(profile_host_, env);
    adapters_["bookmarks"] = CreateBookmarksAdapter([this] { return bookmark_access_.get(); }, env);
    auto history = CreateHistoryAdapters([this] { return history_access_.get(); }, env);
    adapters_["history"] = std::move(history[0]);
    adapters_["history_deletes"] = std::move(history[1]);
    adapters_["settings"] = CreateSettingsAdapter(&prefs_, meta, env);
    adapters_["passwords"] =
        CreatePasswordsAdapter([this]() -> passwords::PasswordSyncSource* { return passwords_available ? &passwords_ : nullptr; },
                               env);
    adapters_["tabs"] = CreateTabsAdapter([this] { return &session_; }, meta, [this] { return "Device " + std::to_string(index_); },
                                          "simdev" + std::to_string(index_), env);
  }

  ~Device() {
    adapters_.clear();
    prefs_.Shutdown();
  }

  // Starts every adapter (before the first sync, like the engine at sign-in).
  void StartAll() {
    for (auto& [coll, a] : adapters_) {
      a->Start(&clock_, [this, coll = coll](OutgoingRecord r) { Queue(coll, std::move(r)); });
    }
    Pump();
  }

  void Pump() {
    for (int guard = 0; guard < 100000 && !queue_.empty(); ++guard) {
      auto t = std::move(queue_.front());
      queue_.pop_front();
      t();
    }
  }

  // One sync of |coll|: download (paged) and apply, first sync = CollectAll after the download,
  // then upload the outbox (conflicts are merged and retried at the next sync).
  // Downloads only the first page of changes, then continues like Sync (tests of partial order).
  void SyncPage(const std::string& coll, size_t page) { Sync(coll, page, 1); }

  void Sync(const std::string& coll, size_t page = 5, int max_pages = -1) {
    Download(coll, page, max_pages);
    Upload(coll);
  }

  // Download and apply (SYNC_PROTOCOL 12.3). A read from since=0 (first sync, after a 410) is a
  // full read (12.4): its continuation pages carry the first page's purged_seq, a 410 on them
  // restarts it from 0, and once it is complete CollectAll uploads what the server lacks. An
  // incremental read that gets 410 turns into such a full read. A batch the adapter could not
  // apply (ApplyResult::applied = false) records nothing and leaves the cursor where it was; the
  // next Download fetches it again.
  void Download(const std::string& coll, size_t page = 5, int max_pages = -1) {
    Pump();  // UI tasks posted since the last step (the app's UI thread runs them by itself)
    if (!online) return;
    State& s = state_[coll];
    CollectionAdapter* a = adapters_[coll].get();
    bool more = true;
    bool failed = false;
    for (int pages = 0; more && pages != max_pages; ++pages) {
      if (server_->Gone(coll, s.last_seq, s.full_read_purged)) {
        if (!s.full_read_purged) {
          // 410 on an incremental read: full resync with merge; server versions are learned anew.
          ++resyncs;
          s.versions.clear();
          s.collected = false;
        }
        s.last_seq = 0;
      }
      if (s.last_seq == 0) s.full_read_purged = server_->PurgedSeq(coll);
      uint64_t next = 0;
      std::vector<FakeServer::Change> changes = server_->Changes(coll, s.last_seq, page, &next, &more);
      if (changes.empty()) {
        s.last_seq = next;
        if (!more) s.full_read_purged.reset();
        break;
      }
      std::vector<IncomingRecord> in;
      for (const FakeServer::Change& ch : changes) {
        IncomingRecord r;
        r.plain_record = ch.record.payload;
        r.server_deleted = ch.record.deleted;
        in.push_back(std::move(r));
      }
      ApplyResult result;
      bool called = false;
      a->ApplyRemoteResult(in, [&](ApplyResult r) {
        result = std::move(r);
        called = true;
      });
      Pump();
      if (!called) ++missing_done;
      if (!called || !result.applied) {
        ++not_applied;
        failed = true;
        break;
      }
      for (const FakeServer::Change& ch : changes) s.versions[ch.id] = ch.record.version;
      std::vector<OutgoingRecord>& merged = result.upload;
      std::set<std::string> returned;
      for (OutgoingRecord& r : merged) {
        returned.insert(r.natural_id);
        s.outbox[r.natural_id] = std::move(r);
      }
      // Re-base pending writes of downloaded records (SYNC_PROTOCOL 12.3).
      for (const FakeServer::Change& ch : changes) {
        auto pending = s.outbox.find(ch.id);
        if (pending == s.outbox.end() || returned.count(ch.id)) continue;
        IncomingRecord cur;
        cur.plain_record = ch.record.payload;
        cur.server_deleted = ch.record.deleted;
        OutgoingRecord rebased = a->MergeConflict(pending->second, cur);
        if (SameRecord(rebased.plain_record, ch.record.payload)) {
          s.outbox.erase(pending);
        } else {
          pending->second = std::move(rebased);
        }
      }
      s.last_seq = next;
      if (!more) s.full_read_purged.reset();
    }
    if (!s.collected && !failed && !s.full_read_purged) {
      s.collected = true;
      a->CollectAll([&](std::vector<OutgoingRecord> out) {
        for (OutgoingRecord& r : out) {
          auto v = s.versions.find(r.natural_id);
          if (v != s.versions.end()) {
            // Already on the server: only if different.
            const auto& recs = server_->Records(coll);
            auto sr = recs.find(r.natural_id);
            if (sr != recs.end() && SameRecord(r.plain_record, sr->second.payload)) continue;
          }
          s.outbox[r.natural_id] = std::move(r);
        }
      });
      Pump();
    }
  }

  // Upload the outbox; conflicts are merged and retried at the next upload.
  void Upload(const std::string& coll) {
    Pump();
    if (!online) return;
    State& s = state_[coll];
    CollectionAdapter* a = adapters_[coll].get();
    std::vector<std::string> ids;
    for (const auto& [id, r] : s.outbox) ids.push_back(id);
    for (const std::string& id : ids) {
      OutgoingRecord& r = s.outbox[id];
      FakeServer::Record current;
      const uint64_t expected = s.versions.count(id) ? s.versions[id] : 0;
      if (server_->Put(coll, id, expected, r.plain_record, r.deleted, &current)) {
        s.versions[id] = current.version;
        s.outbox.erase(id);
      } else {
        IncomingRecord cur;
        cur.plain_record = current.payload;
        cur.server_deleted = current.deleted;
        r = a->MergeConflict(r, cur);
        s.versions[id] = current.version;
        ++conflicts;
        // The next download brings the current copy to ApplyRemote as well.
      }
    }
  }

  void SyncAll() {
    for (const std::string& c : Collections()) Sync(c);
  }

  bool Idle() const {
    for (const auto& [coll, s] : state_) {
      if (!s.outbox.empty()) return false;
    }
    return queue_.empty();
  }
  bool CaughtUp() const {
    for (const std::string& c : Collections()) {
      auto it = state_.find(c);
      if (server_->Head(c) != (it == state_.end() ? 0 : it->second.last_seq)) return false;
    }
    return true;
  }

  // Diagnostics when a run does not settle: what each device still wants to upload.
  void DumpPending() const {
    for (const auto& [coll, s] : state_) {
      for (const auto& [id, r] : s.outbox) {
        std::fprintf(stderr, "dev%d pending %s/%s: %s\n", index_, coll.c_str(), id.c_str(),
                     HexEncode(std::string(r.plain_record.begin(), r.plain_record.end())).c_str());
        auto sr = server_->Records(coll).find(id);
        if (sr != server_->Records(coll).end()) {
          std::fprintf(stderr, "   server v%llu: %s\n", static_cast<unsigned long long>(sr->second.version),
                       HexEncode(std::string(sr->second.payload.begin(), sr->second.payload.end())).c_str());
        }
      }
      if (server_->Head(coll) != s.last_seq) std::fprintf(stderr, "dev%d behind on %s\n", index_, coll.c_str());
    }
  }

  static bool SameRecord(const Bytes& a, const Bytes& b) {
    pb::PlainRecord x, y;
    if (!pb::Decode(a, &x) || !pb::Decode(b, &y)) return a == b;
    return pb::EncodeToString(x) == pb::EncodeToString(y);
  }

  // ---- local stores ----
  bookmarks::BookmarkStore Bookmarks() { return bookmarks::BookmarkStore(*bookmarks_db_, [this] { return clock_.wall(); }); }
  void BookmarksChanged() {
    bookmark_access_->LocalChange();
    Pump();
  }
  history::HistoryStore& History() {
    if (!history_store_) history_store_ = std::make_unique<history::HistoryStore>(*history_db_, [this] { return clock_.wall(); });
    return *history_store_;
  }
  void HistoryChanged() {
    history_access_->LocalChange();
    Pump();
  }
  db::Database& history_db() { return *history_db_; }
  db::Database& bookmarks_db() { return *bookmarks_db_; }
  prefs::Prefs& prefs() { return prefs_; }
  FakePasswords& passwords() { return passwords_; }
  FakeSession& session() { return session_; }
  FakeProfileHost& profiles() { return *profile_host_; }
  FakeClock& clock() { return clock_; }
  CollectionAdapter& adapter(const std::string& coll) { return *adapters_[coll]; }
  int index() const { return index_; }
  std::string profile_key() const { return "simdev" + std::to_string(index_); }
  int bookmark_changes_from_sync() const { return bookmark_access_->changed_from_sync; }

  // A full resync with merge started by the engine itself (12.4: key rotation, the device that
  // did "Reset sync"): the next Download reads |coll| from 0 and CollectAll uploads what the
  // server lacks. (A reset does not send devices whose cursor is at the head into a 410:
  // purged_seq = seq is not above their cursor.)
  void ForceFullResync(const std::string& coll) {
    State& s = state_[coll];
    s.last_seq = 0;
    s.full_read_purged.reset();
    s.versions.clear();
    s.collected = false;
  }

  FakeBookmarkAccess& bookmark_access() { return *bookmark_access_; }
  FakeHistoryAccess& history_access() { return *history_access_; }
  uint64_t last_seq(const std::string& coll) { return state_[coll].last_seq; }

  bool online = true;
  bool passwords_available = true;  // false: no password source registered (find_source returns nullptr)
  int conflicts = 0;
  int missing_done = 0;
  int resyncs = 0;      // 410 answers that started a full resync
  int not_applied = 0;  // batches the adapter reported as not applied

 private:
  struct State {
    uint64_t last_seq = 0;
    std::optional<uint64_t> full_read_purged;  // set while a full read is in progress
    bool collected = false;
    std::map<std::string, uint64_t> versions;
    std::map<std::string, OutgoingRecord> outbox;
  };
  void Queue(const std::string& coll, OutgoingRecord r) { state_[coll].outbox[r.natural_id] = std::move(r); }

  int index_;
  FakeServer* server_;
  FakeClock clock_;
  std::shared_ptr<FakeProfileHost> profile_host_;
  std::unique_ptr<db::Database> bookmarks_db_;
  std::unique_ptr<db::Database> history_db_;
  std::unique_ptr<db::Database> meta_db_;
  std::unique_ptr<history::HistoryStore> history_store_;
  std::unique_ptr<FakeBookmarkAccess> bookmark_access_;
  std::unique_ptr<FakeHistoryAccess> history_access_;
  prefs::Prefs prefs_;
  FakePasswords passwords_;
  FakeSession session_;
  std::deque<std::function<void()>> queue_;
  std::map<std::string, std::unique_ptr<CollectionAdapter>> adapters_;
  std::map<std::string, State> state_;
};

// Syncs every device until nothing changes any more (all online). False if it did not settle.
inline bool Settle(std::vector<std::unique_ptr<Device>>& devices, int max_rounds = 30) {
  for (auto& d : devices) d->online = true;
  for (int round = 0; round < max_rounds; ++round) {
    for (auto& d : devices) d->SyncAll();
    bool quiet = true;
    for (auto& d : devices) quiet = quiet && d->Idle() && d->CaughtUp();
    if (quiet) return true;
  }
  for (auto& d : devices) d->DumpPending();
  return false;
}

// ------------------------------------------------------------------ canonical views

// The bookmark tree as text: roots and Recovered items, children in order, without Recently
// deleted. The local position of the Recovered items folder is not synced and is left out.
inline std::string BookmarkTreeText(Device& d) {
  bookmarks::BookmarkStore store = d.Bookmarks();
  std::string out;
  std::function<void(const std::vector<bookmarks::TreeNode>&, int)> walk = [&](const std::vector<bookmarks::TreeNode>& nodes,
                                                                                 int depth) {
    for (const bookmarks::TreeNode& t : nodes) {
      if (t.node.guid == kRecoveredItemsGuid) continue;
      out += std::string(static_cast<size_t>(depth) * 2, ' ') + t.node.guid + " " + t.node.title + " " + t.node.url + "\n";
      walk(t.children, depth + 1);
    }
  };
  for (const bookmarks::TreeNode& root : store.Tree()) {
    out += "[" + root.node.root + "]\n";
    walk(root.children, 1);
  }
  if (std::optional<bookmarks::Node> rec = store.GetByGuid(kRecoveredItemsGuid); rec && !rec->deleted) {
    out += "[recovered]\n";
    const std::vector<bookmarks::TreeNode> sub = store.Tree(rec->id);
    if (!sub.empty()) walk(sub.front().children, 1);
  }
  return out;
}

}  // namespace veyra::sync::sim
