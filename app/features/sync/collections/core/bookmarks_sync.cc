#include "app/features/sync/collections/core/bookmarks_sync.h"

#include <algorithm>
#include <deque>
#include <map>
#include <set>
#include <unordered_map>
#include <utility>

#include "app/features/bookmarks/core/bookmark_store.h"
#include "app/features/bookmarks/core/bookmark_sync_access.h"
#include "app/features/bookmarks/core/bookmark_url.h"
#include "app/features/sync/collections/core/merge.h"
#include "app/features/sync/collections/core/sync_util.h"
#include "app/services/db/database.h"

namespace veyra::sync {
namespace {

using bookmarks::BookmarkStore;
using bookmarks::Node;
using bookmarks::Status;
using bookmarks::TreeNode;

constexpr char kInitialKey[] = "initial_merge_done";

bool IsRootGuid(std::string_view g) {
  return g == bookmarks::kBookmarksBarGuid || g == bookmarks::kOtherBookmarksGuid ||
         g == bookmarks::kMobileBookmarksGuid;
}
int64_t RootId(std::string_view g) {
  if (g == bookmarks::kBookmarksBarGuid) return bookmarks::kBookmarksBarId;
  if (g == bookmarks::kOtherBookmarksGuid) return bookmarks::kOtherBookmarksId;
  if (g == bookmarks::kMobileBookmarksGuid) return bookmarks::kMobileBookmarksId;
  return 0;
}

// ------------------------------------------------------------------ sync rows

struct Row {
  pb::PlainRecord record;
  bool deleted = false;
  int64_t updated_ms = 0;
  bool materialized = false;
  bool displaced = false;
  std::string local_title;
  std::string local_url;
  std::string local_parent;
  bool dirty = false;
};
using Rows = std::map<std::string, Row>;

Rows LoadRows(db::Database& db) {
  Rows rows;
  auto s = db.Prepare(
      "SELECT guid, record, deleted, updated_ms, materialized, displaced, local_title, local_url, "
      "local_parent FROM sync_bookmarks;");
  if (!s) return rows;
  while (s->Step()) {
    Row r;
    std::string bytes;
    if (!HexDecode(s->ColumnText(1), &bytes) || !pb::Decode(bytes, &r.record) || !r.record.bookmark) continue;
    r.deleted = s->ColumnInt(2) != 0;
    r.updated_ms = s->ColumnInt64(3);
    r.materialized = s->ColumnInt(4) != 0;
    r.displaced = s->ColumnInt(5) != 0;
    r.local_title = s->ColumnText(6);
    r.local_url = s->ColumnText(7);
    r.local_parent = s->ColumnText(8);
    rows.emplace(s->ColumnText(0), std::move(r));
  }
  return rows;
}

void SaveRows(db::Database& db, Rows& rows, const std::set<std::string>& removed) {
  db::Transaction tx(db);
  if (!tx.active()) return;
  auto put = db.Prepare(
      "INSERT OR REPLACE INTO sync_bookmarks(guid, record, deleted, updated_ms, materialized, displaced, "
      "local_title, local_url, local_parent) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?);");
  auto del = db.Prepare("DELETE FROM sync_bookmarks WHERE guid = ?;");
  if (!put || !del) return;
  for (auto& [guid, r] : rows) {
    if (!r.dirty) continue;
    put->Reset();
    put->Bind(1, guid)
        .Bind(2, HexEncode(pb::EncodeToString(r.record)))
        .Bind(3, r.deleted ? 1 : 0)
        .Bind(4, r.updated_ms)
        .Bind(5, r.materialized ? 1 : 0)
        .Bind(6, r.displaced ? 1 : 0)
        .Bind(7, r.local_title)
        .Bind(8, r.local_url)
        .Bind(9, r.local_parent);
    if (!put->Run()) return;
    r.dirty = false;
  }
  for (const std::string& guid : removed) {
    del->Reset();
    if (!del->Bind(1, guid).Run()) return;
  }
  tx.Commit();
}

std::string GetState(db::Database& db, const char* key) {
  auto s = db.Prepare("SELECT value FROM sync_state WHERE key = ?;");
  return s && s->Bind(1, key).Step() ? s->ColumnText(0) : std::string();
}
void SetState(db::Database& db, const char* key, const std::string& value) {
  auto s = db.Prepare("INSERT OR REPLACE INTO sync_state(key, value) VALUES (?, ?);");
  if (s) s->Bind(1, key).Bind(2, value).Run();
}

// ------------------------------------------------------------------ local tree

struct LocalNode {
  int64_t id = 0;
  std::string guid;
  std::string parent_guid;
  int64_t parent_id = 0;
  bool folder = false;
  std::string title;
  std::string url;
  int64_t created = 0;
};

struct LocalTree {
  std::vector<LocalNode> nodes;                                 // pre-order, roots excluded
  std::map<std::string, std::vector<std::string>> children;     // folder GUID -> child GUIDs in order
  std::map<std::string, int64_t> ids;                           // GUID -> id (roots included)
  const LocalNode* Find(const std::string& guid) const {
    auto it = index.find(guid);
    return it == index.end() ? nullptr : &nodes[it->second];
  }
  std::unordered_map<std::string, size_t> index;
};

void Walk(const std::vector<TreeNode>& list, const Node& parent, LocalTree* out) {
  std::vector<std::string>& kids = out->children[parent.guid];
  for (const TreeNode& t : list) {
    LocalNode n;
    n.id = t.node.id;
    n.guid = t.node.guid;
    n.parent_guid = parent.guid;
    n.parent_id = parent.id;
    n.folder = t.node.is_folder();
    n.title = t.node.title;
    n.url = t.node.url;
    n.created = t.node.created;
    kids.push_back(n.guid);
    out->ids[n.guid] = n.id;
    out->index[n.guid] = out->nodes.size();
    out->nodes.push_back(std::move(n));
    if (t.node.is_folder()) Walk(t.children, t.node, out);
  }
}

LocalTree ReadLocal(BookmarkStore& store) {
  LocalTree tree;
  for (const TreeNode& root : store.Tree()) {
    tree.ids[root.node.guid] = root.node.id;
    Walk(root.children, root.node, &tree);
  }
  return tree;
}

// ------------------------------------------------------------------ helpers

bool Representable(const Row& r) {
  if (r.deleted || !r.record.bookmark) return false;
  const pb::Bookmark& b = *r.record.bookmark;
  if (b.kind == pb::Bookmark::kFolder) return true;
  if (b.kind == pb::Bookmark::kUrl) return b.url && bookmarks::IsBookmarkableUrl(b.url->value);
  return false;
}
bool IsFolderRow(const Row& r) {
  return !r.deleted && r.record.bookmark && r.record.bookmark->kind == pb::Bookmark::kFolder;
}
std::string PlacementParent(const pb::PlainRecord& r) {
  return r.bookmark && r.bookmark->placement ? r.bookmark->placement->parent_guid : std::string();
}
std::string PlacementPosition(const pb::PlainRecord& r) {
  return r.bookmark && r.bookmark->placement ? r.bookmark->placement->position : std::string();
}

void Stamp(pb::PlainRecord* r, const SyncStamp& st) {
  r->schema = kRecordSchema;
  r->hlc = st.hlc;
  r->device_id = st.device_id;
}

// Indices of a longest strictly increasing subsequence of |keys| (entries without a key never
// belong to it).
std::vector<bool> LongestIncreasing(const std::vector<std::optional<std::string>>& keys) {
  const size_t n = keys.size();
  std::vector<size_t> tails;  // indices into keys
  std::vector<long> prev(n, -1);
  for (size_t i = 0; i < n; ++i) {
    if (!keys[i]) continue;
    auto it = std::lower_bound(tails.begin(), tails.end(), i,
                               [&](size_t t, size_t idx) { return *keys[t] < *keys[idx]; });
    if (it != tails.begin()) prev[i] = static_cast<long>(*(it - 1));
    if (it == tails.end()) tails.push_back(i);
    else *it = i;
  }
  std::vector<bool> keep(n, false);
  long cur = tails.empty() ? -1 : static_cast<long>(tails.back());
  while (cur >= 0) {
    keep[static_cast<size_t>(cur)] = true;
    cur = prev[static_cast<size_t>(cur)];
  }
  return keep;
}

}  // namespace

// ------------------------------------------------------------------ core

bool BookmarkSyncCore::initial_merge_done() { return GetState(db_, kInitialKey) == "1"; }

std::vector<pb::PlainRecord> BookmarkSyncCore::FlushLocal(const SyncStamp& st) {
  // The sync stamp's time, not the system clock: the same moment for every write of this pass
  // (and simulated time in the deterministic simulation, SYNC-049).
  BookmarkStore store(db_, [now = st.now_ms] { return now; });
  Rows rows = LoadRows(db_);
  const bool initial = initial_merge_done();
  LocalTree local = ReadLocal(store);

  // Nodes restored locally after a sync delete come back under a new GUID.
  bool rekeyed = false;
  for (const LocalNode& n : local.nodes) {
    auto it = rows.find(n.guid);
    if (it != rows.end() && it->second.deleted) {
      rekeyed = store.SetSyncIdentity(n.id, NewBookmarkGuid(), 0) == Status::kOk || rekeyed;
    }
  }
  if (rekeyed) local = ReadLocal(store);

  std::set<std::string> changed;
  std::set<std::string> needs_position;
  std::set<std::string> seen;
  for (const LocalNode& n : local.nodes) {
    if (n.guid == kRecoveredItemsGuid) continue;
    seen.insert(n.guid);
    auto it = rows.find(n.guid);
    if (it == rows.end()) {
      if (!initial) continue;  // Waits for the first full sync (dedupe, SYNC-042).
      Row r;
      pb::Bookmark& b = r.record.bookmark.emplace();
      b.guid = n.guid;
      b.kind = n.folder ? pb::Bookmark::kFolder : pb::Bookmark::kUrl;
      b.title = Lww(n.title, st.hlc, st.device_id);
      if (!n.folder) b.url = Lww(n.url, st.hlc, st.device_id);
      b.date_added_ms = n.created;
      r.materialized = true;
      r.local_title = n.title;
      r.local_url = n.url;
      r.local_parent = n.parent_guid;
      r.updated_ms = st.now_ms;
      r.dirty = true;
      rows.emplace(n.guid, std::move(r));
      changed.insert(n.guid);
      needs_position.insert(n.guid);
      continue;
    }
    Row& r = it->second;
    pb::Bookmark& b = *r.record.bookmark;
    if (n.title != r.local_title) {
      b.title = Lww(n.title, st.hlc, st.device_id);
      changed.insert(n.guid);
    }
    if (!n.folder && n.url != r.local_url) {
      b.url = Lww(n.url, st.hlc, st.device_id);
      changed.insert(n.guid);
    }
    if (r.displaced) {
      if (n.parent_guid != kRecoveredItemsGuid) {  // The user moved it out of Recovered items.
        r.displaced = false;
        needs_position.insert(n.guid);
      }
    } else if (n.parent_guid != r.local_parent) {
      needs_position.insert(n.guid);
    }
    if (!r.materialized || r.local_title != n.title || r.local_url != n.url || r.local_parent != n.parent_guid) {
      r.materialized = true;
      r.local_title = n.title;
      r.local_url = n.url;
      r.local_parent = n.parent_guid;
      r.dirty = true;
    }
  }

  // Synced nodes that are gone locally (Recently deleted, purged): tombstones.
  for (auto& [guid, r] : rows) {
    if (r.deleted || !r.materialized || seen.count(guid)) continue;
    r.record = MergeBookmark(r.record, BookmarkTombstone(guid, st.hlc, st.device_id));
    r.deleted = true;
    r.materialized = false;
    r.displaced = false;
    r.updated_ms = st.now_ms;
    r.dirty = true;
    changed.insert(guid);
  }

  // Positions: per folder, children that left the order (or are new / moved here) get new
  // fractional positions between their neighbours; the longest ordered run keeps its own.
  for (const auto& [folder, kids] : local.children) {
    std::vector<std::string> list;
    for (const std::string& g : kids) {
      auto it = rows.find(g);
      if (it == rows.end() || it->second.deleted || it->second.displaced) continue;
      if (!needs_position.count(g) && PlacementParent(it->second.record) != folder) continue;
      list.push_back(g);
    }
    if (list.empty()) continue;
    std::vector<std::optional<std::string>> keys;
    for (const std::string& g : list) {
      const std::string pos = PlacementPosition(rows[g].record);
      if (!needs_position.count(g) && IsValidPosition(pos)) keys.emplace_back(pos);
      else keys.emplace_back(std::nullopt);
    }
    const std::vector<bool> keep = LongestIncreasing(keys);
    std::string prev;
    for (size_t i = 0; i < list.size(); ++i) {
      if (keep[i]) {
        prev = *keys[i];
        continue;
      }
      std::string next;
      for (size_t k = i + 1; k < list.size(); ++k) {
        if (keep[k]) {
          next = *keys[k];
          break;
        }
      }
      const std::string pos = PositionBetween(prev, next);
      Row& r = rows[list[i]];
      pb::Placement& p = r.record.bookmark->placement.emplace();
      p.parent_guid = folder;
      p.position = pos;
      p.hlc = st.hlc;
      p.device_id = st.device_id;
      r.dirty = true;
      changed.insert(list[i]);
      prev = pos;
    }
  }

  // Tombstone retention.
  std::set<std::string> removed;
  for (auto it = rows.begin(); it != rows.end();) {
    if (it->second.deleted && !changed.count(it->first) && it->second.updated_ms > 0 &&
        it->second.updated_ms < st.now_ms - kTombstoneRetentionMs) {
      removed.insert(it->first);
      it = rows.erase(it);
    } else {
      ++it;
    }
  }

  std::vector<pb::PlainRecord> out;
  for (const std::string& g : changed) {
    Row& r = rows[g];
    Stamp(&r.record, st);
    r.updated_ms = st.now_ms;
    r.dirty = true;
    out.push_back(r.record);
  }
  SaveRows(db_, rows, removed);
  return out;
}

namespace {

// First sync: local unsynced nodes that match a downloaded one (same kind, same URL or folder
// title, same parent path) take its GUID.
void Dedupe(BookmarkStore& store, const Rows& rows, const std::vector<pb::PlainRecord>& records) {
  LocalTree local = ReadLocal(store);
  std::vector<const pb::PlainRecord*> pending;
  for (const pb::PlainRecord& r : records) {
    if (r.deleted || !r.bookmark || r.bookmark->guid.empty() || rows.count(r.bookmark->guid)) continue;
    if (IsRootGuid(r.bookmark->guid) || r.bookmark->guid == kRecoveredItemsGuid) continue;
    if (local.ids.count(r.bookmark->guid) || !r.bookmark->placement) continue;
    pending.push_back(&r);
  }
  std::set<int64_t> claimed;
  bool progress = true;
  while (progress && !pending.empty()) {
    progress = false;
    for (auto it = pending.begin(); it != pending.end();) {
      const pb::Bookmark& b = *(*it)->bookmark;
      const std::string& parent = b.placement->parent_guid;
      auto pid = local.ids.find(parent);
      if (pid == local.ids.end()) {
        ++it;
        continue;
      }
      const bool folder = b.kind == pb::Bookmark::kFolder;
      const LocalNode* match = nullptr;
      for (const std::string& g : local.children[parent]) {
        const LocalNode* n = local.Find(g);
        if (!n || rows.count(n->guid) || claimed.count(n->id) || n->guid == kRecoveredItemsGuid) continue;
        if (n->folder != folder) continue;
        if (folder ? (b.title && n->title == b.title->value) : (b.url && n->url == b.url->value)) {
          match = n;
          break;
        }
      }
      if (match && store.SetSyncIdentity(match->id, b.guid, 0) == Status::kOk) {
        claimed.insert(match->id);
        // Its children now hang below the remote GUID.
        local.ids[b.guid] = match->id;
        local.children[b.guid] = local.children[match->guid];
        it = pending.erase(it);
        progress = true;
      } else {
        ++it;
      }
    }
  }
}

struct Plan {
  std::map<std::string, std::string> parent;  // effective parent GUID of every representable record
  std::set<std::string> displaced;
};

Plan MakePlan(const Rows& rows) {
  Plan plan;
  for (const auto& [g, r] : rows) {
    if (!Representable(r) || IsRootGuid(g) || g == kRecoveredItemsGuid) continue;
    const std::string p = PlacementParent(r.record);
    const bool ok = IsRootGuid(p) || p == kRecoveredItemsGuid ||
                    (rows.count(p) && Representable(rows.at(p)) && IsFolderRow(rows.at(p)) && p != g);
    plan.parent[g] = ok ? p : kRecoveredItemsGuid;
    if (!ok) plan.displaced.insert(g);
  }
  // Cycles: the node with the newest placement in a cycle goes to Recovered items.
  std::set<std::string> grounded;
  for (const auto& entry : plan.parent) {
    while (true) {
      std::vector<std::string> path;
      std::set<std::string> on_path;
      std::string cur = entry.first;
      bool cycle = false;
      while (plan.parent.count(cur) && !grounded.count(cur)) {
        if (on_path.count(cur)) {
          cycle = true;
          break;
        }
        on_path.insert(cur);
        path.push_back(cur);
        cur = plan.parent[cur];
      }
      if (!cycle) {
        grounded.insert(path.begin(), path.end());
        break;
      }
      auto first = std::find(path.begin(), path.end(), cur);
      std::string loser;
      for (auto it = first; it != path.end(); ++it) {
        const pb::Placement& p = *rows.at(*it).record.bookmark->placement;
        if (loser.empty()) {
          loser = *it;
          continue;
        }
        const pb::Placement& lp = *rows.at(loser).record.bookmark->placement;
        const int c = CompareStamp(p.hlc, p.device_id, lp.hlc, lp.device_id);
        if (c > 0 || (c == 0 && *it > loser)) loser = *it;
      }
      plan.parent[loser] = kRecoveredItemsGuid;
      plan.displaced.insert(loser);
    }
  }
  // Depth: Recovered items is at depth 2 (Other bookmarks / Recovered items / node = 2).
  for (size_t round = 0; round <= plan.parent.size(); ++round) {
    std::map<std::string, int> depth;
    std::function<int(const std::string&)> depth_of = [&](const std::string& g) -> int {
      if (IsRootGuid(g)) return 0;
      if (g == kRecoveredItemsGuid) return 1;
      auto d = depth.find(g);
      if (d != depth.end()) return d->second;
      auto p = plan.parent.find(g);
      const int v = p == plan.parent.end() ? 1 : depth_of(p->second) + 1;
      depth[g] = v;
      return v;
    };
    std::string too_deep;
    for (const auto& entry : plan.parent) {
      if (depth_of(entry.first) == bookmarks::kMaxDepth + 1 && too_deep.empty()) too_deep = entry.first;
    }
    if (too_deep.empty()) break;
    plan.parent[too_deep] = kRecoveredItemsGuid;
    plan.displaced.insert(too_deep);
  }
  return plan;
}

int64_t EnsureRecoveredFolder(BookmarkStore& store) {
  std::optional<Node> node = store.GetByGuid(kRecoveredItemsGuid);
  if (node && !node->deleted) return node->id;
  if (node) store.SetSyncIdentity(node->id, NewBookmarkGuid(), 0);  // Frees the GUID.
  int64_t id = 0;
  if (store.AddFolder(bookmarks::kOtherBookmarksId, -1, kRecoveredItemsTitle, &id) != Status::kOk) return 0;
  if (store.SetSyncIdentity(id, kRecoveredItemsGuid, 0) != Status::kOk) return 0;
  return id;
}

bool SameOrder(const std::vector<Node>& children, const std::vector<int64_t>& wanted) {
  if (children.size() != wanted.size()) return false;
  for (size_t i = 0; i < wanted.size(); ++i) {
    if (children[i].id != wanted[i]) return false;
  }
  return true;
}

// Makes the bookmark tree match |rows| (see the header). Returns true if anything changed.
bool Reconcile(db::Database& db, BookmarkStore& store, Rows& rows) {
  bool changed = false;
  const Plan plan = MakePlan(rows);
  std::map<std::string, std::vector<std::string>> kids;
  for (const auto& [g, p] : plan.parent) kids[p].push_back(g);
  int64_t recovered_id = 0;
  if (kids.count(kRecoveredItemsGuid)) {
    std::optional<Node> existing = store.GetByGuid(kRecoveredItemsGuid);
    recovered_id = EnsureRecoveredFolder(store);
    changed = changed || !existing || existing->deleted;
  }

  // Create, update and move, parents first.
  std::map<std::string, int64_t> ids;
  for (const char* g : {bookmarks::kBookmarksBarGuid, bookmarks::kOtherBookmarksGuid, bookmarks::kMobileBookmarksGuid}) {
    ids[g] = RootId(g);
  }
  if (recovered_id) ids[kRecoveredItemsGuid] = recovered_id;
  std::deque<std::string> queue = {bookmarks::kBookmarksBarGuid, bookmarks::kOtherBookmarksGuid,
                                   bookmarks::kMobileBookmarksGuid, kRecoveredItemsGuid};
  while (!queue.empty()) {
    const std::string folder = queue.front();
    queue.pop_front();
    auto list = kids.find(folder);
    if (list == kids.end()) continue;
    auto fid = ids.find(folder);
    if (fid == ids.end() || fid->second == 0) continue;
    for (const std::string& g : list->second) {
      Row& r = rows[g];
      const pb::Bookmark& b = *r.record.bookmark;
      const bool folder_kind = b.kind == pb::Bookmark::kFolder;
      const std::string title = b.title ? b.title->value : std::string();
      std::optional<Node> node = store.GetByGuid(g);
      if (node && node->deleted && !r.materialized) {
        // A live record this device never showed, while a node with its GUID is in Recently
        // deleted: not an unsynced delete (FlushLocal ran first and would have recorded that), but
        // a delete whose tombstone expired everywhere and a device that still had the node brought
        // it back (offline > 120 days). Show it like the others do; the trashed copy gets a new GUID.
        if (store.SetSyncIdentity(node->id, NewBookmarkGuid(), 0) == Status::kOk) node.reset();
      }
      if (!node) {
        int64_t id = 0;
        const Status s = folder_kind ? store.AddFolder(fid->second, -1, title, &id)
                                     : store.AddBookmark(fid->second, -1, title, b.url->value, &id);
        if (s != Status::kOk || store.SetSyncIdentity(id, g, b.date_added_ms) != Status::kOk) continue;
        ids[g] = id;
        changed = true;
      } else if (node->deleted || node->is_folder() != folder_kind) {
        continue;  // In Recently deleted (an unsynced delete) or of another kind: left alone.
      } else {
        ids[g] = node->id;
        std::optional<std::string> new_title;
        std::optional<std::string> new_url;
        if (node->title != bookmarks::CleanTitle(title)) new_title = title;
        if (!folder_kind && node->url != b.url->value) new_url = b.url->value;
        if ((new_title || new_url) && store.Update(node->id, new_title, new_url) == Status::kOk) changed = true;
        if (node->parent_id != fid->second && store.Move({node->id}, fid->second, -1) == Status::kOk) changed = true;
      }
      if (folder_kind) queue.push_back(g);
    }
  }

  // Deletes (after the moves, so children that moved away are not taken along).
  for (const auto& [g, r] : rows) {
    if (IsRootGuid(g) || g == kRecoveredItemsGuid) continue;
    if (!r.deleted && Representable(r)) continue;
    std::optional<Node> node = store.GetByGuid(g);
    if (!node || node->deleted || node->is_root()) continue;
    if (!r.deleted && !r.materialized) continue;  // Never shown here (e.g. a separator).
    if (store.Remove({node->id}) == Status::kOk) changed = true;
  }

  // Order of children: by (position, GUID); other local children after them.
  for (const auto& [folder, list] : kids) {
    auto fid = ids.find(folder);
    if (fid == ids.end() || fid->second == 0) continue;
    std::vector<std::pair<std::pair<std::string, std::string>, int64_t>> synced;
    std::vector<Node> current = store.Children(fid->second);
    std::set<std::string> planned(list.begin(), list.end());
    std::vector<int64_t> wanted;
    for (const Node& c : current) {
      if (planned.count(c.guid)) synced.push_back({{PlacementPosition(rows[c.guid].record), c.guid}, c.id});
    }
    std::sort(synced.begin(), synced.end());
    for (const auto& s : synced) wanted.push_back(s.second);
    for (const Node& c : current) {
      if (!planned.count(c.guid)) wanted.push_back(c.id);
    }
    if (!SameOrder(current, wanted) && wanted.size() <= bookmarks::kMaxBatch &&
        store.Move(wanted, fid->second, 0) == Status::kOk) {
      changed = true;
    }
  }

  // An empty Recovered items folder that nothing needs any more goes away (for good: it is
  // local and never synced).
  if (!kids.count(kRecoveredItemsGuid)) {
    std::optional<Node> rec = store.GetByGuid(kRecoveredItemsGuid);
    bool empty = false;
    if (rec && !rec->deleted) {
      auto any_child = db.Prepare("SELECT 1 FROM nodes WHERE parent_id = ? LIMIT 1;");  // deleted ones too
      empty = any_child && !any_child->Bind(1, rec->id).Step() && any_child->ok();
    }
    if (empty) {
      std::vector<int64_t> removed;
      if (store.Remove({rec->id}, &removed) == Status::kOk) {
        store.Purge(removed);
        changed = true;
      }
    }
  }

  // Snapshot of what the local nodes look like now.
  LocalTree local = ReadLocal(store);
  for (auto& [g, r] : rows) {
    const LocalNode* n = local.Find(g);
    if (!n || r.deleted) {
      if (r.materialized || r.displaced) {
        r.materialized = false;
        r.displaced = false;
        r.dirty = true;
      }
      continue;
    }
    const bool displaced = n->parent_guid == kRecoveredItemsGuid && PlacementParent(r.record) != kRecoveredItemsGuid;
    if (!r.materialized || r.displaced != displaced || r.local_title != n->title || r.local_url != n->url ||
        r.local_parent != n->parent_guid) {
      r.materialized = true;
      r.displaced = displaced;
      r.local_title = n->title;
      r.local_url = n->url;
      r.local_parent = n->parent_guid;
      r.dirty = true;
    }
  }
  return changed;
}

}  // namespace

BookmarkSyncCore::ApplyResult BookmarkSyncCore::ApplyRemote(const std::vector<pb::PlainRecord>& records,
                                                            const SyncStamp& st) {
  ApplyResult result;
  std::map<std::string, pb::PlainRecord> upload;
  for (pb::PlainRecord& r : FlushLocal(st)) upload[r.bookmark->guid] = std::move(r);
  BookmarkStore store(db_, [now = st.now_ms] { return now; });
  Rows rows = LoadRows(db_);
  if (!initial_merge_done()) Dedupe(store, rows, records);
  bool any = false;
  for (const pb::PlainRecord& in : records) {
    if (!in.bookmark || in.bookmark->guid.empty()) continue;
    const std::string g = in.bookmark->guid;
    if (IsRootGuid(g) || g == kRecoveredItemsGuid) continue;
    const pb::PlainRecord remote = MergeBookmark(in, in);  // canonical form
    auto it = rows.find(g);
    pb::PlainRecord merged = it == rows.end() ? remote : MergeBookmark(it->second.record, remote);
    Row& row = rows[g];
    if (it == rows.end() || pb::EncodeToString(row.record) != pb::EncodeToString(merged)) {
      row.record = merged;
      row.deleted = merged.deleted;
      row.updated_ms = st.now_ms;
      row.dirty = true;
    }
    if (pb::EncodeToString(merged) != pb::EncodeToString(remote)) {
      upload[g] = merged;
    } else {
      upload.erase(g);
    }
    any = true;
  }
  if (any) result.local_changed = Reconcile(db_, store, rows);
  SaveRows(db_, rows, {});
  for (auto& [g, r] : upload) result.upload.push_back(std::move(r));
  return result;
}

std::vector<pb::PlainRecord> BookmarkSyncCore::CollectAll(const SyncStamp& st) {
  SetState(db_, kInitialKey, "1");
  FlushLocal(st);
  std::vector<pb::PlainRecord> out;
  for (auto& [g, r] : LoadRows(db_)) {
    if (r.deleted && r.updated_ms < st.now_ms - kTombstoneRetentionMs) continue;
    out.push_back(std::move(r.record));
  }
  return out;
}

// ------------------------------------------------------------------ adapter

namespace {

class BookmarksAdapter final : public CollectionAdapter {
 public:
  BookmarksAdapter(std::function<bookmarks::BookmarkSyncAccess*()> find_access, AdapterEnv env)
      : find_access_(std::move(find_access)), env_(std::move(env)) {}
  ~BookmarksAdapter() override {
    *alive_ = false;
    Stop();
  }

