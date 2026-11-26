// Covers: BMK-001, BMK-002, BMK-003 (storage), BMK-005, ARC-020

#include "app/features/bookmarks/core/bookmark_store.h"

#include <algorithm>
#include <cstdio>
#include <regex>
#include <set>

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::bookmarks;
using veyra::db::Database;

namespace {

class BookmarksStoreTest : public ::testing::Test {
 protected:
  void SetUp() override {
    std::string error;
    db_ = Database::Open(":memory:", &error);
    ASSERT_TRUE(db_) << error;
    ASSERT_TRUE(db_->Migrate(BookmarkStore::Migrations(), &error)) << error;
    store_ = std::make_unique<BookmarkStore>(*db_, [this] { return now_; });
  }

  int64_t AddUrl(int64_t parent, const std::string& title, int index = -1) {
    int64_t id = 0;
    EXPECT_EQ(store_->AddBookmark(parent, index, title, "https://" + title + ".test/", &id),
              Status::kOk);
    return id;
  }
  int64_t AddDir(int64_t parent, const std::string& title, int index = -1) {
    int64_t id = 0;
    EXPECT_EQ(store_->AddFolder(parent, index, title, &id), Status::kOk);
    return id;
  }
  // Titles of the live children, in order.
  std::vector<std::string> Titles(int64_t folder) {
    std::vector<std::string> out;
    int expected_index = 0;
    for (const Node& n : store_->Children(folder)) {
      EXPECT_EQ(n.index, expected_index++) << "positions must be contiguous";
      out.push_back(n.title);
    }
    return out;
  }
  using V = std::vector<std::string>;

  int64_t now_ = 1'700'000'000'000;
  std::unique_ptr<Database> db_;
  std::unique_ptr<BookmarkStore> store_;
};

}  // namespace

TEST_F(BookmarksStoreTest, MigrationCreatesFixedRoots) {
  EXPECT_EQ(db_->SchemaVersion(), 3);  // v2: keywords (OMN-006), v3: sync state.
  std::vector<TreeNode> tree = store_->Tree();
  ASSERT_EQ(tree.size(), 3u);
  EXPECT_EQ(tree[0].node.id, kBookmarksBarId);
  EXPECT_EQ(tree[0].node.root, "bar");
  EXPECT_EQ(tree[0].node.guid, kBookmarksBarGuid);
  EXPECT_EQ(tree[1].node.id, kOtherBookmarksId);
  EXPECT_EQ(tree[1].node.root, "other");
  EXPECT_EQ(tree[2].node.id, kMobileBookmarksId);
  EXPECT_EQ(tree[2].node.guid, kMobileBookmarksGuid);
  for (const TreeNode& t : tree) {
    EXPECT_TRUE(t.node.is_folder());
    EXPECT_GT(t.node.created, 0);
  }
  // Re-running the migrations is a no-op (no duplicate roots).
  ASSERT_TRUE(db_->Migrate(BookmarkStore::Migrations()));
  EXPECT_EQ(store_->Tree().size(), 3u);
  EXPECT_TRUE(db_->CheckIntegrity());
}

TEST_F(BookmarksStoreTest, MigrationRefusesNewerSchemaAndKeepsData) {
  AddUrl(kOtherBookmarksId, "keep");
  ASSERT_TRUE(db_->Execute("PRAGMA user_version = 7;"));
  EXPECT_FALSE(db_->Migrate(BookmarkStore::Migrations()));
  ASSERT_TRUE(db_->Execute("PRAGMA user_version = 1;"));
  ASSERT_TRUE(db_->Migrate(BookmarkStore::Migrations()));
  EXPECT_EQ(Titles(kOtherBookmarksId), V{"keep"});
}

TEST_F(BookmarksStoreTest, AddAssignsGuidTimesAndPositions) {
  const int64_t a = AddUrl(kOtherBookmarksId, "a");
  const int64_t c = AddUrl(kOtherBookmarksId, "c");
  AddUrl(kOtherBookmarksId, "b", 1);
  AddUrl(kOtherBookmarksId, "first", 0);
  AddUrl(kOtherBookmarksId, "last", 999);  // Out of range appends.
  EXPECT_EQ(Titles(kOtherBookmarksId), (V{"first", "a", "b", "c", "last"}));

  std::optional<Node> node = store_->Get(a);
  ASSERT_TRUE(node);
  EXPECT_EQ(node->created, now_);
  EXPECT_EQ(node->modified, now_);
  EXPECT_EQ(node->url, "https://a.test/");
  EXPECT_TRUE(std::regex_match(
      node->guid, std::regex("[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}")));
  EXPECT_NE(store_->Get(c)->guid, node->guid);
  EXPECT_EQ(store_->GetByGuid(node->guid)->id, a);
  EXPECT_EQ(store_->CountLive(), 5);
}

