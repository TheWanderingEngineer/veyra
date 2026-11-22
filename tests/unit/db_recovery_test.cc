// Covers: REL-002, REL-003, REL-005 (backups, rotation, restore, damaged
// files), REL-009 (disk full: error classes, retried writes, no corruption)

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "app/services/db/database.h"
#include "app/services/db/db_worker.h"
#include "app/services/db/health.h"
#include "app/services/db/recovery.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::db {
namespace {

namespace fs = std::filesystem;

const std::vector<Migration> kSchema = {
    {1, "CREATE TABLE items (id INTEGER PRIMARY KEY, v TEXT NOT NULL);"},
};

struct ScopedDir {
  fs::path path;
  ScopedDir() {
    static int counter = 0;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    path = fs::temp_directory_path() /
           ("veyra_recovery_test_" + std::to_string(stamp) + "_" + std::to_string(++counter));
    fs::create_directories(path);
  }
  ~ScopedDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
  std::string db(const char* name = "items.db") const { return (path / name).string(); }
};

// 2026-11-22 15:30:00 UTC.
constexpr int64_t kNow = 1795361400000;

std::unique_ptr<Database> MakeDb(const std::string& path, int rows) {
  std::unique_ptr<Database> db = Database::Open(path);
  EXPECT_TRUE(db && db->Migrate(kSchema));
  for (int i = 0; i < rows; ++i) {
    auto s = db->Prepare("INSERT INTO items(v) VALUES (?);");
    s->Bind(1, "row" + std::to_string(i)).Run();
  }
  return db;
}

int64_t RowCount(const std::string& path) {
  std::unique_ptr<Database> db = Database::OpenReadOnly(path);
  if (!db) return -1;
  auto s = db->Prepare("SELECT COUNT(*) FROM items;");
  return s && s->Step() ? s->ColumnInt64(0) : -1;
}

void WriteGarbage(const std::string& path) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  for (int i = 0; i < 1000; ++i) out << "not a database ";
}

TEST(DbRecovery, BackupNamesRoundTrip) {
  EXPECT_EQ(BackupFileName("history", kNow), "history-20261122-153000.db");
  int64_t t = 0;
  EXPECT_TRUE(ParseBackupFileName("history-20261122-153000.db", "history", &t));
  EXPECT_EQ(t, kNow);
  EXPECT_TRUE(ParseBackupFileName("history-19700101-000000.db", "history", &t));
  EXPECT_EQ(t, 0);
  // Other databases, temp files and odd names are not backups.
  for (const char* name : {"bookmarks-20261122-153000.db", "history-20261122-153000.db.tmp",
                           "history-20261322-153000.db", "history-20261122-243000.db",
                           "history-2026112-153000.db", "history_20261122-153000.db",
                           "history-20261122-15300a.db", "history.db"}) {
    EXPECT_FALSE(ParseBackupFileName(name, "history", &t)) << name;
  }
  EXPECT_EQ(DbStem("C:/x/Default/Veyra/history.db"), "history");
}

TEST(DbRecovery, PruneKeepsNewestSeven) {
  std::vector<BackupFile> backups;
  for (int i = 0; i < 10; ++i) {
    BackupFile b;
    b.name = BackupFileName("h", kNow - i * 86400000LL);
    b.time_ms = kNow - i * 86400000LL;
    backups.push_back(b);
  }
  const std::vector<BackupFile> prune = BackupsToPrune(backups, kBackupsKept);
  ASSERT_EQ(prune.size(), 3u);
  for (const BackupFile& b : prune) EXPECT_LE(b.time_ms, kNow - 7 * 86400000LL);
  EXPECT_TRUE(BackupsToPrune(std::vector<BackupFile>(backups.begin(), backups.begin() + 7), 7).empty());
}