  std::string type() const override { return "bookmarks"; }

  void Start(SyncClock* clock, std::function<void(OutgoingRecord)> sink) override {
    clock_ = clock;
    sink_ = std::move(sink);
    started_ = true;
    ScheduleFlush();
  }

  void Stop() override {
    started_ = false;
    sink_ = nullptr;
    if (observed_ && Access() == observed_) observed_->SetLocalChangeObserver(nullptr);
    observed_ = nullptr;
  }

  // Not applied (the engine retries later) while bookmarks are unavailable (no access, no database).
  void ApplyRemoteResult(std::vector<IncomingRecord> records, std::function<void(ApplyResult)> done) override {
    std::vector<pb::PlainRecord> decoded = DecodeIncoming(records, clock_);
    bookmarks::BookmarkSyncAccess* access = Access();
    if (!access) {
      done(ApplyResult{{}, false});
      return;
    }
    const SyncStamp st = MakeStamp(clock_, env_);
    auto alive = alive_;
    auto post_ui = env_.post_ui;
    access->PostDb([this, alive, post_ui, st, decoded = std::move(decoded), done = std::move(done)](db::Database* db) {
      auto result = std::make_shared<BookmarkSyncCore::ApplyResult>();
      if (db) *result = BookmarkSyncCore(*db).ApplyRemote(decoded, st);
      const bool applied = db != nullptr;
      post_ui([this, alive, result, applied, done] {
        if (*alive && result->local_changed) {
          if (bookmarks::BookmarkSyncAccess* a = Access()) a->ChangedFromSync();
        }
        ApplyResult out;
        out.applied = applied;
        for (const pb::PlainRecord& r : result->upload) out.upload.push_back(MakeOutgoing(r.bookmark->guid, r));
        done(std::move(out));
      });
    });
  }

