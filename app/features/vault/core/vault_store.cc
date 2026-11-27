#include "app/features/vault/core/vault_store.h"

#include <algorithm>
#include <cctype>
#include <deque>
#include <filesystem>
#include <map>
#include <set>
#include <system_error>
#include <unordered_map>

#include "app/features/sync/core/protocol_crypto.h"
#include "app/features/vault/core/name_rules.h"
#include "app/features/vault/core/vault_pb.h"
#include "app/services/db/database.h"
#include "app/services/db/db_worker.h"
#include "app/services/util/utf8_path.h"

namespace veyra::vault {

namespace {

const std::vector<db::Migration>& Migrations() {
  static const std::vector<db::Migration> m = {
      {1,
       "CREATE TABLE kv(k TEXT PRIMARY KEY, v TEXT NOT NULL);"
       // rid is the FTS rowid: FTS5 rows are found by rowid (an UNINDEXED id column would mean a full scan).
       "CREATE TABLE nodes(rid INTEGER PRIMARY KEY, id TEXT NOT NULL UNIQUE, parent TEXT NOT NULL, wire TEXT NOT NULL,"
       " meta TEXT NOT NULL);"
       "CREATE INDEX nodes_parent ON nodes(parent);"
       "CREATE VIRTUAL TABLE nodes_fts USING fts5(id UNINDEXED, name, tags, body,"
       " tokenize='unicode61 remove_diacritics 2', prefix='2 3');"
       "CREATE TABLE seen(id TEXT PRIMARY KEY, max_version INTEGER NOT NULL);"
       "CREATE TABLE stash(id TEXT PRIMARY KEY, wire TEXT NOT NULL, meta TEXT NOT NULL);"
       "CREATE TABLE outbox(seq INTEGER PRIMARY KEY, op_id TEXT NOT NULL, node_id TEXT NOT NULL, kind TEXT NOT NULL,"
       " args TEXT NOT NULL, base_version INTEGER NOT NULL, attempts INTEGER NOT NULL, conflicts INTEGER NOT NULL,"
       " created_ms INTEGER NOT NULL);"
       "CREATE TABLE transfers(id TEXT PRIMARY KEY, json TEXT NOT NULL, fk TEXT NOT NULL);"},
  };
  return m;
}

std::string Fold0(const std::string& s) {
  auto f = Fold(s);
  return f ? *f : s;
}

void StripKeys(NodeMeta& m) {
  m.content.file_key.clear();
  m.thumb.content.file_key.clear();
  m.note_content.file_key.clear();
}

void StripKeys(StashMeta& m) {
  m.content.file_key.clear();
  m.thumb.content.file_key.clear();
}

std::string FtsBody(const NodeMeta& m) {
  std::string body = m.note_text;
  for (const std::string* s : {&m.link_url, &m.link_title, &m.link_description}) {
    if (s->empty()) continue;
    if (!body.empty()) body += ' ';
    body += *s;
  }
  return body;
}

std::string FtsTags(const NodeMeta& m) {
  std::string out;
  for (const std::string& t : m.tags) {
    if (!out.empty()) out += ' ';
    out += t;
  }
  return out;
}

int64_t Changed(const IndexedNode& n) {
  return std::max(n.wire.modified_at_ms, n.wire.created_at_ms);
}

// Order for List: folders first, then the sort key, then name.
bool Less(const IndexedNode& a, const IndexedNode& b, SortKey key, bool desc) {
  const bool fa = a.wire.folder, fb = b.wire.folder;
  if (fa != fb) return fa;
  auto by_name = [&] {
    if (a.name_fold != b.name_fold) return a.name_fold < b.name_fold;
    return a.wire.node_id < b.wire.node_id;
  };
  int c = 0;
  switch (key) {
    case SortKey::kName: break;
    case SortKey::kModified: c = a.meta.modified_ms < b.meta.modified_ms ? -1 : a.meta.modified_ms > b.meta.modified_ms; break;
    case SortKey::kAdded: c = a.meta.created_ms < b.meta.created_ms ? -1 : a.meta.created_ms > b.meta.created_ms; break;
    case SortKey::kSize: c = a.meta.size < b.meta.size ? -1 : a.meta.size > b.meta.size; break;
    case SortKey::kKind: c = a.category < b.category ? -1 : a.category > b.category; break;
  }
  if (c != 0) return desc ? c > 0 : c < 0;
  if (key == SortKey::kName && desc && a.name_fold != b.name_fold) return a.name_fold > b.name_fold;
  return by_name();
}

// FTS5 string literal.
std::string FtsQuote(std::string_view s) {
  std::string out = "\"";
  for (char c : s) {
    if (c == '"') out += '"';
    out += c;
  }
  out += '"';
  return out;
}

std::string LowerAscii(std::string s) {
  for (char& c : s) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return s;
}

class SqliteVaultStore : public VaultStore {
 public:
  explicit SqliteVaultStore(std::string path) : path_(std::move(path)) {}

