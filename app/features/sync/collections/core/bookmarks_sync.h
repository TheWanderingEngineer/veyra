// The "bookmarks" collection (docs/SYNC_PROTOCOL.md 13; SYNC-041, SYNC-042, SYNC-048).
//
// State: table sync_bookmarks in bookmarks.db (migration 3 of BookmarkStore): per GUID the merged
// record as the server has it, plus what the local node looked like when sync last looked
// (title, URL, parent). Local edits are found by comparing the bookmark tree with that snapshot
// (FlushLocal), so nothing is missed while sync is stopped and nothing sync wrote itself echoes
// back. Applying downloads writes the store first and the snapshot second: an interruption in
// between re-uploads the same values, never older ones.
//
// Rules as implemented:
//  - per-field LWW (title, url, placement), deletes final (MergeBookmark). A node restored from
//    "Recently deleted" after a sync delete gets a new GUID (and syncs as a new node);
//  - a remote delete moves the local node to "Recently deleted" (with any unsynced edits);
//  - the tree is derived from the records deterministically: a node whose parent is missing or
//    deleted, or that would close a cycle (the newest placement in the cycle loses), or that would
//    nest deeper than kMaxDepth, is shown in the local folder "Recovered items"
//    (kRecoveredItemsGuid, in Other bookmarks, never uploaded itself) without changing its record,
//    so it returns once its parent arrives. Children sort by (position, GUID);
//  - local order changes get new fractional positions only for the nodes that moved (the
//    longest run of children already in order keeps its positions);
//  - roots (fixed GUIDs) are never uploaded; records for them are ignored;
//  - first sync (until CollectAll): downloaded nodes are matched to local unsynced nodes with the
//    same URL (folders: same title) in the same parent path, which take the remote GUID instead of
//    being duplicated; local nodes that matched nothing are uploaded by CollectAll;
//  - separators and URLs Veyra cannot bookmark stay in the record (not shown locally);
//  - tombstones are kept 120 days (SYNC_PROTOCOL 6). A live record for a GUID whose local node
//    is in Recently deleted and was never shown from that record (the delete's tombstone expired
//    everywhere and a device away > 120 days uploaded the node again) is shown like on the other
//    devices; the trashed node gets a new GUID;
//  - GUIDs the adapter assigns itself (restored nodes) come from NewBookmarkGuid (sync_util), which
//    SeedIdsForTesting makes reproducible;
//  - ApplyRemoteResult reports applied = false while bookmarks are unavailable (no access or no
//    database); the engine then downloads the same records again later.

#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "app/features/sync/collection_adapter.h"
#include "app/features/sync/collections/core/adapter_env.h"
#include "app/features/sync/collections/core/plain_record.h"

namespace veyra::db {
class Database;
}
namespace veyra::bookmarks {
class BookmarkSyncAccess;
}

namespace veyra::sync {

inline constexpr char kRecoveredItemsGuid[] = "00000000-0000-4000-8000-000000000004";
inline constexpr char kRecoveredItemsTitle[] = "Recovered items";

// DB-thread logic on a migrated bookmarks.db.
class BookmarkSyncCore {
 public:
  explicit BookmarkSyncCore(db::Database& db) : db_(db) {}

  // Local edits since the last look, as records to upload (also updates the sync state).
  std::vector<pb::PlainRecord> FlushLocal(const SyncStamp& stamp);

  struct ApplyResult {
    std::vector<pb::PlainRecord> upload;  // merged records that differ from the server's copy
    bool local_changed = false;           // the bookmark tree changed
  };
  ApplyResult ApplyRemote(const std::vector<pb::PlainRecord>& records, const SyncStamp& stamp);

  // Ends the first-sync phase and returns every record (tombstones within retention included).
  std::vector<pb::PlainRecord> CollectAll(const SyncStamp& stamp);

  bool initial_merge_done();

 private:
  db::Database& db_;
};

// UI-thread adapter. |find_access| returns the profile's bookmarks access (null while the
// bookmarks feature is not running).
std::unique_ptr<CollectionAdapter> CreateBookmarksAdapter(
    std::function<bookmarks::BookmarkSyncAccess*()> find_access, AdapterEnv env);

}  // namespace veyra::sync
