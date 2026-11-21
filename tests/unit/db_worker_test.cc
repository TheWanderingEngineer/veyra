// Covers: ARC-020 (database thread)

#include "app/services/db/db_worker.h"

#include <atomic>
#include <filesystem>
#include <thread>

#include "tests/gtest/include/gtest/gtest.h"

using veyra::db::Database;
using veyra::db::DbWorker;
using veyra::db::Migration;

namespace {
const std::vector<Migration> kSchema = {
    {1, "CREATE TABLE n (v INTEGER NOT NULL);"},
};
}  // namespace

TEST(DbWorker, RunsTasksInOrderOnOneThread) {
  DbWorker worker(":memory:", kSchema);
  std::vector<int> order;
  std::thread::id first;
  std::atomic<bool> same_thread{true};
  for (int i = 0; i < 50; ++i) {
    worker.Post([&, i](Database& db) {
      if (i == 0) first = std::this_thread::get_id();
      else if (std::this_thread::get_id() != first) same_thread = false;
      auto s = db.Prepare("INSERT INTO n(v) VALUES (?);");
      s->Bind(1, i).Run();
      order.push_back(i);
    });
  }
  worker.Flush();
  EXPECT_TRUE(worker.healthy());
  EXPECT_TRUE(same_thread);
  ASSERT_EQ(order.size(), 50u);
  for (int i = 0; i < 50; ++i) EXPECT_EQ(order[i], i);
  EXPECT_NE(first, std::this_thread::get_id());
}

TEST(DbWorker, ShutdownDrainsQueue) {
  std::atomic<int> ran{0};
  {
    DbWorker worker(":memory:", kSchema);
    for (int i = 0; i < 20; ++i) worker.Post([&](Database&) { ++ran; });
  }  // Destructor drains.
  EXPECT_EQ(ran, 20);
}

TEST(DbWorker, PostAfterShutdownIsIgnored) {
  std::atomic<int> ran{0};
  DbWorker worker(":memory:", kSchema);
  worker.Shutdown();
  worker.Post([&](Database&) { ++ran; });
  worker.Flush();  // Must not block.
  EXPECT_EQ(ran, 0);
}

TEST(DbWorker, PersistsToFileAndReopens) {
  const auto dir = std::filesystem::temp_directory_path() / "veyra_db_worker_test";
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);
  const std::string path = (dir / "t.db").string();
  {
    DbWorker worker(path, kSchema);
    worker.Post([](Database& db) { db.Execute("INSERT INTO n(v) VALUES (7);"); });
  }
  int value = 0;
  {
    DbWorker worker(path, kSchema);
    worker.Post([&](Database& db) {
      auto s = db.Prepare("SELECT v FROM n;");
      if (s->Step()) value = s->ColumnInt(0);
    });
    worker.Flush();
  }
  EXPECT_EQ(value, 7);
  std::filesystem::remove_all(dir);
}

TEST(DbWorker, UnopenableDatabaseReportsAndStillRunsTasks) {
  std::string error;
  std::atomic<int> ran{0};
  // A directory path cannot be opened as a database file.
  const auto dir = std::filesystem::temp_directory_path();
  DbWorker worker(dir.string(), kSchema, [&](const std::string& e) { error = e; });
  worker.Post([&](Database& db) {
    ++ran;
    EXPECT_FALSE(db.Execute("INSERT INTO n(v) VALUES (1);"));  // No such table.
  });
  worker.Flush();
  EXPECT_FALSE(worker.healthy());
  EXPECT_FALSE(error.empty());
  EXPECT_EQ(ran, 1);
}
