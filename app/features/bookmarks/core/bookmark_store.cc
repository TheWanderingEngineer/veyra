#include "app/features/bookmarks/core/bookmark_store.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <map>
#include <random>
#include <set>
#include <unordered_map>
#include <unordered_set>

#include "app/core/url_input.h"
#include "app/features/bookmarks/core/bookmark_url.h"

namespace veyra::bookmarks {
namespace {

// Columns read by ReadNode, in order. |n| is the table alias.
constexpr char kNodeColumns[] =
    "n.id, n.guid, IFNULL(n.parent_id, 0), n.type, n.position, n.title, "
    "IFNULL(n.url, ''), n.created, n.modified, IFNULL(n.deleted, 0), "
    "IFNULL(n.root, '')";
constexpr int kNodeColumnCount = 11;

// Live child count of a folder (one extra column after kNodeColumns).
constexpr char kChildCountColumn[] =
    "(SELECT COUNT(*) FROM nodes c WHERE c.parent_id = n.id AND c.deleted IS NULL)";

constexpr char kNowMsSql[] = "CAST((julianday('now') - 2440587.5) * 86400000 AS INTEGER)";

Node ReadNode(const db::Statement& s) {
  Node node;
  node.id = s.ColumnInt64(0);
  node.guid = s.ColumnText(1);
  node.parent_id = s.ColumnInt64(2);
  node.type = s.ColumnInt(3) == 0 ? NodeType::kFolder : NodeType::kUrl;
  node.index = s.ColumnInt(4);
  node.title = s.ColumnText(5);
  node.url = s.ColumnText(6);
  node.created = s.ColumnInt64(7);
  node.modified = s.ColumnInt64(8);
  node.deleted = s.ColumnInt64(9);
  node.root = s.ColumnText(10);
  return node;
}

std::string Select(const std::string& tail, bool with_child_count = false) {
  std::string sql = std::string("SELECT ") + kNodeColumns;
  if (with_child_count) sql += std::string(", ") + kChildCountColumn;
  return sql + " FROM nodes n " + tail;
}

std::string LowerAscii(std::string_view s) {
  std::string out(s);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

std::string EscapeLike(std::string_view s) {
  std::string out;
  out.reserve(s.size() + 2);
  for (char c : s) {
    if (c == '\\' || c == '%' || c == '_') out.push_back('\\');
    out.push_back(c);
  }
  return out;
}

std::vector<int64_t> Dedupe(const std::vector<int64_t>& ids) {
  std::vector<int64_t> out;
  std::unordered_set<int64_t> seen;
  for (int64_t id : ids) {
    if (seen.insert(id).second) out.push_back(id);
  }
  return out;
}

const std::vector<db::Migration> kMigrations = {
    {1,
     // Version 1: node tree, tombstones, the three fixed roots.
     "CREATE TABLE nodes ("
     "  id INTEGER PRIMARY KEY,"
     "  guid TEXT NOT NULL UNIQUE,"
     "  parent_id INTEGER REFERENCES nodes(id) ON DELETE CASCADE,"
     "  type INTEGER NOT NULL CHECK (type IN (0, 1)),"
     "  position INTEGER NOT NULL DEFAULT 0,"
     "  title TEXT NOT NULL DEFAULT '',"
     "  url TEXT,"
     "  created INTEGER NOT NULL,"
     "  modified INTEGER NOT NULL,"
     "  deleted INTEGER,"                                // NULL = live.
     "  trash_root INTEGER NOT NULL DEFAULT 0,"          // 1 = Recently deleted entry.
     "  root TEXT UNIQUE"                                // 'bar' | 'other' | 'mobile'.
     ");"
     "CREATE INDEX nodes_children ON nodes(parent_id, position);"
     "CREATE INDEX nodes_url ON nodes(url) WHERE url IS NOT NULL;"
     "CREATE INDEX nodes_trash ON nodes(deleted) WHERE trash_root = 1;"
     "CREATE TABLE tombstones (guid TEXT PRIMARY KEY, deleted INTEGER NOT NULL) "
     "WITHOUT ROWID;"},
    {2,
     // Version 2: address-bar keywords of bookmarks (OMN-006). A separate
     // table: most bookmarks have none, and purging a node drops its row.
     "CREATE TABLE IF NOT EXISTS keywords ("
     "  node_id INTEGER PRIMARY KEY REFERENCES nodes(id) ON DELETE CASCADE,"
     "  keyword TEXT NOT NULL UNIQUE"
     ");"},
    {3,
     // Version 3: sync state of the bookmarks collection (SYNC-041/042, used only by
     // app/features/sync/collections/core/bookmarks_sync.h). One row per synced GUID: the merged
     // record as the server has it (hex PlainRecord) and what the local node looked like when
     // sync last looked at it, so local edits are found by comparison. Empty while sync is off.
     "CREATE TABLE IF NOT EXISTS sync_bookmarks ("
     "  guid TEXT PRIMARY KEY NOT NULL,"
     "  record TEXT NOT NULL,"
     "  deleted INTEGER NOT NULL DEFAULT 0,"
     "  updated_ms INTEGER NOT NULL DEFAULT 0,"
     "  materialized INTEGER NOT NULL DEFAULT 0,"
     "  displaced INTEGER NOT NULL DEFAULT 0,"
     "  local_title TEXT NOT NULL DEFAULT '',"
     "  local_url TEXT NOT NULL DEFAULT '',"
     "  local_parent TEXT NOT NULL DEFAULT ''"
     ") WITHOUT ROWID;"
     "CREATE TABLE IF NOT EXISTS sync_state (key TEXT PRIMARY KEY NOT NULL, value TEXT NOT NULL) WITHOUT ROWID;"},
};

std::string RootsInsertSql() {
  // Separate from kMigrations' literal so the roots use the C++ constants.
  char buf[1024];
  std::snprintf(buf, sizeof(buf),
                "INSERT INTO nodes(id, guid, parent_id, type, position, title, created, "
                "modified, root) VALUES "
                "(1, '%s', NULL, 0, 0, 'Bookmarks bar', %s, %s, 'bar'),"
                "(2, '%s', NULL, 0, 1, 'Other bookmarks', %s, %s, 'other'),"
                "(3, '%s', NULL, 0, 2, 'Mobile bookmarks', %s, %s, 'mobile');",
                kBookmarksBarGuid, kNowMsSql, kNowMsSql, kOtherBookmarksGuid, kNowMsSql,
                kNowMsSql, kMobileBookmarksGuid, kNowMsSql, kNowMsSql);
  return buf;
}

}  // namespace

const char* StatusName(Status status) {
  switch (status) {
    case Status::kOk: return "ok";
    case Status::kNotFound: return "not found";
    case Status::kInvalidArgument: return "invalid argument";
    case Status::kNotAllowed: return "not allowed";
    case Status::kStorageError: return "storage error";
  }
  return "unknown";
}

// static
const std::vector<db::Migration>& BookmarkStore::Migrations() {
  static const std::vector<db::Migration> migrations = [] {
    static const std::string v1 = std::string(kMigrations[0].sql) + RootsInsertSql();
    return std::vector<db::Migration>{{1, v1.c_str()}, kMigrations[1], kMigrations[2]};
  }();
  return migrations;
}

// static
int64_t BookmarkStore::SystemNowMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

// static
std::string BookmarkStore::NewGuid() {
  thread_local std::mt19937_64 rng{[] {
    std::random_device rd;
    return (static_cast<uint64_t>(rd()) << 32) ^ rd();
  }()};
  uint64_t hi = rng();
  uint64_t lo = rng();
  hi = (hi & 0xFFFFFFFFFFFF0FFFULL) | 0x0000000000004000ULL;  // Version 4.
  lo = (lo & 0x3FFFFFFFFFFFFFFFULL) | 0x8000000000000000ULL;  // RFC 4122 variant.
  char buf[37];
  std::snprintf(buf, sizeof(buf), "%08x-%04x-%04x-%04x-%012llx",
                static_cast<unsigned>(hi >> 32), static_cast<unsigned>((hi >> 16) & 0xFFFF),
                static_cast<unsigned>(hi & 0xFFFF), static_cast<unsigned>(lo >> 48),
                static_cast<unsigned long long>(lo & 0xFFFFFFFFFFFFULL));
  return buf;
}

BookmarkStore::BookmarkStore(db::Database& db, Clock clock)
    : db_(db), clock_(clock ? std::move(clock) : Clock(&SystemNowMs)) {}

// ------------------------------------------------------------------- Reads

std::optional<Node> BookmarkStore::Get(int64_t id) {
  auto s = db_.Prepare(Select("WHERE n.id = ?;", true));
  if (!s || !s->Bind(1, id).Step()) return std::nullopt;
  Node node = ReadNode(*s);
  node.child_count = node.is_folder() ? s->ColumnInt(kNodeColumnCount) : 0;
  return node;
}

std::optional<Node> BookmarkStore::GetByGuid(std::string_view guid) {
  auto s = db_.Prepare(Select("WHERE n.guid = ?;", true));
  if (!s || !s->Bind(1, guid).Step()) return std::nullopt;
  Node node = ReadNode(*s);
  node.child_count = node.is_folder() ? s->ColumnInt(kNodeColumnCount) : 0;
  return node;
}

std::vector<Node> BookmarkStore::Children(int64_t folder_id) {
  std::vector<Node> out;
  if (!IsLiveFolder(folder_id)) return out;
  auto s = db_.Prepare(
      Select("WHERE n.parent_id = ? AND n.deleted IS NULL ORDER BY n.position, n.id;",
             true));
  if (!s) return out;
  s->Bind(1, folder_id);
  while (s->Step()) {
    Node node = ReadNode(*s);
    node.child_count = node.is_folder() ? s->ColumnInt(kNodeColumnCount) : 0;
    out.push_back(std::move(node));
  }
  return out;
}

std::vector<TreeNode> BookmarkStore::Tree(int64_t root_id, bool folders_only,
                                          int max_depth) {
  std::vector<TreeNode> out;
  auto s = db_.Prepare(
      Select("WHERE n.deleted IS NULL ORDER BY n.parent_id, n.position, n.id;"));
  if (!s) return out;
  std::unordered_map<int64_t, std::vector<Node>> by_parent;
  std::vector<Node> roots;
  std::unordered_map<int64_t, Node> by_id;
  while (s->Step()) {
    Node node = ReadNode(*s);
    by_id[node.id] = node;
    if (node.parent_id == 0) roots.push_back(node);
    else by_parent[node.parent_id].push_back(std::move(node));
  }
  std::sort(roots.begin(), roots.end(),
            [](const Node& a, const Node& b) { return a.index < b.index; });

  std::function<TreeNode(const Node&, int)> build = [&](const Node& node, int depth) {
    TreeNode tree{node, {}};
    auto it = by_parent.find(node.id);
    if (node.is_folder()) {
      tree.node.child_count = it == by_parent.end() ? 0 : static_cast<int>(it->second.size());
    }
    if (it == by_parent.end() || (max_depth > 0 && depth >= max_depth)) return tree;
    for (const Node& child : it->second) {
      if (folders_only && !child.is_folder()) continue;
      tree.children.push_back(build(child, depth + 1));
    }
    return tree;
  };

  if (root_id == 0) {
    for (const Node& r : roots) out.push_back(build(r, 0));
  } else if (auto it = by_id.find(root_id); it != by_id.end() && it->second.is_folder()) {
    out.push_back(build(it->second, 0));
  }
  return out;
}

std::vector<Node> BookmarkStore::Ancestors(int64_t id) {
  std::vector<Node> out;
  std::optional<Node> node = Get(id);
  for (int guard = 0; node && node->parent_id != 0 && guard <= kMaxDepth + 1; ++guard) {
    node = Get(node->parent_id);
    if (node) out.push_back(*node);
  }
  std::reverse(out.begin(), out.end());
  return out;
}

std::vector<Node> BookmarkStore::FindByUrl(std::string_view url) {
  std::vector<Node> out;
  if (url.empty() || url.size() > kMaxUrlBytes) return out;
  auto s = db_.Prepare(
      Select("WHERE n.url = ? AND n.deleted IS NULL ORDER BY n.created DESC, n.id DESC;"));
  if (!s) return out;
  s->Bind(1, url);
  while (s->Step()) out.push_back(ReadNode(*s));
  return out;
}

std::vector<Node> BookmarkStore::Search(std::string_view query, int limit) {
  std::vector<Node> out;
  limit = std::clamp(limit, 1, 1000);
  // Split into at most 8 words.
  std::vector<std::string> words;
  size_t i = 0;
  while (i < query.size() && words.size() < 8) {
    while (i < query.size() && (query[i] == ' ' || query[i] == '\t')) ++i;
    size_t j = i;
    while (j < query.size() && query[j] != ' ' && query[j] != '\t') ++j;
    if (j > i) words.emplace_back(query.substr(i, j - i));
    i = j;
  }
  if (words.empty()) return out;
  std::string where = "WHERE n.deleted IS NULL AND n.root IS NULL";
  for (size_t w = 0; w < words.size(); ++w) {
    where += " AND (n.title LIKE ? ESCAPE '\\' OR IFNULL(n.url, '') LIKE ? ESCAPE '\\')";
  }
  // Title matches of the whole query first, then title prefix, then newest.
  where +=
      " ORDER BY (n.title LIKE ? ESCAPE '\\') DESC, (n.title LIKE ? ESCAPE '\\') DESC,"
      " n.modified DESC, n.id DESC LIMIT ?;";
  auto s = db_.Prepare(Select(where, true));
  if (!s) return out;
  int p = 1;
  for (const std::string& w : words) {
    const std::string pattern = "%" + EscapeLike(w) + "%";
    s->Bind(p++, pattern);
    s->Bind(p++, pattern);
  }
  const std::string whole = std::string(query.substr(0, 512));
  s->Bind(p++, "%" + EscapeLike(whole) + "%");
  s->Bind(p++, EscapeLike(words.front()) + "%");
  s->Bind(p++, limit);
  while (s->Step()) {
    Node node = ReadNode(*s);
    node.child_count = node.is_folder() ? s->ColumnInt(kNodeColumnCount) : 0;
    out.push_back(std::move(node));
  }
  return out;
}

std::vector<Node> BookmarkStore::RecentlyDeleted() {
  std::vector<Node> out;
  // child_count of a deleted folder: its deleted-with-it children.
  auto s = db_.Prepare(std::string("SELECT ") + kNodeColumns +
                       ", (SELECT COUNT(*) FROM nodes c WHERE c.parent_id = n.id AND "
                       "c.trash_root = 0) FROM nodes n WHERE n.trash_root = 1 "
                       "ORDER BY n.deleted DESC, n.id DESC;");
  if (!s) return out;
  while (s->Step()) {
    Node node = ReadNode(*s);
    node.child_count = node.is_folder() ? s->ColumnInt(kNodeColumnCount) : 0;
    out.push_back(std::move(node));
  }
  return out;
}

int BookmarkStore::CountLive() {
  auto s = db_.Prepare("SELECT COUNT(*) FROM nodes WHERE deleted IS NULL AND root IS NULL;");
  return s && s->Step() ? s->ColumnInt(0) : 0;
}

std::vector<std::string> BookmarkStore::Tombstones() {
  std::vector<std::string> out;
  auto s = db_.Prepare("SELECT guid FROM tombstones ORDER BY deleted, guid;");
  while (s && s->Step()) out.push_back(s->ColumnText(0));
  return out;
}

// --------------------------------------------------------------- Keywords

Status BookmarkStore::SetKeyword(int64_t id, std::string_view keyword) {
  std::optional<Node> node = Get(id);
  if (!node || node->deleted) return Status::kNotFound;
  if (node->is_folder() || node->is_root()) return Status::kInvalidArgument;
  if (keyword.empty()) {
    auto s = db_.Prepare("DELETE FROM keywords WHERE node_id = ?;");
    return s && s->Bind(1, id).Run() ? Status::kOk : Status::kStorageError;
  }
  if (!IsValidKeyword(keyword)) return Status::kInvalidArgument;
  // One bookmark per keyword, deleted bookmarks included (they may come back).
  auto taken = db_.Prepare("SELECT node_id FROM keywords WHERE keyword = ? AND node_id <> ?;");
  if (!taken) return Status::kStorageError;
  if (taken->Bind(1, keyword).Bind(2, id).Step()) return Status::kNotAllowed;
  auto s = db_.Prepare(
      "INSERT INTO keywords(node_id, keyword) VALUES (?, ?) "
      "ON CONFLICT(node_id) DO UPDATE SET keyword = excluded.keyword;");
  if (!s) return Status::kStorageError;
  if (!s->Bind(1, id).Bind(2, keyword).Run()) return Status::kStorageError;
  auto touch = db_.Prepare("UPDATE nodes SET modified = ? WHERE id = ?;");
  return touch && touch->Bind(1, clock_()).Bind(2, id).Run() ? Status::kOk
                                                             : Status::kStorageError;
}

std::string BookmarkStore::KeywordOf(int64_t id) {
  auto s = db_.Prepare("SELECT keyword FROM keywords WHERE node_id = ?;");
  if (!s || !s->Bind(1, id).Step()) return {};
  return s->ColumnText(0);
}

std::vector<KeywordEntry> BookmarkStore::Keywords() {
  std::vector<KeywordEntry> out;
  auto s = db_.Prepare(
      "SELECT k.node_id, k.keyword, n.title, IFNULL(n.url, '') FROM keywords k "
      "JOIN nodes n ON n.id = k.node_id "
      "WHERE n.deleted IS NULL AND n.type = 1 ORDER BY k.keyword;");
  while (s && s->Step()) {
    out.push_back({s->ColumnInt64(0), s->ColumnText(1), s->ColumnText(2), s->ColumnText(3)});
  }
  return out;
}

// ----------------------------------------------------------------- Helpers

std::vector<int64_t> BookmarkStore::LiveChildIds(int64_t folder_id) {
  std::vector<int64_t> ids;
  auto s = db_.Prepare(
      "SELECT id FROM nodes WHERE parent_id = ? AND deleted IS NULL ORDER BY position, id;");
  if (!s) return ids;
  s->Bind(1, folder_id);
  while (s->Step()) ids.push_back(s->ColumnInt64(0));
  return ids;
}

bool BookmarkStore::WriteOrder(const std::vector<int64_t>& ids) {
  auto s = db_.Prepare("UPDATE nodes SET position = ?1 WHERE id = ?2 AND position != ?1;");
  if (!s) return false;
  for (size_t i = 0; i < ids.size(); ++i) {
    s->Reset();
    if (!s->Bind(1, static_cast<int64_t>(i)).Bind(2, ids[i]).Run()) return false;
  }
  return true;
}

bool BookmarkStore::IsLiveFolder(int64_t id, Node* out) {
  auto s = db_.Prepare(Select("WHERE n.id = ? AND n.deleted IS NULL AND n.type = 0;"));
  if (!s || !s->Bind(1, id).Step()) return false;
  if (out) *out = ReadNode(*s);
  return true;
}

int BookmarkStore::DepthOf(int64_t id) {
  int depth = 0;
  auto s = db_.Prepare("SELECT IFNULL(parent_id, 0) FROM nodes WHERE id = ?;");
  if (!s) return kMaxDepth + 1;
  int64_t current = id;
  while (depth <= kMaxDepth + 1) {
    s->Reset();
    if (!s->Bind(1, current).Step()) break;
    const int64_t parent = s->ColumnInt64(0);
    if (parent == 0) break;
    current = parent;
    ++depth;
  }
  return depth;
}

int BookmarkStore::SubtreeFolderHeight(int64_t id) {
  auto s = db_.Prepare(
      "WITH RECURSIVE sub(id, level) AS (SELECT ?1, 0 UNION ALL "
      "SELECT n.id, sub.level + 1 FROM nodes n JOIN sub ON n.parent_id = sub.id "
      "WHERE n.deleted IS NULL AND sub.level < 200) SELECT MAX(level) FROM sub;");
  return s && s->Bind(1, id).Step() ? s->ColumnInt(0) : kMaxDepth + 1;
}

bool BookmarkStore::IsInSubtree(int64_t node_id, int64_t ancestor_id) {
  auto s = db_.Prepare("SELECT IFNULL(parent_id, 0) FROM nodes WHERE id = ?;");
  if (!s) return true;  // Fail safe: treat as a cycle.
  int64_t current = node_id;
  for (int guard = 0; guard <= kMaxDepth + 2; ++guard) {
    if (current == ancestor_id) return true;
    if (current == 0) return false;
    s->Reset();
    if (!s->Bind(1, current).Step()) return false;
    current = s->ColumnInt64(0);
  }
  return true;
}

// ------------------------------------------------------------------ Writes

Status BookmarkStore::SetSyncIdentity(int64_t id, std::string_view guid, int64_t created) {
  std::optional<Node> node = Get(id);
  if (!node) return Status::kNotFound;
  if (node->is_root()) return Status::kNotAllowed;
  if (guid.size() < 8 || guid.size() > 64) return Status::kInvalidArgument;
  if (node->guid != guid) {
    if (std::optional<Node> other = GetByGuid(guid); other && other->id != id) return Status::kNotAllowed;
  }
  auto s = db_.Prepare("UPDATE nodes SET guid = ?, created = ? WHERE id = ?;");
  if (!s) return Status::kStorageError;
  s->Bind(1, guid).Bind(2, created > 0 ? created : node->created).Bind(3, id);
  return s->Run() ? Status::kOk : Status::kStorageError;
}

Status BookmarkStore::Insert(int64_t parent_id, int index, NodeType type,
                             std::string_view title, std::string_view url,
                             int64_t* out_id) {
  if (!IsLiveFolder(parent_id)) return Status::kNotFound;
  if (DepthOf(parent_id) + 1 > kMaxDepth) return Status::kNotAllowed;
  const std::string clean = CleanTitle(title);
  if (title.size() > kMaxTitleBytes * 4) return Status::kInvalidArgument;
  if (type == NodeType::kUrl && !IsBookmarkableUrl(url)) return Status::kInvalidArgument;

  db::Transaction tx(db_);
  if (!tx.active()) return Status::kStorageError;
  std::vector<int64_t> ids = LiveChildIds(parent_id);
  const size_t pos = index < 0 || static_cast<size_t>(index) > ids.size()
                         ? ids.size()
                         : static_cast<size_t>(index);
  const int64_t now = clock_();
  auto s = db_.Prepare(
      "INSERT INTO nodes(guid, parent_id, type, position, title, url, created, modified) "
      "VALUES (?, ?, ?, ?, ?, ?, ?, ?);");
  if (!s) return Status::kStorageError;
  s->Bind(1, NewGuid())
      .Bind(2, parent_id)
      .Bind(3, static_cast<int>(type))
      .Bind(4, static_cast<int64_t>(pos))
      .Bind(5, clean);
  if (type == NodeType::kUrl) s->Bind(6, url);
  else s->BindNull(6);
  s->Bind(7, now).Bind(8, now);
  if (!s->Run()) return Status::kStorageError;
  const int64_t id = db_.LastInsertRowId();
  ids.insert(ids.begin() + static_cast<std::ptrdiff_t>(pos), id);
  if (!WriteOrder(ids) || !tx.Commit()) return Status::kStorageError;
  if (out_id) *out_id = id;
  return Status::kOk;
}

Status BookmarkStore::AddBookmark(int64_t parent_id, int index, std::string_view title,
                                  std::string_view url, int64_t* out_id) {
  return Insert(parent_id, index, NodeType::kUrl, title, url, out_id);
}

Status BookmarkStore::AddFolder(int64_t parent_id, int index, std::string_view title,
                                int64_t* out_id) {
  return Insert(parent_id, index, NodeType::kFolder, title, {}, out_id);
}

Status BookmarkStore::Update(int64_t id, const std::optional<std::string>& title,
                             const std::optional<std::string>& url) {
  std::optional<Node> node = Get(id);
  if (!node || node->deleted) return Status::kNotFound;
  if (node->is_root()) return Status::kNotAllowed;
  if (url && (node->is_folder() || !IsBookmarkableUrl(*url))) {
    return Status::kInvalidArgument;
  }
  if (title && title->size() > kMaxTitleBytes * 4) return Status::kInvalidArgument;
  if (!title && !url) return Status::kOk;
  auto s = db_.Prepare(
      "UPDATE nodes SET title = ?, url = ?, modified = ? WHERE id = ?;");
  if (!s) return Status::kStorageError;
  s->Bind(1, title ? CleanTitle(*title) : node->title);
  if (node->is_folder()) s->BindNull(2);
  else s->Bind(2, url ? std::string_view(*url) : std::string_view(node->url));
  s->Bind(3, clock_()).Bind(4, id);
  return s->Run() ? Status::kOk : Status::kStorageError;
}

Status BookmarkStore::Move(const std::vector<int64_t>& raw_ids, int64_t parent_id,
                           int index) {
  if (raw_ids.empty() || raw_ids.size() > kMaxBatch) return Status::kInvalidArgument;
  if (!IsLiveFolder(parent_id)) return Status::kNotFound;
  const std::vector<int64_t> all = Dedupe(raw_ids);
  std::unordered_set<int64_t> set(all.begin(), all.end());
  std::vector<Node> moving;
  for (int64_t id : all) {
    std::optional<Node> node = Get(id);
    if (!node || node->deleted) return Status::kNotFound;
    if (node->is_root()) return Status::kNotAllowed;
    // Skip ids that move along with a moved ancestor.
    bool nested = false;
    for (const Node& a : Ancestors(id)) nested = nested || set.count(a.id) > 0;
    if (!nested) moving.push_back(*node);
  }
  const int parent_depth = DepthOf(parent_id);
  for (const Node& node : moving) {
    if (node.is_folder()) {
      if (IsInSubtree(parent_id, node.id)) return Status::kNotAllowed;
      if (parent_depth + 1 + SubtreeFolderHeight(node.id) > kMaxDepth) {
        return Status::kNotAllowed;
      }
    } else if (parent_depth + 1 > kMaxDepth) {
      return Status::kNotAllowed;
    }
  }

  db::Transaction tx(db_);
  if (!tx.active()) return Status::kStorageError;
  std::unordered_set<int64_t> moving_ids;
  std::set<int64_t> sources;
  for (const Node& node : moving) {
    moving_ids.insert(node.id);
    if (node.parent_id != parent_id) sources.insert(node.parent_id);
  }
  for (int64_t source : sources) {
    std::vector<int64_t> ids = LiveChildIds(source);
    std::erase_if(ids, [&](int64_t id) { return moving_ids.count(id) > 0; });
    if (!WriteOrder(ids)) return Status::kStorageError;
  }
  std::vector<int64_t> dest = LiveChildIds(parent_id);
  const size_t end = index < 0 || static_cast<size_t>(index) >= dest.size()
                         ? dest.size()
                         : static_cast<size_t>(index);
  size_t insert_at = 0;
  for (size_t i = 0; i < end; ++i) {
    if (!moving_ids.count(dest[i])) ++insert_at;
  }
  std::erase_if(dest, [&](int64_t id) { return moving_ids.count(id) > 0; });
  std::vector<int64_t> block;
  for (const Node& node : moving) block.push_back(node.id);
  dest.insert(dest.begin() + static_cast<std::ptrdiff_t>(insert_at), block.begin(),
              block.end());
  auto reparent = db_.Prepare("UPDATE nodes SET parent_id = ?, modified = ? WHERE id = ?;");
  if (!reparent) return Status::kStorageError;
  const int64_t now = clock_();
  for (const Node& node : moving) {
    if (node.parent_id == parent_id) continue;
    reparent->Reset();
    if (!reparent->Bind(1, parent_id).Bind(2, now).Bind(3, node.id).Run()) {
      return Status::kStorageError;
    }
  }
  if (!WriteOrder(dest) || !tx.Commit()) return Status::kStorageError;
  return Status::kOk;
}

Status BookmarkStore::Remove(const std::vector<int64_t>& raw_ids,
                             std::vector<int64_t>* removed) {
  if (removed) removed->clear();
  if (raw_ids.empty() || raw_ids.size() > kMaxBatch) return Status::kInvalidArgument;
  const std::vector<int64_t> all = Dedupe(raw_ids);
  std::unordered_set<int64_t> set(all.begin(), all.end());
  std::vector<Node> entries;
  for (int64_t id : all) {
    std::optional<Node> node = Get(id);
    if (!node || node->deleted) return Status::kNotFound;
    if (node->is_root()) return Status::kNotAllowed;
    bool nested = false;
    for (const Node& a : Ancestors(id)) nested = nested || set.count(a.id) > 0;
    if (!nested) entries.push_back(*node);
  }

  db::Transaction tx(db_);
  if (!tx.active()) return Status::kStorageError;
  const int64_t now = clock_();
  // Mark first, compact afterwards: every entry keeps its index from before
  // this call, so restoring them in index order rebuilds the old order.
  auto mark = db_.Prepare(
      "WITH RECURSIVE sub(id) AS (SELECT ?1 UNION ALL SELECT n.id FROM nodes n "
      "JOIN sub ON n.parent_id = sub.id WHERE n.deleted IS NULL) "
      "UPDATE nodes SET deleted = ?2 WHERE id IN (SELECT id FROM sub);");
  auto root = db_.Prepare("UPDATE nodes SET trash_root = 1 WHERE id = ?;");
  if (!mark || !root) return Status::kStorageError;
  std::set<int64_t> parents;
  for (const Node& node : entries) {
    mark->Reset();
    root->Reset();
    if (!mark->Bind(1, node.id).Bind(2, now).Run() || !root->Bind(1, node.id).Run()) {
      return Status::kStorageError;
    }
    parents.insert(node.parent_id);
  }
  for (int64_t parent : parents) {
    if (!WriteOrder(LiveChildIds(parent))) return Status::kStorageError;
  }
  if (!tx.Commit()) return Status::kStorageError;
  if (removed) {
    for (const Node& node : entries) removed->push_back(node.id);
  }
  return Status::kOk;
}

Status BookmarkStore::Restore(const std::vector<int64_t>& raw_ids,
                              std::vector<RestoreResult>* restored) {
  if (restored) restored->clear();
  if (raw_ids.empty() || raw_ids.size() > kMaxBatch) return Status::kInvalidArgument;
  struct Item {
    Node node;
    int64_t target;
  };
  std::vector<Item> items;
  for (int64_t id : Dedupe(raw_ids)) {
    auto s = db_.Prepare(Select("WHERE n.id = ? AND n.trash_root = 1;"));
    if (!s || !s->Bind(1, id).Step()) return Status::kNotFound;
    Node node = ReadNode(*s);
    const int64_t target = IsLiveFolder(node.parent_id) &&
                                   DepthOf(node.parent_id) + 1 + SubtreeFolderHeight(id) <=
                                       kMaxDepth
                               ? node.parent_id
                               : kOtherBookmarksId;
    items.push_back({std::move(node), target});
  }
  // Same parent: lowest old index first, so siblings land where they were.
  std::stable_sort(items.begin(), items.end(), [](const Item& a, const Item& b) {
    return a.target != b.target ? a.target < b.target : a.node.index < b.node.index;
  });

  db::Transaction tx(db_);
  if (!tx.active()) return Status::kStorageError;
  auto unmark = db_.Prepare(
      "WITH RECURSIVE sub(id) AS (SELECT ?1 UNION ALL SELECT n.id FROM nodes n "
      "JOIN sub ON n.parent_id = sub.id WHERE n.trash_root = 0) "
      "UPDATE nodes SET deleted = NULL WHERE id IN (SELECT id FROM sub);");
  auto place = db_.Prepare(
      "UPDATE nodes SET trash_root = 0, parent_id = ?, modified = ? WHERE id = ?;");
  if (!unmark || !place) return Status::kStorageError;
  const int64_t now = clock_();
  for (const Item& item : items) {
    std::vector<int64_t> ids = LiveChildIds(item.target);
    const size_t pos = item.target == item.node.parent_id
                           ? std::min(static_cast<size_t>(std::max(item.node.index, 0)),
                                      ids.size())
                           : ids.size();
    unmark->Reset();
    place->Reset();
    if (!unmark->Bind(1, item.node.id).Run() ||
        !place->Bind(1, item.target).Bind(2, now).Bind(3, item.node.id).Run()) {
      return Status::kStorageError;
    }
    ids.insert(ids.begin() + static_cast<std::ptrdiff_t>(pos), item.node.id);
    if (!WriteOrder(ids)) return Status::kStorageError;
    if (restored) restored->push_back({item.node.id, item.target});
  }
  return tx.Commit() ? Status::kOk : Status::kStorageError;
}

bool BookmarkStore::PurgeEntry(int64_t id, int64_t now) {
  // Every node below the entry, deleted with it or earlier (nested entries).
  constexpr char kSubtree[] =
      "WITH RECURSIVE sub(id) AS (SELECT ?1 UNION ALL SELECT n.id FROM nodes n "
      "JOIN sub ON n.parent_id = sub.id) ";
  auto tomb = db_.Prepare(std::string(kSubtree) +
                          "INSERT OR REPLACE INTO tombstones(guid, deleted) "
                          "SELECT guid, ?2 FROM nodes WHERE id IN (SELECT id FROM sub);");
  auto del = db_.Prepare(std::string(kSubtree) +
                         "DELETE FROM nodes WHERE id IN (SELECT id FROM sub);");
  return tomb && del && tomb->Bind(1, id).Bind(2, now).Run() && del->Bind(1, id).Run();
}

Status BookmarkStore::Purge(const std::vector<int64_t>& raw_ids, int* purged) {
  if (purged) *purged = 0;
  if (raw_ids.empty() || raw_ids.size() > kMaxBatch) return Status::kInvalidArgument;
  const std::vector<int64_t> ids = Dedupe(raw_ids);
  for (int64_t id : ids) {
    auto s = db_.Prepare("SELECT 1 FROM nodes WHERE id = ? AND trash_root = 1;");
    if (!s || !s->Bind(1, id).Step()) return Status::kNotFound;
  }
  db::Transaction tx(db_);
  if (!tx.active()) return Status::kStorageError;
  const int64_t now = clock_();
  int count = 0;
  for (int64_t id : ids) {
    // An earlier entry's subtree may have contained this one.
    auto s = db_.Prepare("SELECT 1 FROM nodes WHERE id = ?;");
    if (!s || !s->Bind(1, id).Step()) continue;
    if (!PurgeEntry(id, now)) return Status::kStorageError;
    ++count;
  }
  if (!tx.Commit()) return Status::kStorageError;
  if (purged) *purged = count;
  return Status::kOk;
}

int BookmarkStore::PurgeExpired() {
  const int64_t now = clock_();
  std::vector<int64_t> expired;
  {
    auto s = db_.Prepare(
        "SELECT id FROM nodes WHERE trash_root = 1 AND deleted < ? ORDER BY deleted;");
    if (!s) return 0;
    s->Bind(1, now - kRecentlyDeletedRetentionMs);
    while (s->Step()) expired.push_back(s->ColumnInt64(0));
  }
  int count = 0;
  db::Transaction tx(db_);
  if (!tx.active()) return 0;
  for (int64_t id : expired) {
    auto s = db_.Prepare("SELECT 1 FROM nodes WHERE id = ?;");
    if (!s || !s->Bind(1, id).Step()) continue;
    if (!PurgeEntry(id, now)) return 0;  // Rolls back.
    ++count;
  }
  auto old = db_.Prepare("DELETE FROM tombstones WHERE deleted < ?;");
  if (!old || !old->Bind(1, now - kTombstoneRetentionMs).Run()) return 0;
  return tx.Commit() ? count : 0;
}

Status BookmarkStore::SortFolder(int64_t folder_id, SortOrder order) {
  if (!IsLiveFolder(folder_id)) return Status::kNotFound;
  std::vector<Node> children = Children(folder_id);
  auto folder_first = [](const Node& a, const Node& b) {
    return a.is_folder() != b.is_folder() ? a.is_folder() : false;
  };
  std::stable_sort(children.begin(), children.end(), [&](const Node& a, const Node& b) {
    switch (order) {
      case SortOrder::kTitle:
      case SortOrder::kUrl: {
        if (a.is_folder() != b.is_folder()) return folder_first(a, b);
        const bool by_url = order == SortOrder::kUrl && !a.is_folder();
        const std::string ka = LowerAscii(by_url ? a.url : a.title);
        const std::string kb = LowerAscii(by_url ? b.url : b.title);
        if (ka != kb) return ka < kb;
        return LowerAscii(by_url ? a.title : a.url) < LowerAscii(by_url ? b.title : b.url);
      }
      case SortOrder::kNewest: return a.created > b.created;
      case SortOrder::kOldest: return a.created < b.created;
    }
    return false;
  });
  std::vector<int64_t> ids;
  for (const Node& n : children) ids.push_back(n.id);
  db::Transaction tx(db_);
  if (!tx.active() || !WriteOrder(ids) || !tx.Commit()) return Status::kStorageError;
  return Status::kOk;
}

}  // namespace veyra::bookmarks