TEST(DbRecovery, CreateBackupVerifiesAndRotates) {
  ScopedDir dir;
  const std::string path = dir.db();
  std::unique_ptr<Database> db = MakeDb(path, 5);
  // Eight older backups already there.
  fs::create_directories(BackupDirFor(path));
  for (int day = 1; day <= 8; ++day) {
    std::ofstream(BackupDirFor(path) + "/" + BackupFileName("items", kNow - day * 86400000LL)) << "x";
  }
  const BackupResult result = CreateBackup(*db, path, kNow);
  ASSERT_TRUE(result.ok) << result.error;
  const std::vector<BackupFile> backups = ListBackups(path);
  ASSERT_EQ(backups.size(), kBackupsKept);
  EXPECT_EQ(backups.front().time_ms, kNow);
  EXPECT_EQ(backups.back().time_ms, kNow - 6 * 86400000LL);
  // A self-contained, verified copy (no -wal next to it) with the rows.
  EXPECT_TRUE(VerifyDatabaseFile(backups.front().path));
  EXPECT_FALSE(fs::exists(backups.front().path + "-wal"));
  EXPECT_EQ(RowCount(backups.front().path), 5);
  // The live database keeps working while and after it is copied.
  EXPECT_TRUE(db->Execute("INSERT INTO items(v) VALUES ('after');"));
  EXPECT_EQ(RowCount(path), 6);
}

TEST(DbRecovery, BackupFromReadOnlyConnectionSeesCommittedWal) {
  ScopedDir dir;
  const std::string path = dir.db();
  std::unique_ptr<Database> owner = MakeDb(path, 3);  // Rows still in the WAL.
  std::unique_ptr<Database> reader = Database::OpenReadOnly(path);
  ASSERT_TRUE(reader);
  EXPECT_TRUE(reader->QuickCheck());
  const BackupResult result = CreateBackup(*reader, path, kNow);
  ASSERT_TRUE(result.ok) << result.error;
  EXPECT_EQ(RowCount(result.path), 3);
}

TEST(DbRecovery, ScheduledRestoreIsAppliedBeforeOpen) {
  ScopedDir dir;
  const std::string path = dir.db();
  {
    std::unique_ptr<Database> db = MakeDb(path, 2);
    ASSERT_TRUE(CreateBackup(*db, path, kNow).ok);
    db->Execute("INSERT INTO items(v) VALUES ('later');");
  }
  const std::vector<BackupFile> backups = ListBackups(path);
  ASSERT_EQ(backups.size(), 1u);
  std::string error;
  ASSERT_TRUE(ScheduleRestore(path, backups[0].path, &error)) << error;
  EXPECT_TRUE(HasPendingRestore(path));
  EXPECT_EQ(RowCount(path), 3);  // Nothing changes until the next open.
  EXPECT_EQ(ApplyPendingRestore(path, kNow + 1000, &error), RestoreOutcome::kRestored) << error;
  EXPECT_FALSE(HasPendingRestore(path));
  EXPECT_EQ(RowCount(path), 2);
  // The replaced file was kept, not deleted.
  EXPECT_TRUE(fs::exists(BackupDirFor(path) + "/" + kDamagedDirName + "/" +
                         BackupFileName("items", kNow + 1000)));
  EXPECT_EQ(ApplyPendingRestore(path, kNow, &error), RestoreOutcome::kNone);
}

TEST(DbRecovery, ScheduleRestoreRefusesDamagedBackup) {
  ScopedDir dir;
  const std::string path = dir.db();
  MakeDb(path, 1);
  const std::string bad = dir.db("bad.db");
  WriteGarbage(bad);
  std::string error;
  EXPECT_FALSE(ScheduleRestore(path, bad, &error));
  EXPECT_FALSE(HasPendingRestore(path));
  EXPECT_TRUE(CancelRestore(path));
}