TEST_F(BookmarksStoreTest, AddRejectsBadInput) {
  int64_t id = 0;
  EXPECT_EQ(store_->AddBookmark(kOtherBookmarksId, -1, "x", "javascript:alert(1)", &id),
            Status::kInvalidArgument);
  EXPECT_EQ(store_->AddBookmark(kOtherBookmarksId, -1, "x", "data:text/html,x", &id),
            Status::kInvalidArgument);
  EXPECT_EQ(store_->AddBookmark(424242, -1, "x", "https://x.test/", &id), Status::kNotFound);
  const int64_t leaf = AddUrl(kOtherBookmarksId, "leaf");
  EXPECT_EQ(store_->AddBookmark(leaf, -1, "x", "https://x.test/", &id), Status::kNotFound);
  EXPECT_EQ(store_->CountLive(), 1);
}

TEST_F(BookmarksStoreTest, UpdateTitleAndUrl) {
  const int64_t id = AddUrl(kOtherBookmarksId, "old");
  now_ += 5000;
  EXPECT_EQ(store_->Update(id, std::string("  New\ntitle "), std::nullopt), Status::kOk);
  EXPECT_EQ(store_->Get(id)->title, "New title");
  EXPECT_EQ(store_->Get(id)->url, "https://old.test/");
  EXPECT_EQ(store_->Get(id)->modified, now_);
  EXPECT_EQ(store_->Update(id, std::nullopt, std::string("https://new.test/")), Status::kOk);
  EXPECT_EQ(store_->Get(id)->url, "https://new.test/");
  EXPECT_EQ(store_->Update(id, std::nullopt, std::string("javascript:x")),
            Status::kInvalidArgument);
  const int64_t folder = AddDir(kOtherBookmarksId, "dir");
  EXPECT_EQ(store_->Update(folder, std::nullopt, std::string("https://x.test/")),
            Status::kInvalidArgument);
  EXPECT_EQ(store_->Update(kBookmarksBarId, std::string("bar"), std::nullopt),
            Status::kNotAllowed);
  EXPECT_EQ(store_->Update(9999, std::string("x"), std::nullopt), Status::kNotFound);
}

TEST_F(BookmarksStoreTest, LookupByUrlAndSearch) {
  const int64_t a = AddUrl(kOtherBookmarksId, "alpha");
  int64_t b = 0;
  ASSERT_EQ(store_->AddBookmark(kBookmarksBarId, -1, "Second copy", "https://alpha.test/", &b),
            Status::kOk);
  AddUrl(kOtherBookmarksId, "beta");
  AddDir(kOtherBookmarksId, "Alpha folder");
  std::vector<Node> found = store_->FindByUrl("https://alpha.test/");
  ASSERT_EQ(found.size(), 2u);
  EXPECT_TRUE(store_->FindByUrl("https://gamma.test/").empty());

  std::vector<Node> hits = store_->Search("ALPHA", 50);
  ASSERT_EQ(hits.size(), 3u);  // Two bookmarks (title/url) and the folder.
  // Multi-word: every word must match title or URL.
  hits = store_->Search("second alpha.test", 50);
  ASSERT_EQ(hits.size(), 1u);
  EXPECT_EQ(hits[0].id, b);
  // LIKE wildcards are literal.
  EXPECT_TRUE(store_->Search("%", 50).empty());
  EXPECT_TRUE(store_->Search("a_pha", 50).empty());
  EXPECT_TRUE(store_->Search("   ", 50).empty());
  // Roots are never results; limit applies.
  EXPECT_TRUE(store_->Search("Bookmarks bar", 50).empty());
  EXPECT_EQ(store_->Search("test", 1).size(), 1u);
  // Deleted bookmarks are not found.
  ASSERT_EQ(store_->Remove({a}), Status::kOk);
  EXPECT_EQ(store_->FindByUrl("https://alpha.test/").size(), 1u);
}

