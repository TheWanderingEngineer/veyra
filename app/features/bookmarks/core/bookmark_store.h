// Bookmark storage: a tree of folders and bookmarks in one SQLite database
// (CEF-free; unit tested in tests/unit/bookmarks_store_test.cc).
//
// Model
//  - Three fixed root folders that can never be edited, moved or deleted:
//    "Bookmarks bar" (id 1), "Other bookmarks" (id 2, default target) and
//    "Mobile bookmarks" (id 3, filled by sync later). Their GUIDs are the
//    same on every device so sync can match them.
//  - Every node has a stable random GUID (BMK-005, SYNC-042), created and
//    modified times (ms since the Unix epoch) and a position: the live
//    children of a folder are numbered 0..n-1 without gaps.
//  - Delete moves a node (with its subtree) to "Recently deleted" (BMK-005):
//    the node keeps its parent and index so Restore can put it back, and
//    every node of the subtree is marked deleted (so lookups and search skip
//    them). Entries older than 30 days are purged; purged GUIDs are kept as
//    tombstones for sync (SYNC-048, 90 days).
//
// Threading: not thread-safe. Use on the thread that owns the Database (the
// feature's DbWorker). Construction is cheap; the store keeps no cache.
// Covers: BMK-001, BMK-002, BMK-003 (storage), BMK-005, ARC-020

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/services/db/database.h"

namespace veyra::bookmarks {

inline constexpr int64_t kBookmarksBarId = 1;
inline constexpr int64_t kOtherBookmarksId = 2;
inline constexpr int64_t kMobileBookmarksId = 3;

inline constexpr char kBookmarksBarGuid[] = "00000000-0000-4000-8000-000000000001";
inline constexpr char kOtherBookmarksGuid[] = "00000000-0000-4000-8000-000000000002";
inline constexpr char kMobileBookmarksGuid[] = "00000000-0000-4000-8000-000000000003";

inline constexpr int64_t kDayMs = 24LL * 60 * 60 * 1000;
inline constexpr int64_t kRecentlyDeletedRetentionMs = 30 * kDayMs;
inline constexpr int64_t kTombstoneRetentionMs = 90 * kDayMs;
// Upper bound for one multi-item request (remove/move/restore).
inline constexpr size_t kMaxBatch = 1000;
inline constexpr int kMaxDepth = 64;  // Folder nesting limit.

enum class NodeType { kFolder = 0, kUrl = 1 };

struct Node {
  int64_t id = 0;
  std::string guid;
  int64_t parent_id = 0;  // 0 for the roots.
  NodeType type = NodeType::kUrl;
  int index = 0;          // Position among the parent's live children
                          // (for a deleted entry: its index before delete).
  std::string title;
  std::string url;        // Empty for folders.
  int64_t created = 0;
  int64_t modified = 0;
  int64_t deleted = 0;    // 0 if live, else when it was deleted.
  std::string root;       // "bar", "other", "mobile" for the roots, else "".
  int child_count = 0;    // Live children (folders only; filled by listings).

  bool is_folder() const { return type == NodeType::kFolder; }
  bool is_root() const { return !root.empty(); }
};

struct TreeNode {
  Node node;
  std::vector<TreeNode> children;
};

enum class Status {
  kOk,
  kNotFound,         // No such (live) node.
  kInvalidArgument,  // Bad URL/title, not a folder, index out of range, ...
  kNotAllowed,       // Roots, moves into own subtree, too deep.
  kStorageError,
};
const char* StatusName(Status status);

enum class SortOrder {
  kTitle,    // Folders first, then case-insensitive title, then URL.
  kUrl,      // Folders first (by title), then URL.
  kNewest,   // Most recently created first.
  kOldest,
};

// A bookmark's address-bar keyword (OMN-006): "news" opens the bookmark; a
// bookmark whose URL contains "%s" searches ("mdn flexbox").
struct KeywordEntry {
  int64_t id = 0;
  std::string keyword;
  std::string title;
  std::string url;
};

// Where a restored entry went (its parent may have been deleted meanwhile).
struct RestoreResult {
  int64_t id = 0;
  int64_t parent_id = 0;
};

class BookmarkStore {
 public:
  using Clock = std::function<int64_t()>;  // ms since the Unix epoch.

  // Schema migrations (pass to db::DbWorker / Database::Migrate).
  static const std::vector<db::Migration>& Migrations();
  static int64_t SystemNowMs();

  explicit BookmarkStore(db::Database& db, Clock clock = &SystemNowMs);