TEST(DbRecovery, DamagedFilesAreKeptTwoPerDatabase) {
  ScopedDir dir;
  const std::string path = dir.db();
  for (int i = 0; i < 4; ++i) {
    WriteGarbage(path);
    std::ofstream(path + "-wal") << "wal";
    std::string error;
    ASSERT_TRUE(QuarantineDamaged(path, kNow + i * 1000, &error)) << error;
    EXPECT_FALSE(fs::exists(path));
    EXPECT_FALSE(fs::exists(path + "-wal"));
  }
  int kept = 0;
  for (const auto& e : fs::directory_iterator(BackupDirFor(path) + "/" + kDamagedDirName)) {
    int64_t t = 0;
    if (ParseBackupFileName(e.path().filename().string(), "items", &t)) {
      ++kept;
      EXPECT_GE(t, kNow + 2000);
    }
  }
  EXPECT_EQ(kept, static_cast<int>(kDamagedKept));
}

// Privacy: deleting history also deletes the copies that still hold it.
TEST(DbRecovery, DeleteBackupsRemovesCopiesOfOneDatabaseOnly) {
  ScopedDir dir;
  const std::string path = dir.db("history.db");
  const std::string other = dir.db("bookmarks.db");
  {
    std::unique_ptr<Database> h = MakeDb(path, 1);
    std::unique_ptr<Database> b = MakeDb(other, 1);
    ASSERT_TRUE(CreateBackup(*h, path, kNow).ok);
    ASSERT_TRUE(CreateBackup(*h, path, kNow + 1000).ok);
    ASSERT_TRUE(CreateBackup(*b, other, kNow).ok);
  }
  fs::create_directories(BackupDirFor(path) + "/" + kDamagedDirName);
  std::ofstream(BackupDirFor(path) + "/" + kDamagedDirName + "/" + BackupFileName("history", kNow)) << "x";
  std::ofstream(BackupDirFor(path) + "/" + kDamagedDirName + "/" + BackupFileName("history", kNow) + "-wal") << "x";
  EXPECT_EQ(DeleteBackups(path), 4);
  EXPECT_TRUE(ListBackups(path).empty());
  EXPECT_EQ(ListBackups(other).size(), 1u);
  EXPECT_TRUE(fs::exists(path));  // The database itself stays.
}

TEST(DbRecovery, WorkerRestoresDamagedFileFromNewestGoodBackup) {
  ScopedDir dir;
  const std::string path = dir.db();
  {
    std::unique_ptr<Database> db = MakeDb(path, 4);
    ASSERT_TRUE(CreateBackup(*db, path, kNow - 86400000LL).ok);
  }
  // The newest backup is itself damaged: the worker must skip it.
  WriteGarbage(BackupDirFor(path) + "/" + BackupFileName("items", kNow));
  WriteGarbage(path);
  fs::remove(path + "-wal");
  fs::remove(path + "-shm");

  DbWorker worker(path, kSchema);
  int64_t rows = -1;
  worker.Post([&](Database& db) {
    auto s = db.Prepare("SELECT COUNT(*) FROM items;");
    if (s && s->Step()) rows = s->ColumnInt64(0);
  });
  worker.Flush();
  EXPECT_TRUE(worker.healthy());
  EXPECT_EQ(worker.state(), DbState::kOk);
  EXPECT_EQ(rows, 4);
  DbHealth health;
  ASSERT_TRUE(HealthRegistry::Get().Find(path, &health));
  EXPECT_TRUE(health.auto_restored);
  EXPECT_EQ(health.restored_from_ms, kNow - 86400000LL);
  worker.Shutdown();
  EXPECT_FALSE(HealthRegistry::Get().Find(path, nullptr));  // Closed.
}

TEST(DbRecovery, WorkerWithoutBackupReportsDamageAndStaysUsable) {
  ScopedDir dir;
  const std::string path = dir.db();
  WriteGarbage(path);
  DbWorker worker(path, kSchema);
  bool ran = false;
  worker.Post([&](Database& db) {
    ran = true;
    EXPECT_EQ(db.Prepare("SELECT COUNT(*) FROM items;"), nullptr);  // Placeholder.
  });
  worker.Flush();
  EXPECT_TRUE(ran);
  EXPECT_FALSE(worker.healthy());
  EXPECT_TRUE(worker.failed());
  EXPECT_EQ(worker.state(), DbState::kDamaged);
  EXPECT_TRUE(fs::exists(path));  // Never deleted or moved without a backup.
}