TEST_F(BookmarksStoreTest, MoveWithinFolderUsesIndexBeforeMove) {
  std::vector<int64_t> ids;
  for (const char* t : {"a", "b", "c", "d", "e"}) ids.push_back(AddUrl(kOtherBookmarksId, t));
  // Move "b" before "e" (index of e = 4) -> a c d b e.
  ASSERT_EQ(store_->Move({ids[1]}, kOtherBookmarksId, 4), Status::kOk);
  EXPECT_EQ(Titles(kOtherBookmarksId), (V{"a", "c", "d", "b", "e"}));
  // Move "e" to the front.
  ASSERT_EQ(store_->Move({ids[4]}, kOtherBookmarksId, 0), Status::kOk);
  EXPECT_EQ(Titles(kOtherBookmarksId), (V{"e", "a", "c", "d", "b"}));
  // Append (-1 and out of range).
  ASSERT_EQ(store_->Move({ids[0]}, kOtherBookmarksId, -1), Status::kOk);
  EXPECT_EQ(Titles(kOtherBookmarksId), (V{"e", "c", "d", "b", "a"}));
  ASSERT_EQ(store_->Move({ids[4]}, kOtherBookmarksId, 77), Status::kOk);
  EXPECT_EQ(Titles(kOtherBookmarksId), (V{"c", "d", "b", "a", "e"}));
  // Moving onto its own position is a no-op.
  ASSERT_EQ(store_->Move({ids[3]}, kOtherBookmarksId, 1), Status::kOk);
  EXPECT_EQ(Titles(kOtherBookmarksId), (V{"c", "d", "b", "a", "e"}));
  ASSERT_EQ(store_->Move({ids[3]}, kOtherBookmarksId, 2), Status::kOk);
  EXPECT_EQ(Titles(kOtherBookmarksId), (V{"c", "d", "b", "a", "e"}));
}

TEST_F(BookmarksStoreTest, MoveMultipleKeepsBlockOrderAcrossFolders) {
  std::vector<int64_t> ids;
  for (const char* t : {"a", "b", "c", "d", "e"}) ids.push_back(AddUrl(kOtherBookmarksId, t));
  const int64_t x = AddUrl(kBookmarksBarId, "x");
  AddUrl(kBookmarksBarId, "y");
  now_ += 1000;
  // d, b (given order) into the bar before "y".
  ASSERT_EQ(store_->Move({ids[3], ids[1]}, kBookmarksBarId, 1), Status::kOk);
  EXPECT_EQ(Titles(kOtherBookmarksId), (V{"a", "c", "e"}));
  EXPECT_EQ(Titles(kBookmarksBarId), (V{"x", "d", "b", "y"}));
  EXPECT_EQ(store_->Get(ids[3])->parent_id, kBookmarksBarId);
  EXPECT_EQ(store_->Get(ids[3])->modified, now_);
  // Mixed sources, some already in the destination: x (bar) and a (other) to the end of bar.
  ASSERT_EQ(store_->Move({x, ids[0]}, kBookmarksBarId, -1), Status::kOk);
  EXPECT_EQ(Titles(kBookmarksBarId), (V{"d", "b", "y", "x", "a"}));
  EXPECT_EQ(Titles(kOtherBookmarksId), (V{"c", "e"}));
  // Duplicates are ignored.
  ASSERT_EQ(store_->Move({ids[2], ids[2]}, kBookmarksBarId, 0), Status::kOk);
  EXPECT_EQ(Titles(kBookmarksBarId), (V{"c", "d", "b", "y", "x", "a"}));
}