  bool Load() {
    auto db = db::Database::Open(path_);
    if (!db) return false;
    std::string err;
    if (!db->Migrate(Migrations(), &err)) return false;
    if (auto st = db->Prepare("SELECT k, v FROM kv")) {
      while (st->Step()) kv_[st->ColumnText(0)] = st->ColumnText(1);
    }
    if (auto st = db->Prepare("SELECT id, max_version FROM seen")) {
      while (st->Step()) seen_[st->ColumnText(0)] = static_cast<uint64_t>(st->ColumnInt64(1));
    }
    if (auto st = db->Prepare("SELECT wire, meta FROM nodes")) {
      while (st->Step()) {
        IndexedNode n;
        auto w = sync::FromB64(st->ColumnText(0));
        auto m = sync::FromB64(st->ColumnText(1));
        if (!w || !m || !pb::DecodeWireNode(*w, &n.wire)) continue;
        auto meta = pb::DecodeNodeMeta(*m);
        if (!meta) continue;
        n.meta = std::move(*meta);
        Index(std::move(n));
      }
    }
    if (auto st = db->Prepare("SELECT wire, meta FROM stash")) {
      while (st->Step()) {
        IndexedStash s;
        auto w = sync::FromB64(st->ColumnText(0));
        auto m = sync::FromB64(st->ColumnText(1));
        if (!w || !m || !pb::DecodeStashItem(*w, &s.wire)) continue;
        auto meta = pb::DecodeStashMeta(*m);
        if (!meta) continue;
        s.meta = std::move(*meta);
        stash_[s.wire.item_id] = std::move(s);
      }
    }
    if (auto st = db->Prepare(
            "SELECT seq, op_id, node_id, kind, args, base_version, attempts, conflicts, created_ms FROM outbox "
            "ORDER BY seq")) {
      while (st->Step()) {
        Intent i;
        i.seq = st->ColumnInt64(0);
        i.op_id = sync::FromB64(st->ColumnText(1)).value_or(Bytes{});
        i.node_id = st->ColumnText(2);
        i.kind = st->ColumnText(3);
        i.args_json = st->ColumnText(4);
        i.base_version = static_cast<uint64_t>(st->ColumnInt64(5));
        i.attempts = st->ColumnInt(6);
        i.conflicts = st->ColumnInt(7);
        i.created_ms = st->ColumnInt64(8);
        next_seq_ = std::max(next_seq_, i.seq + 1);
        intents_.push_back(std::move(i));
      }
    }
    if (auto st = db->Prepare("SELECT id, json, fk FROM transfers")) {
      while (st->Step()) {
        TransferRecord t;
        t.id = st->ColumnText(0);
        t.json = st->ColumnText(1);
        t.sealed_fk = sync::FromB64(st->ColumnText(2)).value_or(Bytes{});
        transfers_[t.id] = std::move(t);
      }
    }
    db.reset();
    worker_ = std::make_unique<db::DbWorker>(path_, Migrations());
    return true;
  }

  ~SqliteVaultStore() override { Flush(); }

  // ---- kv ----
  std::optional<std::string> Get(const std::string& key) const override {
    auto it = kv_.find(key);
    if (it == kv_.end()) return std::nullopt;
    return it->second;
  }
  void Put(const std::string& key, const std::string& value) override {
    kv_[key] = value;
    Post([key, value](db::Database& db) {
      auto st = db.Prepare("INSERT INTO kv(k, v) VALUES(?, ?) ON CONFLICT(k) DO UPDATE SET v = excluded.v");
      if (st) st->Bind(1, key).Bind(2, value).Run();
    });
  }