TEST(DbRecovery, NewerSchemaIsLeftAlone) {
  ScopedDir dir;
  const std::string path = dir.db();
  {
    std::unique_ptr<Database> db = MakeDb(path, 1);
    ASSERT_TRUE(CreateBackup(*db, path, kNow).ok);
    db->Execute("PRAGMA user_version = 99;");
  }
  DbWorker worker(path, kSchema);
  worker.Flush();
  EXPECT_EQ(worker.state(), DbState::kNewer);
  worker.Shutdown();
  // Not "restored" over: the newer file is untouched.
  std::unique_ptr<Database> db = Database::Open(path);
  ASSERT_TRUE(db);
  EXPECT_EQ(db->SchemaVersion(), 99);
}

// ------------------------------------------------------------- disk full

TEST(DbErrors, ClassifiesResultCodes) {
  EXPECT_EQ(ClassifyError(0), ErrorClass::kNone);
  EXPECT_EQ(ClassifyError(13), ErrorClass::kFull);         // SQLITE_FULL
  EXPECT_EQ(ClassifyError(11), ErrorClass::kCorrupt);      // SQLITE_CORRUPT
  EXPECT_EQ(ClassifyError(26), ErrorClass::kCorrupt);      // SQLITE_NOTADB
  EXPECT_EQ(ClassifyError(267), ErrorClass::kCorrupt);     // SQLITE_CORRUPT_VTAB
  EXPECT_EQ(ClassifyError(5), ErrorClass::kBusy);          // SQLITE_BUSY
  EXPECT_EQ(ClassifyError(778), ErrorClass::kIo);          // SQLITE_IOERR_WRITE
  EXPECT_EQ(ClassifyError(14), ErrorClass::kIo);           // SQLITE_CANTOPEN
  EXPECT_EQ(ClassifyError(8), ErrorClass::kReadOnly);      // SQLITE_READONLY
  EXPECT_EQ(ClassifyError(19), ErrorClass::kOther);        // SQLITE_CONSTRAINT
  EXPECT_STREQ(ErrorClassName(ErrorClass::kFull), "full");
}

TEST(DbErrors, FullDiskFailsCleanlyAndRecovers) {
  ScopedDir dir;
  const std::string path = dir.db();
  std::unique_ptr<Database> db = MakeDb(path, 3);
  std::vector<int> codes;
  db->SetErrorObserver([&](int code) { codes.push_back(code); });
  ASSERT_TRUE(db->SetSizeLimitForTesting(true));
  const std::string big(64 * 1024, 'x');
  bool failed = false;
  for (int i = 0; i < 4 && !failed; ++i) {
    Transaction tx(*db);
    auto s = db->Prepare("INSERT INTO items(v) VALUES (?);");
    failed = !(s && s->Bind(1, big).Run() && tx.Commit());
  }
  EXPECT_TRUE(failed);
  EXPECT_TRUE(db->full());
  EXPECT_EQ(db->LastErrorClass(), ErrorClass::kFull);
  ASSERT_FALSE(codes.empty());
  EXPECT_EQ(ClassifyError(codes.front()), ErrorClass::kFull);
  // Nothing half-written; the connection is not stuck in a transaction.
  EXPECT_TRUE(db->QuickCheck());
  EXPECT_EQ(RowCount(path), 3);
  ASSERT_TRUE(db->SetSizeLimitForTesting(false));
  auto s = db->Prepare("INSERT INTO items(v) VALUES (?);");
  ASSERT_TRUE(s && s->Bind(1, big).Run());
  EXPECT_FALSE(db->full());
  EXPECT_EQ(codes.back(), 0);  // "Room again" reported.
  EXPECT_EQ(RowCount(path), 4);
}