TEST_F(BookmarksStoreTest, MoveRejectsCyclesRootsAndUnknown) {
  const int64_t outer = AddDir(kOtherBookmarksId, "outer");
  const int64_t inner = AddDir(outer, "inner");
  const int64_t leaf = AddUrl(inner, "leaf");
  EXPECT_EQ(store_->Move({outer}, inner, 0), Status::kNotAllowed);   // Into own subtree.
  EXPECT_EQ(store_->Move({outer}, outer, 0), Status::kNotAllowed);   // Into itself.
  EXPECT_EQ(store_->Move({kBookmarksBarId}, outer, 0), Status::kNotAllowed);
  EXPECT_EQ(store_->Move({leaf}, leaf, 0), Status::kNotFound);       // Not a folder.
  EXPECT_EQ(store_->Move({9999}, outer, 0), Status::kNotFound);
  EXPECT_EQ(store_->Move({}, outer, 0), Status::kInvalidArgument);
  // A failing id fails the whole batch.
  const int64_t free_item = AddUrl(kOtherBookmarksId, "free");
  EXPECT_EQ(store_->Move({free_item, outer}, inner, 0), Status::kNotAllowed);
  EXPECT_EQ(store_->Get(free_item)->parent_id, kOtherBookmarksId);
  // Folder plus its own child: the child moves along, stays inside.
  ASSERT_EQ(store_->Move({outer, leaf}, kBookmarksBarId, -1), Status::kOk);
  EXPECT_EQ(store_->Get(outer)->parent_id, kBookmarksBarId);
  EXPECT_EQ(store_->Get(leaf)->parent_id, inner);
  EXPECT_EQ(store_->Ancestors(leaf).size(), 3u);  // bar > outer > inner.
}

TEST_F(BookmarksStoreTest, DepthLimit) {
  int64_t parent = kOtherBookmarksId;
  for (int i = 0; i < kMaxDepth; ++i) parent = AddDir(parent, "d" + std::to_string(i));
  int64_t id = 0;
  EXPECT_EQ(store_->AddFolder(parent, -1, "too deep", &id), Status::kNotAllowed);
  // Moving a folder with children under a deep folder is refused too.
  const int64_t two = AddDir(kBookmarksBarId, "two");
  AddUrl(two, "child");
  EXPECT_EQ(store_->Move({two}, store_->Get(parent)->parent_id, -1), Status::kNotAllowed);
}

TEST_F(BookmarksStoreTest, RemoveAndRestoreKeepsPlaceAndSubtree) {
  std::vector<int64_t> ids;
  for (const char* t : {"a", "b", "c", "d", "e"}) ids.push_back(AddUrl(kOtherBookmarksId, t));
  const int64_t folder = AddDir(kOtherBookmarksId, "folder");
  const int64_t child = AddUrl(folder, "child");
  now_ += 1000;
  std::vector<int64_t> removed;
  ASSERT_EQ(store_->Remove({ids[1], ids[3], folder, child}, &removed), Status::kOk);
  EXPECT_EQ(removed, (std::vector<int64_t>{ids[1], ids[3], folder}));  // child goes with its folder.
  EXPECT_EQ(Titles(kOtherBookmarksId), (V{"a", "c", "e"}));
  EXPECT_TRUE(store_->FindByUrl("https://child.test/").empty());
  EXPECT_TRUE(store_->Search("child", 10).empty());
  std::vector<Node> trash = store_->RecentlyDeleted();
  ASSERT_EQ(trash.size(), 3u);
  for (const Node& n : trash) EXPECT_EQ(n.deleted, now_);
  EXPECT_EQ(store_->Get(child)->deleted, now_);
  // Removing again fails (already deleted); roots never.
  EXPECT_EQ(store_->Remove({ids[1]}), Status::kNotFound);
  EXPECT_EQ(store_->Remove({kOtherBookmarksId}), Status::kNotAllowed);

  std::vector<RestoreResult> restored;
  ASSERT_EQ(store_->Restore({folder, ids[3], ids[1]}, &restored), Status::kOk);
  EXPECT_EQ(restored.size(), 3u);
  EXPECT_EQ(Titles(kOtherBookmarksId), (V{"a", "b", "c", "d", "e", "folder"}));
  EXPECT_EQ(Titles(folder), V{"child"});
  EXPECT_EQ(store_->Get(child)->deleted, 0);
  EXPECT_TRUE(store_->RecentlyDeleted().empty());
  EXPECT_EQ(store_->FindByUrl("https://child.test/").size(), 1u);
  EXPECT_EQ(store_->Restore({ids[1]}), Status::kNotFound);  // Not in Recently deleted.
}