  // ---- nodes ----
  void ApplyNodes(const std::vector<IndexedNode>& upserts, const std::vector<std::string>& removed,
                  uint64_t cursor) override {
    struct Row {
      std::string id, parent, wire, meta, name, tags, body;
      uint64_t max_version;
    };
    auto rows = std::make_shared<std::vector<Row>>();
    for (IndexedNode n : upserts) {
      StripKeys(n.meta);
      if (full_read_) full_seen_.insert(n.wire.node_id);
      uint64_t& mv = seen_[n.wire.node_id];
      mv = std::max(mv, n.wire.version);
      rows->push_back({n.wire.node_id, n.wire.parent_id, sync::B64(pb::EncodeWireNode(n.wire)),
                       sync::B64(pb::EncodeNodeMeta(n.meta)), n.meta.name, FtsTags(n.meta), FtsBody(n.meta), mv});
      Index(std::move(n));
    }
    auto gone = std::make_shared<std::vector<std::string>>(removed);
    for (const std::string& id : removed) Unindex(id);
    if (cursor) kv_["vault_cursor"] = std::to_string(cursor);
    Post([rows, gone, cursor](db::Database& db) {
      if (!db.BeginTransaction()) return;
      for (const Row& r : *rows) {
        if (auto st = db.Prepare(
                "INSERT INTO nodes(id, parent, wire, meta) VALUES(?, ?, ?, ?) ON CONFLICT(id) DO UPDATE SET"
                " parent = excluded.parent, wire = excluded.wire, meta = excluded.meta")) {
          st->Bind(1, r.id).Bind(2, r.parent).Bind(3, r.wire).Bind(4, r.meta).Run();
        }
        int64_t rid = 0;
        if (auto st = db.Prepare("SELECT rid FROM nodes WHERE id = ?")) {
          st->Bind(1, r.id);
          if (st->Step()) rid = st->ColumnInt64(0);
        }
        if (auto st = db.Prepare("DELETE FROM nodes_fts WHERE rowid = ?")) st->Bind(1, rid).Run();
        if (auto st = db.Prepare("INSERT INTO nodes_fts(rowid, id, name, tags, body) VALUES(?, ?, ?, ?, ?)")) {
          st->Bind(1, rid).Bind(2, r.id).Bind(3, r.name).Bind(4, r.tags).Bind(5, r.body).Run();
        }
        if (auto st = db.Prepare("INSERT OR REPLACE INTO seen(id, max_version) VALUES(?, ?)")) {
          st->Bind(1, r.id).Bind(2, static_cast<int64_t>(r.max_version)).Run();
        }
      }
      for (const std::string& id : *gone) {
        int64_t rid = 0;
        if (auto st = db.Prepare("SELECT rid FROM nodes WHERE id = ?")) {
          st->Bind(1, id);
          if (st->Step()) rid = st->ColumnInt64(0);
        }
        if (rid) {
          if (auto st = db.Prepare("DELETE FROM nodes_fts WHERE rowid = ?")) st->Bind(1, rid).Run();
        }
        if (auto st = db.Prepare("DELETE FROM nodes WHERE id = ?")) st->Bind(1, id).Run();
      }
      if (cursor) {
        if (auto st = db.Prepare("INSERT OR REPLACE INTO kv(k, v) VALUES('vault_cursor', ?)")) {
          st->Bind(1, std::to_string(cursor)).Run();
        }
      }
      db.Commit();
    });
  }

  void BeginFullRead() override {
    full_read_ = true;
    full_seen_.clear();
  }
  void FinishFullRead(uint64_t cursor) override {
    std::vector<std::string> gone;
    for (const auto& [id, n] : nodes_) {
      if (!full_seen_.count(id)) gone.push_back(id);
    }
    full_read_ = false;
    full_seen_.clear();
    ApplyNodes({}, gone, cursor);
  }

  std::optional<IndexedNode> Node(const std::string& node_id) const override {
    auto it = nodes_.find(node_id);
    if (it == nodes_.end()) return std::nullopt;
    return it->second;
  }

  std::vector<IndexedNode> List(const ListQuery& q, uint32_t* total) const override {
    std::vector<const IndexedNode*> found;
    if (q.trash) {
      for (const auto& [id, n] : nodes_) {
        if (n.wire.trashed_at_ms) found.push_back(&n);
      }
    } else {
      auto it = children_.find(q.folder_id);
      if (it != children_.end()) {
        for (const std::string& id : it->second) {
          const IndexedNode& n = nodes_.at(id);
          if (!n.wire.trashed_at_ms) found.push_back(&n);
        }
      }
    }
    std::sort(found.begin(), found.end(),
              [&](const IndexedNode* a, const IndexedNode* b) { return Less(*a, *b, q.sort, q.descending); });
    if (total) *total = static_cast<uint32_t>(found.size());
    std::vector<IndexedNode> out;
    for (size_t i = q.offset; i < found.size() && out.size() < q.limit; ++i) out.push_back(*found[i]);
    return out;
  }

