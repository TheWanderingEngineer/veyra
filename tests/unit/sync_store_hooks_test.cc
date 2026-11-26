// Covers: the stores' sync hooks (round 11): profiles.db sync_id/sync_meta/sync_state and
// observers (PRF, SYNC), history.db change tracking and delete notes (SYNC-043), bookmark
// SetSyncIdentity (SYNC-042). Without sync turning tracking on, nothing is recorded.

#include <chrono>
#include <filesystem>
#include <string>

#include "app/features/bookmarks/core/bookmark_store.h"
#include "app/features/history/core/history_store.h"
#include "app/services/db/database.h"
#include "app/services/profiles/profile_store.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra {
namespace {

int64_t Count(db::Database& db, const char* sql) {
  auto s = db.Prepare(sql);
  return s && s->Step() ? s->ColumnInt64(0) : -1;
}

TEST(SyncStoreHooks, ProfileSyncFieldsPersistAndObserversFire) {
  const auto dir = std::filesystem::temp_directory_path() /
                   ("veyra_sync_profiles_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  std::filesystem::create_directories(dir);
  const std::string path = (dir / "profiles.db").string();
  int64_t work_id = 0;
  {
    profiles::ProfileStore store;
    ASSERT_TRUE(store.Load(path, 1000));
    int notified = 0;
    const int obs = store.AddObserver([&] { ++notified; });
    profiles::Profile work;
    ASSERT_EQ(store.Create("Work", "", "", 1000, nullptr, &work), profiles::Error::kNone);
    work_id = work.id;
    EXPECT_EQ(notified, 1);
    EXPECT_EQ(store.Update(work.id, std::string("Job"), std::nullopt, std::nullopt), profiles::Error::kNone);
    EXPECT_EQ(notified, 2);
    EXPECT_EQ(store.SetSyncInfo(work.id, "abcdefgh", "meta"), profiles::Error::kNone);
    EXPECT_EQ(store.SetSyncInfo(profiles::kDefaultProfileId, "abcdefgh", ""), profiles::Error::kDuplicateName);
    EXPECT_EQ(store.SetSyncInfo(profiles::kDefaultProfileId, "ABC", ""), profiles::Error::kInvalidName);
    store.SetSyncState("initial=1");
    EXPECT_EQ(notified, 2);  // sync calls do not notify
    store.Touch(work.id, 2000);
    EXPECT_EQ(notified, 2);
    store.RemoveObserver(obs);
    store.Reorder({work.id, profiles::kDefaultProfileId});
    EXPECT_EQ(notified, 2);
    store.Shutdown();
  }
  {
    profiles::ProfileStore store;
    ASSERT_TRUE(store.Load(path, 3000));
    const profiles::Profile* p = store.FindBySyncId("abcdefgh");
    ASSERT_TRUE(p);
    EXPECT_EQ(p->id, work_id);
    EXPECT_EQ(p->sync_meta, "meta");
    EXPECT_EQ(store.sync_state(), "initial=1");
    EXPECT_TRUE(store.Find(profiles::kDefaultProfileId)->sync_id.empty());
    EXPECT_EQ(store.SetSyncInfo(work_id, "", ""), profiles::Error::kNone);
    EXPECT_FALSE(store.FindBySyncId("abcdefgh"));
    store.Shutdown();
  }
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
}

TEST(SyncStoreHooks, HistoryTracksNothingUntilSyncTurnsItOn) {
  std::unique_ptr<db::Database> db = db::Database::Open(":memory:");
  ASSERT_TRUE(db->Migrate(history::HistoryStore::Migrations()));
  history::HistoryStore store(*db, [] { return int64_t{1'800'000'000'000}; });
  int64_t visit = 0;
  ASSERT_EQ(store.RecordVisit("https://a.test/", history::Transition::kLink, 1'799'999'000'000, &visit),
            history::HistoryStore::RecordResult::kRecorded);
  EXPECT_GT(visit, 0);
  ASSERT_TRUE(store.DeleteUrl("https://a.test/"));
  EXPECT_EQ(Count(*db, "SELECT COUNT(*) FROM sync_dirty;"), 0);
  EXPECT_EQ(Count(*db, "SELECT COUNT(*) FROM sync_local_deletes;"), 0);

  ASSERT_TRUE(db->Execute("INSERT INTO meta(key, value) VALUES ('sync_tracking', 1);"));
  store.RecordVisit("https://b.test/", history::Transition::kLink, 1'799'999'000'000, &visit);
  store.SetTitle("https://b.test/", "B");
  EXPECT_EQ(Count(*db, "SELECT COUNT(*) FROM sync_dirty;"), 1);
  store.DeleteVisits({visit});
  store.DeleteRange(0, 10);
  store.DeleteHost("c.test");
  store.ClearAll();
  store.DeleteUrl("https://d.test/");
  EXPECT_EQ(Count(*db, "SELECT COUNT(*) FROM sync_local_deletes;"), 5);
  EXPECT_EQ(Count(*db, "SELECT COUNT(*) FROM sync_local_deletes WHERE kind = 1 AND url = 'https://b.test/' "
                       "AND from_ms = 1799999000000 AND to_ms = 1799999000001;"),
            1);
  // Retention pruning is not a user delete.
  store.SetRetentionDays(1);
  store.RecordVisit("https://e.test/", history::Transition::kLink, 1'000'000'000'000);
  store.PruneExpired();
  EXPECT_EQ(Count(*db, "SELECT COUNT(*) FROM sync_local_deletes;"), 5);
  // Sync's own store instance does not record its deletes.
  history::HistoryStore sync_store(*db);
  sync_store.set_record_sync_deletes(false);
  sync_store.DeleteUrl("https://f.test/");
  EXPECT_EQ(Count(*db, "SELECT COUNT(*) FROM sync_local_deletes;"), 5);
}

TEST(SyncStoreHooks, BookmarkSetSyncIdentity) {
  std::unique_ptr<db::Database> db = db::Database::Open(":memory:");
  ASSERT_TRUE(db->Migrate(bookmarks::BookmarkStore::Migrations()));
  bookmarks::BookmarkStore store(*db);
  int64_t a = 0, b = 0;
  ASSERT_EQ(store.AddBookmark(bookmarks::kOtherBookmarksId, -1, "A", "https://a.test/", &a), bookmarks::Status::kOk);
  ASSERT_EQ(store.AddBookmark(bookmarks::kOtherBookmarksId, -1, "B", "https://b.test/", &b), bookmarks::Status::kOk);
  EXPECT_EQ(store.SetSyncIdentity(a, "11111111-2222-4333-8444-555555555555", 42), bookmarks::Status::kOk);
  EXPECT_EQ(store.Get(a)->guid, "11111111-2222-4333-8444-555555555555");
  EXPECT_EQ(store.Get(a)->created, 42);
  EXPECT_EQ(store.SetSyncIdentity(b, "11111111-2222-4333-8444-555555555555", 0), bookmarks::Status::kNotAllowed);
  EXPECT_EQ(store.SetSyncIdentity(bookmarks::kBookmarksBarId, "x0000000", 0), bookmarks::Status::kNotAllowed);
  EXPECT_EQ(store.SetSyncIdentity(b, "short", 0), bookmarks::Status::kInvalidArgument);
  EXPECT_EQ(Count(*db, "SELECT COUNT(*) FROM sync_bookmarks;"), 0);  // nothing without sync
}

}  // namespace
}  // namespace veyra