TEST_F(BookmarksStoreTest, RestoreFallsBackToOtherBookmarksWhenParentGone) {
  const int64_t folder = AddDir(kBookmarksBarId, "folder");
  const int64_t inside = AddUrl(folder, "inside");
  const int64_t sibling = AddUrl(folder, "sibling");
  ASSERT_EQ(store_->Remove({inside}), Status::kOk);
  now_ += 1000;
  ASSERT_EQ(store_->Remove({folder}), Status::kOk);
  // The folder's entry holds only what was live in it.
  std::vector<Node> trash = store_->RecentlyDeleted();
  ASSERT_EQ(trash.size(), 2u);
  EXPECT_EQ(trash[0].id, folder);  // Newest first.
  EXPECT_EQ(trash[0].child_count, 1);
  std::vector<RestoreResult> restored;
  ASSERT_EQ(store_->Restore({inside}, &restored), Status::kOk);
  ASSERT_EQ(restored.size(), 1u);
  EXPECT_EQ(restored[0].parent_id, kOtherBookmarksId);
  EXPECT_EQ(Titles(kOtherBookmarksId), V{"inside"});
  // Restoring the folder brings back only "sibling".
  ASSERT_EQ(store_->Restore({folder}), Status::kOk);
  EXPECT_EQ(Titles(folder), V{"sibling"});
  EXPECT_EQ(store_->Get(sibling)->deleted, 0);
}

TEST_F(BookmarksStoreTest, RestoreFolderKeepsOlderNestedEntryInTrash) {
  const int64_t folder = AddDir(kOtherBookmarksId, "folder");
  const int64_t old_child = AddUrl(folder, "old");
  AddUrl(folder, "kept");
  ASSERT_EQ(store_->Remove({old_child}), Status::kOk);
  now_ += 1000;
  ASSERT_EQ(store_->Remove({folder}), Status::kOk);
  ASSERT_EQ(store_->Restore({folder}), Status::kOk);
  EXPECT_EQ(Titles(folder), V{"kept"});
  ASSERT_EQ(store_->RecentlyDeleted().size(), 1u);
  EXPECT_EQ(store_->RecentlyDeleted()[0].id, old_child);
  // Now its parent is live again, so it returns to its old place.
  ASSERT_EQ(store_->Restore({old_child}), Status::kOk);
  EXPECT_EQ(Titles(folder), (V{"old", "kept"}));
}

TEST_F(BookmarksStoreTest, PurgeExpiredAfterThirtyDaysWithTombstones) {
  const int64_t old_item = AddUrl(kOtherBookmarksId, "old");
  const int64_t folder = AddDir(kOtherBookmarksId, "folder");
  const int64_t child = AddUrl(folder, "child");
  const std::string child_guid = store_->Get(child)->guid;
  ASSERT_EQ(store_->Remove({old_item}), Status::kOk);
  now_ += 10 * kDayMs;
  ASSERT_EQ(store_->Remove({folder}), Status::kOk);
  now_ += 20 * kDayMs;  // old_item: exactly 30 days -> kept.
  EXPECT_EQ(store_->PurgeExpired(), 0);
  now_ += 1;
  EXPECT_EQ(store_->PurgeExpired(), 1);
  EXPECT_FALSE(store_->Get(old_item));
  ASSERT_EQ(store_->RecentlyDeleted().size(), 1u);
  now_ += 10 * kDayMs;
  EXPECT_EQ(store_->PurgeExpired(), 1);
  EXPECT_FALSE(store_->Get(child));
  EXPECT_TRUE(store_->RecentlyDeleted().empty());
  std::vector<std::string> tombs = store_->Tombstones();
  EXPECT_EQ(tombs.size(), 3u);
  EXPECT_NE(std::find(tombs.begin(), tombs.end(), child_guid), tombs.end());
  // Tombstones expire after 90 days.
  now_ += 91 * kDayMs;
  store_->PurgeExpired();
  EXPECT_TRUE(store_->Tombstones().empty());
  EXPECT_TRUE(db_->CheckIntegrity());
}