  std::vector<IndexedNode> Search(const SearchQuery& q, uint32_t* total) const override {
    std::vector<std::string> ids;
    bool ranked = false;
    if (!q.text.empty()) {
      ranked = true;
      if (!FtsSearch(q.text, &ids)) ids = ScanSearch(q.text);
    } else {
      for (const auto& [id, n] : nodes_) ids.push_back(id);
    }
    std::vector<const IndexedNode*> hits;
    std::vector<std::string> tag_folds;
    for (const std::string& t : q.tags) tag_folds.push_back(Fold0(t));
    for (const std::string& id : ids) {
      auto it = nodes_.find(id);
      if (it == nodes_.end()) continue;
      const IndexedNode& n = it->second;
      if (!q.include_trash && InTrash(id)) continue;
      if (!q.categories.empty() &&
          std::find(q.categories.begin(), q.categories.end(), n.category) == q.categories.end()) {
        continue;
      }
      if (!q.extensions.empty()) {
        const std::string ext = Extension(n.meta.name);
        if (std::find(q.extensions.begin(), q.extensions.end(), ext) == q.extensions.end()) continue;
      }
      bool tags_ok = true;
      for (const std::string& want : tag_folds) {
        bool has = false;
        for (const std::string& t : n.meta.tags) has = has || Fold0(t) == want;
        tags_ok = tags_ok && has;
      }
      if (!tags_ok) continue;
      if (!q.within_folder.empty() && !Within(id, q.within_folder)) continue;
      hits.push_back(&n);
    }
    if (!ranked) {
      std::sort(hits.begin(), hits.end(),
                [](const IndexedNode* a, const IndexedNode* b) { return Changed(*a) > Changed(*b); });
    }
    if (total) *total = static_cast<uint32_t>(hits.size());
    std::vector<IndexedNode> out;
    for (size_t i = 0; i < hits.size() && out.size() < q.limit; ++i) out.push_back(*hits[i]);
    return out;
  }

  std::vector<IndexedNode> Recent(uint32_t limit, const std::vector<Category>& categories) const override {
    std::vector<const IndexedNode*> all;
    for (const auto& [id, n] : nodes_) {
      if (n.wire.folder || InTrash(id)) continue;
      if (!categories.empty() && std::find(categories.begin(), categories.end(), n.category) == categories.end()) {
        continue;
      }
      all.push_back(&n);
    }
    const size_t k = std::min<size_t>(limit, all.size());
    std::partial_sort(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(k), all.end(),
                      [](const IndexedNode* a, const IndexedNode* b) { return Changed(*a) > Changed(*b); });
    std::vector<IndexedNode> out;
    for (size_t i = 0; i < k; ++i) out.push_back(*all[i]);
    return out;
  }

  std::vector<IndexedNode> Path(const std::string& node_id) const override {
    std::vector<IndexedNode> out;
    auto it = nodes_.find(node_id);
    std::string parent = it == nodes_.end() ? std::string() : it->second.wire.parent_id;
    for (int depth = 0; !parent.empty() && depth < kMaxDepth + 2; ++depth) {
      auto p = nodes_.find(parent);
      if (p == nodes_.end()) break;
      out.push_back(p->second);
      parent = p->second.wire.parent_id;
    }
    std::reverse(out.begin(), out.end());
    return out;
  }

  std::vector<std::string> Subtree(const std::string& folder_id, uint32_t max) const override {
    std::vector<std::string> out;
    std::deque<std::string> todo{folder_id};
    while (!todo.empty() && out.size() < max) {
      const std::string cur = todo.front();
      todo.pop_front();
      auto it = children_.find(cur);
      if (it == children_.end()) continue;
      for (const std::string& id : it->second) {
        out.push_back(id);
        todo.push_back(id);
        if (out.size() >= max) break;
      }
    }
    return out;
  }

  uint64_t SubtreeSize(const std::string& folder_id) const override {
    uint64_t total = 0;
    for (const std::string& id : Subtree(folder_id, 1000000)) {
      const IndexedNode& n = nodes_.at(id);
      if (!n.wire.folder) total += n.meta.size;
    }
    return total;
  }

