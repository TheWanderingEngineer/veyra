// Covers: ARC-020, REL-001

#include "app/services/db/database.h"

#include "tests/gtest/include/gtest/gtest.h"

using veyra::db::Database;
using veyra::db::Migration;
using veyra::db::Transaction;

namespace {

std::unique_ptr<Database> OpenMemory() {
  std::string error;
  auto db = Database::Open(":memory:", &error);
  EXPECT_TRUE(db) << error;
  return db;
}

const std::vector<Migration> kMigrations = {
    {1, "CREATE TABLE item (id INTEGER PRIMARY KEY, name TEXT NOT NULL);"},
    {2, "ALTER TABLE item ADD COLUMN note TEXT;"},
};

}  // namespace

TEST(Database, MigratesInOrderAndRecordsVersion) {
  auto db = OpenMemory();
  std::string error;
  ASSERT_TRUE(db->Migrate(kMigrations, &error)) << error;
  EXPECT_EQ(db->SchemaVersion(), 2);
  // Re-running is a no-op.
  ASSERT_TRUE(db->Migrate(kMigrations, &error)) << error;
  EXPECT_EQ(db->SchemaVersion(), 2);
}

TEST(Database, RefusesNewerSchema) {
  auto db = OpenMemory();
  ASSERT_TRUE(db->Execute("PRAGMA user_version = 99;"));
  std::string error;
  EXPECT_FALSE(db->Migrate(kMigrations, &error));
  EXPECT_NE(error.find("newer"), std::string::npos);
}

TEST(Database, FailedMigrationRollsBack) {
  auto db = OpenMemory();
  std::vector<Migration> bad = {kMigrations[0], {2, "THIS IS NOT SQL;"}};
  EXPECT_FALSE(db->Migrate(bad));
  EXPECT_EQ(db->SchemaVersion(), 1);  // Version 1 committed, 2 rolled back.
}

TEST(Database, StatementsBindAndRead) {
  auto db = OpenMemory();
  ASSERT_TRUE(db->Migrate(kMigrations));
  auto insert = db->Prepare("INSERT INTO item(name, note) VALUES (?, ?);");
  ASSERT_TRUE(insert);
  ASSERT_TRUE(insert->Bind(1, "alpha").BindNull(2).Run());
  insert->Reset();
  ASSERT_TRUE(insert->Bind(1, std::string_view("\xD9\x85 beta")).Bind(2, "n").Run());
  EXPECT_EQ(db->LastInsertRowId(), 2);

  auto select = db->Prepare("SELECT id, name, note FROM item ORDER BY id;");
  ASSERT_TRUE(select->Step());
  EXPECT_EQ(select->ColumnInt64(0), 1);
  EXPECT_EQ(select->ColumnText(1), "alpha");
  EXPECT_TRUE(select->ColumnIsNull(2));
  ASSERT_TRUE(select->Step());
  EXPECT_EQ(select->ColumnText(1), "\xD9\x85 beta");
  EXPECT_FALSE(select->Step());
  EXPECT_TRUE(select->ok());
}

TEST(Database, TransactionRollsBackUnlessCommitted) {
  auto db = OpenMemory();
  ASSERT_TRUE(db->Migrate(kMigrations));
  {
    Transaction tx(*db);
    ASSERT_TRUE(db->Execute("INSERT INTO item(name) VALUES ('temp');"));
  }  // No commit.
  auto count = db->Prepare("SELECT COUNT(*) FROM item;");
  ASSERT_TRUE(count->Step());
  EXPECT_EQ(count->ColumnInt(0), 0);
}

TEST(Database, ForeignKeysAndFts5Available) {
  auto db = OpenMemory();
  ASSERT_TRUE(db->Execute(
      "CREATE TABLE p(id INTEGER PRIMARY KEY);"
      "CREATE TABLE c(id INTEGER PRIMARY KEY, p INTEGER REFERENCES p(id));"));
  EXPECT_FALSE(db->Execute("INSERT INTO c(p) VALUES (42);"));  // FK enforced.
  ASSERT_TRUE(db->Execute("CREATE VIRTUAL TABLE t USING fts5(title);"));
  ASSERT_TRUE(db->Execute("INSERT INTO t(title) VALUES ('veyra browser');"));
  auto q = db->Prepare("SELECT COUNT(*) FROM t WHERE t MATCH 'brow*';");
  ASSERT_TRUE(q->Step());
  EXPECT_EQ(q->ColumnInt(0), 1);
  EXPECT_TRUE(db->CheckIntegrity());
}