TEST_F(BookmarksStoreTest, PurgeNowOnlyFromRecentlyDeleted) {
  const int64_t live = AddUrl(kOtherBookmarksId, "live");
  const int64_t folder = AddDir(kOtherBookmarksId, "folder");
  const int64_t nested = AddUrl(folder, "nested");
  ASSERT_EQ(store_->Remove({nested}), Status::kOk);
  ASSERT_EQ(store_->Remove({folder}), Status::kOk);
  EXPECT_EQ(store_->Purge({live}), Status::kNotFound);
  int purged = 0;
  // The folder's subtree includes the older nested entry.
  ASSERT_EQ(store_->Purge({folder, nested}, &purged), Status::kOk);
  EXPECT_EQ(purged, 1);
  EXPECT_FALSE(store_->Get(nested));
  EXPECT_TRUE(store_->RecentlyDeleted().empty());
  EXPECT_EQ(store_->Tombstones().size(), 2u);
  EXPECT_TRUE(store_->Get(live));
}

TEST_F(BookmarksStoreTest, SortFolder) {
  const int64_t dir = AddDir(kOtherBookmarksId, "Zeta dir");
  int64_t id = 0;
  ASSERT_EQ(store_->AddBookmark(kOtherBookmarksId, -1, "banana", "https://z.test/", &id), Status::kOk);
  now_ += 10;
  ASSERT_EQ(store_->AddBookmark(kOtherBookmarksId, -1, "Apple", "https://y.test/", &id), Status::kOk);
  now_ += 10;
  AddDir(kOtherBookmarksId, "alpha dir");
  now_ += 10;
  ASSERT_EQ(store_->AddBookmark(kOtherBookmarksId, -1, "cherry", "https://a.test/", &id), Status::kOk);

  ASSERT_EQ(store_->SortFolder(kOtherBookmarksId, SortOrder::kTitle), Status::kOk);
  EXPECT_EQ(Titles(kOtherBookmarksId), (V{"alpha dir", "Zeta dir", "Apple", "banana", "cherry"}));
  ASSERT_EQ(store_->SortFolder(kOtherBookmarksId, SortOrder::kUrl), Status::kOk);
  EXPECT_EQ(Titles(kOtherBookmarksId), (V{"alpha dir", "Zeta dir", "cherry", "Apple", "banana"}));
  ASSERT_EQ(store_->SortFolder(kOtherBookmarksId, SortOrder::kNewest), Status::kOk);
  EXPECT_EQ(Titles(kOtherBookmarksId), (V{"cherry", "alpha dir", "Apple", "Zeta dir", "banana"}));
  ASSERT_EQ(store_->SortFolder(kOtherBookmarksId, SortOrder::kOldest), Status::kOk);
  EXPECT_EQ(Titles(kOtherBookmarksId), (V{"Zeta dir", "banana", "Apple", "alpha dir", "cherry"}));
  EXPECT_EQ(store_->SortFolder(9999, SortOrder::kTitle), Status::kNotFound);
  (void)dir;
}

TEST_F(BookmarksStoreTest, TreeFoldersOnlyAndDepth) {
  const int64_t a = AddDir(kBookmarksBarId, "a");
  const int64_t b = AddDir(a, "b");
  AddUrl(a, "link");
  AddUrl(b, "deep");
  std::vector<TreeNode> tree = store_->Tree(0, /*folders_only=*/true);
  ASSERT_EQ(tree.size(), 3u);
  ASSERT_EQ(tree[0].children.size(), 1u);
  EXPECT_EQ(tree[0].children[0].node.id, a);
  EXPECT_EQ(tree[0].children[0].node.child_count, 2);  // Counts the bookmark too.
  ASSERT_EQ(tree[0].children[0].children.size(), 1u);  // Only folder b.
  EXPECT_TRUE(tree[0].children[0].children[0].children.empty());

  tree = store_->Tree(a, false);
  ASSERT_EQ(tree.size(), 1u);
  EXPECT_EQ(tree[0].children.size(), 2u);
  EXPECT_EQ(tree[0].children[0].children.size(), 1u);
  tree = store_->Tree(kBookmarksBarId, false, 1);
  ASSERT_EQ(tree.size(), 1u);
  ASSERT_EQ(tree[0].children.size(), 1u);
  EXPECT_TRUE(tree[0].children[0].children.empty());
  EXPECT_TRUE(store_->Tree(9999).empty());
  // Deleted folders disappear from the tree.
  ASSERT_EQ(store_->Remove({b}), Status::kOk);
  tree = store_->Tree(a);
  ASSERT_EQ(tree[0].children.size(), 1u);
}