  std::vector<TagCount> Tags(uint32_t limit) const override {
    std::map<std::string, TagCount> counts;
    for (const auto& [id, n] : nodes_) {
      if (InTrash(id)) continue;
      for (const std::string& t : n.meta.tags) {
        TagCount& c = counts[Fold0(t)];
        if (c.tag.empty()) c.tag = t;
        ++c.count;
      }
    }
    std::vector<TagCount> out;
    for (auto& [k, c] : counts) out.push_back(c);
    std::sort(out.begin(), out.end(), [](const TagCount& a, const TagCount& b) {
      return a.count != b.count ? a.count > b.count : a.tag < b.tag;
    });
    if (out.size() > limit) out.resize(limit);
    return out;
  }

  bool NameUsed(const std::string& parent_id, const std::string& name_fold,
                const std::string& except_node_id) const override {
    auto it = children_.find(parent_id);
    if (it == children_.end()) return false;
    for (const std::string& id : it->second) {
      if (id == except_node_id) continue;
      const IndexedNode& n = nodes_.at(id);
      if (!n.wire.trashed_at_ms && n.name_fold == name_fold) return true;
    }
    return false;
  }

  uint32_t TrashCount() const override {
    uint32_t n = 0;
    for (const auto& [id, node] : nodes_) n += node.wire.trashed_at_ms ? 1 : 0;
    return n;
  }

  uint64_t MaxVersionSeen(const std::string& node_id) const override {
    auto it = seen_.find(node_id);
    return it == seen_.end() ? 0 : it->second;
  }

  void ForEachNode(const std::function<void(const IndexedNode&)>& fn) const override {
    for (const auto& [id, n] : nodes_) fn(n);
  }

  std::vector<std::string> Children(const std::string& parent_id) const override {
    auto it = children_.find(parent_id);
    if (it == children_.end()) return {};
    return std::vector<std::string>(it->second.begin(), it->second.end());
  }

  bool InTrash(const std::string& node_id) const override {
    std::string cur = node_id;
    for (int depth = 0; !cur.empty() && depth < kMaxDepth + 2; ++depth) {
      auto it = nodes_.find(cur);
      if (it == nodes_.end()) return false;
      if (it->second.wire.trashed_at_ms) return true;
      cur = it->second.wire.parent_id;
    }
    return false;
  }

  size_t NodeCount() const override { return nodes_.size(); }

  // ---- stash ----
  void ApplyStash(const std::vector<IndexedStash>& upserts, const std::vector<std::string>& removed,
                  uint64_t cursor) override {
    auto rows = std::make_shared<std::vector<std::pair<std::string, std::pair<std::string, std::string>>>>();
    for (IndexedStash s : upserts) {
      StripKeys(s.meta);
      if (stash_full_read_) stash_full_seen_.insert(s.wire.item_id);
      rows->push_back({s.wire.item_id, {sync::B64(pb::EncodeStashItem(s.wire)), sync::B64(pb::EncodeStashMeta(s.meta))}});
      stash_[s.wire.item_id] = std::move(s);
    }
    auto gone = std::make_shared<std::vector<std::string>>(removed);
    for (const std::string& id : removed) stash_.erase(id);
    if (cursor) kv_["stash_cursor"] = std::to_string(cursor);
    Post([rows, gone, cursor](db::Database& db) {
      if (!db.BeginTransaction()) return;
      for (const auto& [id, v] : *rows) {
        if (auto st = db.Prepare("INSERT OR REPLACE INTO stash(id, wire, meta) VALUES(?, ?, ?)")) {
          st->Bind(1, id).Bind(2, v.first).Bind(3, v.second).Run();
        }
      }
      for (const std::string& id : *gone) {
        if (auto st = db.Prepare("DELETE FROM stash WHERE id = ?")) st->Bind(1, id).Run();
      }
      if (cursor) {
        if (auto st = db.Prepare("INSERT OR REPLACE INTO kv(k, v) VALUES('stash_cursor', ?)")) {
          st->Bind(1, std::to_string(cursor)).Run();
        }
      }
      db.Commit();
    });
  }

  void BeginStashFullRead() override {
    stash_full_read_ = true;
    stash_full_seen_.clear();
  }
  void FinishStashFullRead(uint64_t cursor) override {
    std::vector<std::string> gone;
    for (const auto& [id, s] : stash_) {
      if (!stash_full_seen_.count(id)) gone.push_back(id);
    }
    stash_full_read_ = false;
    stash_full_seen_.clear();
    ApplyStash({}, gone, cursor);
  }