  // --- Reads (live nodes only unless noted) ---------------------------------
  std::optional<Node> Get(int64_t id);  // Live or deleted.
  std::optional<Node> GetByGuid(std::string_view guid);
  // Live children of a live folder, in order (empty if not a live folder).
  std::vector<Node> Children(int64_t folder_id);
  // The three roots (or the subtree of |root_id|), live nodes only.
  // |folders_only| leaves bookmarks out (folder pickers); child_count still
  // counts every live child. |max_depth| 0 = unlimited (1 = only the node's
  // children).
  std::vector<TreeNode> Tree(int64_t root_id = 0, bool folders_only = false,
                             int max_depth = 0);
  // Ancestors of |id| from the root down, excluding |id| (breadcrumbs).
  std::vector<Node> Ancestors(int64_t id);
  // Live bookmarks with exactly this URL (BMK-001 star).
  std::vector<Node> FindByUrl(std::string_view url);
  // Live bookmarks and folders whose title or URL contains every word of
  // |query| (ASCII case-insensitive), best matches first. |limit| 1..1000.
  std::vector<Node> Search(std::string_view query, int limit);
  // Top-level "Recently deleted" entries, newest first.
  std::vector<Node> RecentlyDeleted();
  int CountLive();

  // --- Writes ---------------------------------------------------------------
  // |index| < 0 or > child count appends. |url| must pass IsBookmarkableUrl;
  // |title| is cleaned (CleanTitle). Returns the new id.
  Status AddBookmark(int64_t parent_id, int index, std::string_view title,
                     std::string_view url, int64_t* out_id = nullptr);
  Status AddFolder(int64_t parent_id, int index, std::string_view title,
                   int64_t* out_id = nullptr);
  // Changes the title and/or URL (URL only for bookmarks). Roots: never.
  Status Update(int64_t id, const std::optional<std::string>& title,
                const std::optional<std::string>& url);
  // Moves |ids| (kept in the given order, as one block) into |parent_id| so
  // the block starts where the child currently at |index| is (before the
  // move); |index| < 0 or >= child count appends. Ids inside the subtree of
  // another moved id move with it. Fails (nothing changes) for roots, for
  // moves into a moved folder's own subtree or beyond kMaxDepth.
  Status Move(const std::vector<int64_t>& ids, int64_t parent_id, int index);
  // Moves |ids| to Recently deleted (ids inside another id's subtree are
  // skipped). Unknown or already deleted ids fail the whole call. |removed|
  // receives the ids that became Recently deleted entries (for undo).
  Status Remove(const std::vector<int64_t>& ids,
                std::vector<int64_t>* removed = nullptr);
  // Puts Recently deleted entries back at their old parent and index (or at
  // the end of "Other bookmarks" if the parent is gone or deleted).
  Status Restore(const std::vector<int64_t>& ids,
                 std::vector<RestoreResult>* restored = nullptr);
  // Permanently deletes Recently deleted entries (and their subtrees).
  Status Purge(const std::vector<int64_t>& ids, int* purged = nullptr);
  // Purges entries deleted before now - kRecentlyDeletedRetentionMs and
  // tombstones older than kTombstoneRetentionMs. Returns entries purged.
  int PurgeExpired();
  // Reorders the live children of a folder.
  Status SortFolder(int64_t folder_id, SortOrder order);

  // Sync (app/features/sync/collections): gives a node (live or deleted, not a root) another
  // GUID and, if |created| > 0, its creation time. kNotAllowed if another node has |guid|.
  Status SetSyncIdentity(int64_t id, std::string_view guid, int64_t created);

  // GUIDs of permanently deleted nodes (for sync), oldest first.
  std::vector<std::string> Tombstones();

  // --- Keywords (OMN-006) ---------------------------------------------------
  // Sets (or with "" removes) the keyword of a live bookmark. |keyword| must
  // be normalized and valid (app/core/url_input.h IsValidKeyword), else
  // kInvalidArgument; folders too. kNotAllowed if another bookmark has it.
  // A deleted bookmark keeps its keyword (Restore brings it back); purging
  // drops it.
  Status SetKeyword(int64_t id, std::string_view keyword);
  std::string KeywordOf(int64_t id);  // "" if none.
  // Keywords of live bookmarks, sorted by keyword.
  std::vector<KeywordEntry> Keywords();

  // A new random RFC 4122 version 4 GUID (lowercase).
  static std::string NewGuid();

 private:
  std::vector<int64_t> LiveChildIds(int64_t folder_id);
  bool WriteOrder(const std::vector<int64_t>& ids);
  bool IsLiveFolder(int64_t id, Node* node = nullptr);
  int DepthOf(int64_t id);           // Root = 0.
  int SubtreeFolderHeight(int64_t id);  // 0 for a bookmark or empty folder.
  bool IsInSubtree(int64_t node_id, int64_t ancestor_id);
  Status Insert(int64_t parent_id, int index, NodeType type, std::string_view title,
                std::string_view url, int64_t* out_id);
  bool PurgeEntry(int64_t id, int64_t now);

  db::Database& db_;
  Clock clock_;
};

}  // namespace veyra::bookmarks