TEST_F(BookmarksStoreTest, PersistsAcrossReopen) {
  const std::string path =
      ::testing::TempDir() + "veyra_bookmarks_" + BookmarkStore::NewGuid() + ".db";
  std::string guid;
  {
    auto db = Database::Open(path);
    ASSERT_TRUE(db);
    ASSERT_TRUE(db->Migrate(BookmarkStore::Migrations()));
    BookmarkStore store(*db);
    int64_t id = 0;
    ASSERT_EQ(store.AddBookmark(kBookmarksBarId, -1, "Saved", "https://saved.test/", &id),
              Status::kOk);
    guid = store.Get(id)->guid;
  }
  {
    auto db = Database::Open(path);
    ASSERT_TRUE(db);
    ASSERT_TRUE(db->Migrate(BookmarkStore::Migrations()));
    BookmarkStore store(*db);
    std::vector<Node> found = store.FindByUrl("https://saved.test/");
    ASSERT_EQ(found.size(), 1u);
    EXPECT_EQ(found[0].guid, guid);
    EXPECT_EQ(found[0].parent_id, kBookmarksBarId);
  }
  std::remove(path.c_str());
  std::remove((path + "-wal").c_str());
  std::remove((path + "-shm").c_str());
}

// Covers: OMN-006 (bookmark keywords)
TEST_F(BookmarksStoreTest, Keywords) {
  int64_t search = 0;
  ASSERT_EQ(store_->AddBookmark(kOtherBookmarksId, -1, "MDN",
                                "https://developer.mozilla.org/search?q=%s", &search),
            Status::kOk);
  const int64_t plain = AddUrl(kOtherBookmarksId, "news");
  const int64_t folder = AddDir(kOtherBookmarksId, "dir");
  EXPECT_EQ(store_->SetKeyword(search, "mdn"), Status::kOk);
  EXPECT_EQ(store_->SetKeyword(plain, "news"), Status::kOk);
  EXPECT_EQ(store_->KeywordOf(search), "mdn");
  // Unique, valid, bookmarks only.
  EXPECT_EQ(store_->SetKeyword(plain, "mdn"), Status::kNotAllowed);
  EXPECT_EQ(store_->SetKeyword(plain, "Bad Word"), Status::kInvalidArgument);
  EXPECT_EQ(store_->SetKeyword(plain, "localhost"), Status::kInvalidArgument);
  EXPECT_EQ(store_->SetKeyword(folder, "dir"), Status::kInvalidArgument);
  EXPECT_EQ(store_->SetKeyword(kOtherBookmarksId, "o"), Status::kInvalidArgument);
  EXPECT_EQ(store_->SetKeyword(999, "x"), Status::kNotFound);
  // Changing a keyword replaces it.
  EXPECT_EQ(store_->SetKeyword(plain, "n"), Status::kOk);
  std::vector<KeywordEntry> all = store_->Keywords();
  ASSERT_EQ(all.size(), 2u);
  EXPECT_EQ(all[0].keyword, "mdn");
  EXPECT_EQ(all[0].url, "https://developer.mozilla.org/search?q=%s");
  EXPECT_EQ(all[1].keyword, "n");
  EXPECT_EQ(all[1].id, plain);
  // Deleted bookmarks' keywords are inactive until restored; still reserved.
  ASSERT_EQ(store_->Remove({plain}), Status::kOk);
  EXPECT_EQ(store_->Keywords().size(), 1u);
  EXPECT_EQ(store_->SetKeyword(search, "n"), Status::kNotAllowed);
  ASSERT_EQ(store_->Restore({plain}), Status::kOk);
  EXPECT_EQ(store_->Keywords().size(), 2u);
  // Removing a keyword, and purging drops it.
  EXPECT_EQ(store_->SetKeyword(search, ""), Status::kOk);
  EXPECT_EQ(store_->KeywordOf(search), "");
  ASSERT_EQ(store_->Remove({plain}), Status::kOk);
  ASSERT_EQ(store_->Purge({plain}), Status::kOk);
  EXPECT_TRUE(store_->Keywords().empty());
  EXPECT_EQ(store_->SetKeyword(search, "n"), Status::kOk);
  EXPECT_TRUE(db_->CheckIntegrity());
}