  std::vector<IndexedStash> StashItems() const override {
    std::vector<IndexedStash> out;
    for (const auto& [id, s] : stash_) out.push_back(s);
    std::sort(out.begin(), out.end(), [](const IndexedStash& a, const IndexedStash& b) {
      return a.wire.created_at_ms != b.wire.created_at_ms ? a.wire.created_at_ms > b.wire.created_at_ms
                                                          : a.wire.item_id < b.wire.item_id;
    });
    return out;
  }

  std::optional<IndexedStash> StashItem(const std::string& item_id) const override {
    auto it = stash_.find(item_id);
    if (it == stash_.end()) return std::nullopt;
    return it->second;
  }

  // ---- outbox ----
  void AddIntent(const Intent& in) override {
    Intent i = in;
    if (i.seq <= 0) i.seq = next_seq_;
    next_seq_ = std::max(next_seq_, i.seq + 1);
    intents_.push_back(i);
    SaveIntent(i);
  }
  void UpdateIntent(const Intent& i) override {
    for (Intent& x : intents_) {
      if (x.seq == i.seq) x = i;
    }
    SaveIntent(i);
  }
  void RemoveIntent(int64_t seq) override {
    intents_.erase(std::remove_if(intents_.begin(), intents_.end(), [seq](const Intent& i) { return i.seq == seq; }),
                   intents_.end());
    Post([seq](db::Database& db) {
      if (auto st = db.Prepare("DELETE FROM outbox WHERE seq = ?")) st->Bind(1, seq).Run();
    });
  }
  std::vector<Intent> Intents() const override { return intents_; }

  // ---- transfers ----
  void PutTransfer(const TransferRecord& t) override {
    transfers_[t.id] = t;
    const std::string fk = sync::B64(t.sealed_fk);
    Post([t, fk](db::Database& db) {
      if (auto st = db.Prepare("INSERT OR REPLACE INTO transfers(id, json, fk) VALUES(?, ?, ?)")) {
        st->Bind(1, t.id).Bind(2, t.json).Bind(3, fk).Run();
      }
    });
  }
  void RemoveTransfer(const std::string& id) override {
    transfers_.erase(id);
    Post([id](db::Database& db) {
      if (auto st = db.Prepare("DELETE FROM transfers WHERE id = ?")) st->Bind(1, id).Run();
    });
  }
  std::vector<TransferRecord> Transfers() const override {
    std::vector<TransferRecord> out;
    for (const auto& [id, t] : transfers_) out.push_back(t);
    return out;
  }

  void Wipe(std::function<void()> done) override {
    kv_.clear();
    nodes_.clear();
    children_.clear();
    seen_.clear();
    stash_.clear();
    intents_.clear();
    transfers_.clear();
    read_.reset();
    Post([](db::Database& db) {
      db.Execute(
          "DELETE FROM kv; DELETE FROM nodes; DELETE FROM nodes_fts; DELETE FROM seen; DELETE FROM stash;"
          " DELETE FROM outbox; DELETE FROM transfers;");
    });
    Flush();
    if (done) done();
  }

  void Flush() override {
    if (worker_) worker_->Flush();
  }

 private:
  void Post(std::function<void(db::Database&)> task) {
    if (worker_) worker_->Post(std::move(task));
  }

  void SaveIntent(const Intent& i) {
    const std::string op = sync::B64(i.op_id);
    Post([i, op](db::Database& db) {
      auto st = db.Prepare(
          "INSERT OR REPLACE INTO outbox(seq, op_id, node_id, kind, args, base_version, attempts, conflicts,"
          " created_ms) VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?)");
      if (!st) return;
      st->Bind(1, i.seq).Bind(2, op).Bind(3, i.node_id).Bind(4, i.kind).Bind(5, i.args_json)
          .Bind(6, static_cast<int64_t>(i.base_version)).Bind(7, i.attempts).Bind(8, i.conflicts)
          .Bind(9, i.created_ms).Run();
    });
  }

  void Index(IndexedNode n) {
    n.name_fold = Fold0(n.meta.name);
    n.category = CategoryFor(n.meta.kind, n.meta.mime, n.meta.name);
    const std::string id = n.wire.node_id;
    auto old = nodes_.find(id);
    if (old != nodes_.end() && old->second.wire.parent_id != n.wire.parent_id) {
      children_[old->second.wire.parent_id].erase(id);
    }
    children_[n.wire.parent_id].insert(id);
    nodes_[id] = std::move(n);
  }

  void Unindex(const std::string& id) {
    auto it = nodes_.find(id);
    if (it == nodes_.end()) return;
    children_[it->second.wire.parent_id].erase(id);
    nodes_.erase(it);
  }