  OutgoingRecord MergeConflict(const OutgoingRecord& local, const IncomingRecord& server) override {
    pb::PlainRecord l, s;
    if (!pb::Decode(local.plain_record, &l) || !l.bookmark) return local;
    if (!pb::Decode(server.plain_record, &s) || !s.bookmark) return local;
    if (server.server_deleted) s.deleted = true;
    return MakeOutgoing(local.natural_id, MergeBookmark(l, s));
  }

  void CollectAll(std::function<void(std::vector<OutgoingRecord>)> done) override {
    bookmarks::BookmarkSyncAccess* access = Access();
    if (!access) {
      done({});
      return;
    }
    const SyncStamp st = MakeStamp(clock_, env_);
    auto post_ui = env_.post_ui;
    access->PostDb([post_ui, st, done = std::move(done)](db::Database* db) {
      auto records = std::make_shared<std::vector<pb::PlainRecord>>();
      if (db) *records = BookmarkSyncCore(*db).CollectAll(st);
      post_ui([records, done] {
        std::vector<OutgoingRecord> out;
        for (const pb::PlainRecord& r : *records) out.push_back(MakeOutgoing(r.bookmark->guid, r));
        done(std::move(out));
      });
    });
  }

 private:
  // The access, with this adapter's observer installed while started.
  bookmarks::BookmarkSyncAccess* Access() {
    bookmarks::BookmarkSyncAccess* access = find_access_ ? find_access_() : nullptr;
    if (started_ && access && access != observed_) {
      observed_ = access;
      auto alive = alive_;
      access->SetLocalChangeObserver([this, alive] {
        if (*alive) ScheduleFlush();
      });
    }
    return access;
  }