TEST(DbErrors, WorkerRetriesWritesAfterTheDiskHasRoom) {
  ScopedDir dir;
  const std::string path = dir.db();
  MakeDb(path, 1).reset();
  DbWorker::SetRetryDelayForTesting(std::chrono::milliseconds(100));
  DbWorker worker(path, kSchema);
  worker.Flush();
  std::vector<HealthChange> changes;
  std::mutex mutex;
  const int listener = HealthRegistry::Get().AddListener([&](HealthChange c, const DbHealth& h) {
    if (h.path != HealthRegistry::Normalize(path)) return;
    std::lock_guard<std::mutex> lock(mutex);
    changes.push_back(c);
  });
  DbWorker::SetSizeLimitForTesting("items.db", true);
  const std::string big(64 * 1024, 'z');
  for (int i = 0; i < 3; ++i) {
    // The same key: only the newest pending write is kept.
    worker.PostWrite("state", [big, i](Database& db) {
      auto s = db.Prepare("INSERT OR REPLACE INTO items(id, v) VALUES (100, ?);");
      return s && s->Bind(1, big + std::to_string(i)).Run();
    });
  }
  worker.Flush();
  EXPECT_EQ(worker.pending_writes(), 1u);
  DbWorker::SetSizeLimitForTesting("items.db", false);
  worker.Post([](Database&) {});  // Applies the lifted cap.
  for (int i = 0; i < 50 && worker.pending_writes() > 0; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  EXPECT_EQ(worker.pending_writes(), 0u);
  worker.Shutdown();
  HealthRegistry::Get().RemoveListener(listener);
  DbWorker::SetRetryDelayForTesting(std::chrono::milliseconds(30000));
  std::unique_ptr<Database> db = Database::OpenReadOnly(path);
  auto s = db->Prepare("SELECT v FROM items WHERE id = 100;");
  ASSERT_TRUE(s && s->Step());
  EXPECT_EQ(s->ColumnText(0), big + "2");
  EXPECT_TRUE(db->QuickCheck());
  std::lock_guard<std::mutex> lock(mutex);
  ASSERT_GE(changes.size(), 2u);
  EXPECT_EQ(changes.front(), HealthChange::kDiskFull);
  EXPECT_EQ(std::count(changes.begin(), changes.end(), HealthChange::kDiskFull), 1);
  EXPECT_NE(std::find(changes.begin(), changes.end(), HealthChange::kDiskOk), changes.end());
}

TEST(DbHealthRegistry, NotifiesTransitionsOnce) {
  HealthRegistry registry;
  std::vector<HealthChange> changes;
  registry.AddListener([&](HealthChange c, const DbHealth&) { changes.push_back(c); });
  DbHealth h;
  h.path = "C:\\p\\Default\\Veyra\\a.db";
  registry.ReportOpened(h);
  registry.ReportError("C:/p/Default/Veyra/a.db", 13);
  registry.ReportError("C:/p/Default/Veyra/a.db", 13);
  registry.ReportError("C:/p/Default/Veyra/a.db", 19);  // Ordinary SQL error: ignored.
  registry.ReportDiskOk("C:/p/Default/Veyra/a.db");
  registry.ReportDiskOk("C:/p/Default/Veyra/a.db");
  registry.ReportDamaged("C:/p/Default/Veyra/a.db", "bad page");
  registry.ReportError("C:/p/Default/Veyra/a.db", 11);
  registry.ReportError("C:/p/Other/x.db", 13);  // Unknown database.
  EXPECT_EQ(changes, (std::vector<HealthChange>{HealthChange::kOpened, HealthChange::kDiskFull,
                                                HealthChange::kDiskOk, HealthChange::kDamaged}));
  ASSERT_EQ(registry.Snapshot("C:/p/Default/").size(), 1u);
  EXPECT_EQ(registry.Snapshot("C:/p/Default/")[0].state, DbState::kDamaged);
  EXPECT_TRUE(registry.Snapshot("C:/p/Other/").empty());
  registry.ReportClosed("C:/p/Default/Veyra/a.db");
  EXPECT_EQ(changes.back(), HealthChange::kClosed);
  EXPECT_TRUE(registry.Snapshot().empty());
}

}  // namespace
}  // namespace veyra::db