  bool Within(const std::string& id, const std::string& folder) const {
    auto it = nodes_.find(id);
    std::string cur = it == nodes_.end() ? std::string() : it->second.wire.parent_id;
    for (int depth = 0; !cur.empty() && depth < kMaxDepth + 2; ++depth) {
      if (cur == folder) return true;
      auto p = nodes_.find(cur);
      if (p == nodes_.end()) return false;
      cur = p->second.wire.parent_id;
    }
    return false;
  }

  // The FTS5 expression of |text|: every word as a prefix, quoted phrases as phrases, all required.
  static std::string FtsExpression(std::string_view text) {
    std::string expr;
    size_t i = 0;
    while (i < text.size()) {
      while (i < text.size() && text[i] == ' ') ++i;
      if (i >= text.size()) break;
      std::string term;
      bool phrase = false;
      if (text[i] == '"') {
        const size_t end = text.find('"', i + 1);
        term = std::string(text.substr(i + 1, end == std::string_view::npos ? std::string_view::npos : end - i - 1));
        i = end == std::string_view::npos ? text.size() : end + 1;
        phrase = true;
      } else {
        const size_t end = text.find(' ', i);
        term = std::string(text.substr(i, end == std::string_view::npos ? std::string_view::npos : end - i));
        i = end == std::string_view::npos ? text.size() : end;
      }
      // Tokens FTS5 would split anyway; skip terms without any letter or digit.
      bool any = false;
      for (char c : term) any = any || static_cast<unsigned char>(c) >= 0x80 || std::isalnum(static_cast<unsigned char>(c));
      if (!any) continue;
      if (!expr.empty()) expr += " AND ";
      expr += FtsQuote(term);
      if (!phrase) expr += '*';
    }
    return expr;
  }

  bool FtsSearch(const std::string& text, std::vector<std::string>* ids) const {
    if (path_ == ":memory:") return false;
    if (!read_) {
      read_ = db::Database::OpenReadOnly(path_);
      if (!read_) return false;
    }
    const std::string expr = FtsExpression(text);
    if (expr.empty()) {
      for (const auto& [id, n] : nodes_) ids->push_back(id);
      return true;
    }
    auto st = read_->Prepare("SELECT id FROM nodes_fts WHERE nodes_fts MATCH ? ORDER BY rank LIMIT 20000");
    if (!st) return false;
    st->Bind(1, expr);
    while (st->Step()) ids->push_back(st->ColumnText(0));
    return st->ok();
  }

  // Fallback without a database file (tests with ":memory:"): case-insensitive prefix match of every term.
  std::vector<std::string> ScanSearch(const std::string& text) const {
    std::vector<std::string> terms;
    size_t i = 0;
    while (i < text.size()) {
      while (i < text.size() && (text[i] == ' ' || text[i] == '"')) ++i;
      size_t end = i;
      while (end < text.size() && text[end] != ' ' && text[end] != '"') ++end;
      if (end > i) terms.push_back(LowerAscii(text.substr(i, end - i)));
      i = end;
    }
    std::vector<std::string> out;
    for (const auto& [id, n] : nodes_) {
      const std::string hay = LowerAscii(n.meta.name + " " + FtsTags(n.meta) + " " + FtsBody(n.meta));
      bool all = true;
      for (const std::string& t : terms) {
        bool found = false;
        for (size_t p = hay.find(t); p != std::string::npos && !found; p = hay.find(t, p + 1)) {
          found = p == 0 || !std::isalnum(static_cast<unsigned char>(hay[p - 1]));
        }
        all = all && found;
      }
      if (all) out.push_back(id);
    }
    return out;
  }

