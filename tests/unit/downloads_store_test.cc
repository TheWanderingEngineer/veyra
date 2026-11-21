// Covers: DL-001 (persistent downloads list), INC-006 (private downloads never
// stored), ARC-020

#include "app/features/downloads/core/download_store.h"

#include <chrono>
#include <filesystem>
#include <memory>
#include <string>

#include "tests/gtest/include/gtest/gtest.h"

using veyra::db::Database;

namespace veyra::downloads {
namespace {

constexpr int64_t kNow = 1'800'000'000'000;

std::unique_ptr<Database> OpenDb(const std::string& path = ":memory:") {
  std::string error;
  auto db = Database::Open(path, &error);
  EXPECT_TRUE(db) << error;
  EXPECT_TRUE(db->Migrate(DownloadStore::Migrations(), &error)) << error;
  return db;
}

DownloadRecord Record(int64_t id, State state) {
  DownloadRecord r;
  r.id = id;
  r.url = "https://example.test/file" + std::to_string(id) + ".zip";
  r.path = "C:/dl/file" + std::to_string(id) + ".zip";
  r.file_name = "file" + std::to_string(id) + ".zip";
  r.mime = "application/zip";
  r.total_bytes = 1000;
  r.received_bytes = state == State::kComplete ? 1000 : 400;
  r.state = state;
  r.danger = Danger::kArchive;
  r.start_time = kNow - 1000 + id;
  r.end_time = IsActive(state) ? 0 : kNow;
  return r;
}

TEST(DownloadsStoreTest, PutAndLoadRoundTrip) {
  auto db = OpenDb();
  DownloadStore store(*db);
  DownloadRecord a = Record(1, State::kComplete);
  a.interrupt_reason = 0;
  DownloadRecord b = Record(2, State::kCancelled);
  b.total_bytes = -1;
  b.danger = Danger::kDangerous;
  ASSERT_TRUE(store.Put(a));
  ASSERT_TRUE(store.Put(b));

  const auto rows = store.LoadForStartup(kNow + 5);
  ASSERT_EQ(rows.size(), 2u);
  EXPECT_EQ(rows[0].id, 1);
  EXPECT_EQ(rows[0].url, a.url);
  EXPECT_EQ(rows[0].path, a.path);
  EXPECT_EQ(rows[0].file_name, a.file_name);
  EXPECT_EQ(rows[0].mime, a.mime);
  EXPECT_EQ(rows[0].received_bytes, 1000);
  EXPECT_EQ(rows[0].state, State::kComplete);
  EXPECT_EQ(rows[0].danger, Danger::kArchive);
  EXPECT_EQ(rows[0].start_time, a.start_time);
  EXPECT_EQ(rows[0].end_time, kNow);
  EXPECT_FALSE(rows[0].is_private);
  EXPECT_EQ(rows[1].state, State::kCancelled);
  EXPECT_EQ(rows[1].total_bytes, -1);
  EXPECT_EQ(rows[1].danger, Danger::kDangerous);
}

TEST(DownloadsStoreTest, PutReplacesById) {
  auto db = OpenDb();
  DownloadStore store(*db);
  DownloadRecord r = Record(7, State::kInProgress);
  ASSERT_TRUE(store.Put(r));
  r.state = State::kComplete;
  r.received_bytes = 1000;
  r.end_time = kNow;
  ASSERT_TRUE(store.Put(r));
  EXPECT_EQ(store.Count(), 1);
  const auto rows = store.LoadForStartup(kNow);
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0].state, State::kComplete);
}

TEST(DownloadsStoreTest, ActiveRowsBecomeInterruptedAtStartup) {
  auto db = OpenDb();
  DownloadStore store(*db);
  ASSERT_TRUE(store.Put(Record(1, State::kInProgress)));
  ASSERT_TRUE(store.Put(Record(2, State::kPaused)));
  ASSERT_TRUE(store.Put(Record(3, State::kComplete)));
  const auto rows = store.LoadForStartup(kNow + 99);
  ASSERT_EQ(rows.size(), 3u);
  EXPECT_EQ(rows[0].state, State::kInterrupted);
  EXPECT_EQ(rows[0].end_time, kNow + 99);
  EXPECT_EQ(rows[1].state, State::kInterrupted);
  EXPECT_EQ(rows[2].state, State::kComplete);
  EXPECT_EQ(rows[2].end_time, kNow);
}

TEST(DownloadsStoreTest, PrivateRecordsAreNeverWritten) {
  auto db = OpenDb();
  DownloadStore store(*db);
  DownloadRecord r = Record(1, State::kComplete);
  r.is_private = true;
  EXPECT_TRUE(store.Put(r));
  EXPECT_EQ(store.Count(), 0);
}

TEST(DownloadsStoreTest, RemoveDeletesOnlyGivenIds) {
  auto db = OpenDb();
  DownloadStore store(*db);
  for (int64_t id = 1; id <= 4; ++id) ASSERT_TRUE(store.Put(Record(id, State::kComplete)));
  EXPECT_TRUE(store.Remove({2, 4, 99}));
  EXPECT_TRUE(store.Remove({}));
  const auto rows = store.LoadForStartup(kNow);
  ASSERT_EQ(rows.size(), 2u);
  EXPECT_EQ(rows[0].id, 1);
  EXPECT_EQ(rows[1].id, 3);
}

TEST(DownloadsStoreTest, StartupKeepsOnlyNewestRows) {
  auto db = OpenDb();
  DownloadStore store(*db);
  const int64_t total = static_cast<int64_t>(kMaxStoredDownloads) + 5;
  ASSERT_TRUE(db->BeginTransaction());
  for (int64_t id = 1; id <= total; ++id) ASSERT_TRUE(store.Put(Record(id, State::kComplete)));
  ASSERT_TRUE(db->Commit());
  const auto rows = store.LoadForStartup(kNow);
  ASSERT_EQ(rows.size(), kMaxStoredDownloads);
  EXPECT_EQ(rows.front().id, 6);
  EXPECT_EQ(rows.back().id, total);
}

TEST(DownloadsStoreTest, SurvivesReopen) {
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto path =
      std::filesystem::temp_directory_path() / ("veyra_downloads_test_" + std::to_string(stamp) + ".db");
  {
    auto db = OpenDb(path.string());
    DownloadStore store(*db);
    ASSERT_TRUE(store.Put(Record(5, State::kComplete)));
  }
  {
    auto db = OpenDb(path.string());
    DownloadStore store(*db);
    const auto rows = store.LoadForStartup(kNow);
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows[0].id, 5);
  }
  std::error_code ec;
  for (const char* suffix : {"", "-wal", "-shm"}) std::filesystem::remove(path.string() + suffix, ec);
}

}  // namespace
}  // namespace veyra::downloads