  void ScheduleFlush() {
    if (!started_) return;
    if (flush_pending_) {
      rerun_ = true;
      return;
    }
    bookmarks::BookmarkSyncAccess* access = Access();
    if (!access) return;
    flush_pending_ = true;
    rerun_ = false;
    const SyncStamp st = MakeStamp(clock_, env_);
    auto alive = alive_;
    auto post_ui = env_.post_ui;
    access->PostDb([this, alive, post_ui, st](db::Database* db) {
      auto out = std::make_shared<std::vector<pb::PlainRecord>>();
      if (db) *out = BookmarkSyncCore(*db).FlushLocal(st);
      post_ui([this, alive, out] {
        if (!*alive) return;
        flush_pending_ = false;
        if (started_ && sink_) {
          for (const pb::PlainRecord& r : *out) sink_(MakeOutgoing(r.bookmark->guid, r));
        }
        if (rerun_) ScheduleFlush();
      });
    });
  }

  std::function<bookmarks::BookmarkSyncAccess*()> find_access_;
  AdapterEnv env_;
  SyncClock* clock_ = nullptr;
  std::function<void(OutgoingRecord)> sink_;
  bool started_ = false;
  bool flush_pending_ = false;
  bool rerun_ = false;
  bookmarks::BookmarkSyncAccess* observed_ = nullptr;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

}  // namespace

std::unique_ptr<CollectionAdapter> CreateBookmarksAdapter(std::function<bookmarks::BookmarkSyncAccess*()> find_access,
                                                          AdapterEnv env) {
  return std::make_unique<BookmarksAdapter>(std::move(find_access), std::move(env));
}

}  // namespace veyra::sync