  const std::string path_;
  std::unique_ptr<db::DbWorker> worker_;
  mutable std::unique_ptr<db::Database> read_;
  std::map<std::string, std::string> kv_;
  std::unordered_map<std::string, IndexedNode> nodes_;
  std::unordered_map<std::string, std::set<std::string>> children_;
  std::unordered_map<std::string, uint64_t> seen_;
  std::map<std::string, IndexedStash> stash_;
  std::vector<Intent> intents_;
  int64_t next_seq_ = 1;
  std::map<std::string, TransferRecord> transfers_;
  bool full_read_ = false;
  std::set<std::string> full_seen_;
  bool stash_full_read_ = false;
  std::set<std::string> stash_full_seen_;
};

}  // namespace

void SortForList(std::vector<IndexedNode>& nodes, SortKey key, bool desc) {
  for (IndexedNode& n : nodes) {
    if (n.name_fold.empty()) n.name_fold = Fold0(n.meta.name);
  }
  std::sort(nodes.begin(), nodes.end(),
            [&](const IndexedNode& a, const IndexedNode& b) { return Less(a, b, key, desc); });
}

bool MatchesQuery(const IndexedNode& n, const SearchQuery& q) {
  if (!q.categories.empty() &&
      std::find(q.categories.begin(), q.categories.end(), n.category) == q.categories.end()) {
    return false;
  }
  if (!q.extensions.empty() &&
      std::find(q.extensions.begin(), q.extensions.end(), Extension(n.meta.name)) == q.extensions.end()) {
    return false;
  }
  for (const std::string& t : q.tags) {
    const std::string want = Fold0(t);
    bool has = false;
    for (const std::string& x : n.meta.tags) has = has || Fold0(x) == want;
    if (!has) return false;
  }
  const std::string hay = LowerAscii(n.meta.name + " " + FtsTags(n.meta) + " " + FtsBody(n.meta));
  const std::string& text = q.text;
  size_t i = 0;
  while (i < text.size()) {
    while (i < text.size() && (text[i] == ' ' || text[i] == '"')) ++i;
    size_t end = i;
    while (end < text.size() && text[end] != ' ' && text[end] != '"') ++end;
    if (end > i) {
      const std::string t = LowerAscii(text.substr(i, end - i));
      bool found = false;
      for (size_t p = hay.find(t); p != std::string::npos && !found; p = hay.find(t, p + 1)) {
        found = p == 0 || !std::isalnum(static_cast<unsigned char>(hay[p - 1]));
      }
      if (!found) return false;
    }
    i = end;
  }
  return true;
}

void ParseSearchQuery(std::string_view query, SearchQuery* q) {
  std::string text;
  size_t i = 0;
  while (i < query.size()) {
    while (i < query.size() && (query[i] == ' ' || query[i] == '\t')) ++i;
    if (i >= query.size()) break;
    if (query[i] == '"') {
      const size_t end = query.find('"', i + 1);
      const std::string_view phrase =
          query.substr(i, end == std::string_view::npos ? std::string_view::npos : end - i + 1);
      if (!text.empty()) text += ' ';
      text += phrase;
      if (end == std::string_view::npos) text += '"';
      i = end == std::string_view::npos ? query.size() : end + 1;
      continue;
    }
    size_t end = i;
    while (end < query.size() && query[end] != ' ' && query[end] != '\t') ++end;
    const std::string word(query.substr(i, end - i));
    i = end;
    if (word.size() > 1 && word[0] == '#') {
      q->tags.push_back(word.substr(1));
      continue;
    }
    const std::string lower = LowerAscii(word);
    if (lower.rfind("type:", 0) == 0 && lower.size() > 5) {
      static const std::set<std::string> kTypes = {"folder", "image", "video", "audio", "document", "archive",
                                                   "code",   "note",  "link",  "other"};
      const std::string t = lower.substr(5);
      if (kTypes.count(t)) {
        q->categories.push_back(t);
        continue;
      }
    }
    if (lower.rfind("ext:", 0) == 0 && lower.size() > 4) {
      std::string e = lower.substr(4);
      if (!e.empty() && e[0] == '.') e.erase(0, 1);
      if (!e.empty()) {
        q->extensions.push_back(e);
        continue;
      }
    }
    if (!text.empty()) text += ' ';
    text += word;
  }
  q->text = text;
}

std::unique_ptr<VaultStore> VaultStore::Open(const std::string& db_path) {
  auto store = std::make_unique<SqliteVaultStore>(db_path);
  if (store->Load()) return store;
  // A damaged file: moved aside, rebuilt from the server (full read).
  if (db_path != ":memory:") {
    std::error_code ec;
    const std::filesystem::path p = PathFromUtf8(db_path);
    std::filesystem::path aside = p;
    aside += ".damaged";
    std::filesystem::remove(aside, ec);
    std::filesystem::rename(p, aside, ec);
    for (const char* suffix : {"-wal", "-shm"}) {
      std::filesystem::path side = p;
      side += suffix;
      std::filesystem::remove(side, ec);
    }
    store = std::make_unique<SqliteVaultStore>(db_path);
    if (store->Load()) return store;
  }
  store = std::make_unique<SqliteVaultStore>(":memory:");
  store->Load();
  return store;
}

}  // namespace veyra::vault
