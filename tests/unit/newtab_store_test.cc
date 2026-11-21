// Covers: NTP-003 (config and pinned tiles storage), ARC-020 (migrations)

#include "app/features/newtab/core/newtab_store.h"

#include <filesystem>
#include <string>

#include "app/features/newtab/core/shortcut_url.h"
#include "app/services/db/db_worker.h"
#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::newtab;
using veyra::db::Database;

namespace {

std::unique_ptr<Database> OpenMigrated() {
  auto db = Database::Open(":memory:");
  EXPECT_TRUE(db);
  std::string error;
  EXPECT_TRUE(db->Migrate(Migrations(), &error)) << error;
  return db;
}

std::vector<std::string> Urls(Database& db) {
  std::vector<std::string> out;
  for (const auto& s : ListShortcuts(db)) out.push_back(s.url);
  return out;
}

void ExpectContiguous(Database& db) {
  const auto list = ListShortcuts(db);
  for (size_t i = 0; i < list.size(); ++i) EXPECT_EQ(list[i].position, static_cast<int>(i));
}

}  // namespace

TEST(NewtabStore, ConfigDefaultsAndSave) {
  auto db = OpenMigrated();
  EXPECT_EQ(LoadConfig(*db), DefaultConfig());

  ConfigPatch patch = {{"style", ConfigValue(std::string("clock"))},
                       {"clock.rows", ConfigValue(int64_t{3})},
                       {"clock24h", ConfigValue(false)},
                       {"greetingName", ConfigValue(std::string("Ada"))}};
  ASSERT_TRUE(ValidatePatch(patch, nullptr));
  ASSERT_TRUE(SaveConfig(*db, patch));
  Config config = LoadConfig(*db);
  EXPECT_EQ(std::get<std::string>(config.at("style")), "clock");
  EXPECT_EQ(std::get<int64_t>(config.at("clock.rows")), 3);
  EXPECT_FALSE(std::get<bool>(config.at("clock24h")));
  EXPECT_EQ(std::get<std::string>(config.at("greetingName")), "Ada");
  EXPECT_EQ(std::get<int64_t>(config.at("search.rows")), 2);  // Untouched default.

  // Overwrite one key.
  ASSERT_TRUE(SaveConfig(*db, {{"style", ConfigValue(std::string("minimal"))}}));
  EXPECT_EQ(std::get<std::string>(LoadConfig(*db).at("style")), "minimal");
  // Unknown keys are refused (and nothing is written).
  EXPECT_FALSE(SaveConfig(*db, {{"style", ConfigValue(std::string("search"))},
                                {"bogus", ConfigValue(true)}}));
  EXPECT_EQ(std::get<std::string>(LoadConfig(*db).at("style")), "minimal");
}

TEST(NewtabStore, CorruptStoredValuesFallBackToDefaults) {
  auto db = OpenMigrated();
  ASSERT_TRUE(db->Execute(
      "INSERT INTO config(key, value) VALUES ('search.rows', 'many'), "
      "('style', 'neon'), ('old.key', '1'), ('clock.seconds', '1');"));
  Config config = LoadConfig(*db);
  EXPECT_EQ(std::get<int64_t>(config.at("search.rows")), 2);
  EXPECT_EQ(std::get<std::string>(config.at("style")), "search");
  EXPECT_TRUE(std::get<bool>(config.at("clock.seconds")));
}

TEST(NewtabStore, AddListUpdateRemove) {
  auto db = OpenMigrated();
  ShortcutResult a = AddShortcut(*db, "GitHub", "github.com");
  ASSERT_EQ(a.error, StoreError::kNone);
  EXPECT_EQ(a.shortcut.url, "https://github.com/");
  EXPECT_EQ(a.shortcut.title, "GitHub");
  EXPECT_EQ(a.shortcut.position, 0);
  ShortcutResult b = AddShortcut(*db, "", "https://example.com/docs");
  ASSERT_EQ(b.error, StoreError::kNone);
  EXPECT_EQ(Urls(*db), (std::vector<std::string>{"https://github.com/",
                                                 "https://example.com/docs"}));

  // Insert at the front.
  ShortcutResult c = AddShortcut(*db, "Mail", "https://mail.example.com", 0);
  ASSERT_EQ(c.error, StoreError::kNone);
  EXPECT_EQ(c.shortcut.position, 0);
  EXPECT_EQ(Urls(*db).front(), "https://mail.example.com/");
  ExpectContiguous(*db);

  // Invalid and duplicate URLs.
  EXPECT_EQ(AddShortcut(*db, "x", "javascript:alert(1)").error, StoreError::kInvalid);
  EXPECT_EQ(AddShortcut(*db, "x", "HTTPS://GITHUB.COM").error, StoreError::kDuplicate);

  // Update title only, then URL only.
  ShortcutResult u = UpdateShortcut(*db, b.shortcut.id, std::string_view("Docs"), std::nullopt);
  ASSERT_EQ(u.error, StoreError::kNone);
  EXPECT_EQ(u.shortcut.title, "Docs");
  EXPECT_EQ(u.shortcut.url, "https://example.com/docs");
  u = UpdateShortcut(*db, b.shortcut.id, std::nullopt, std::string_view("example.org"));
  ASSERT_EQ(u.error, StoreError::kNone);
  EXPECT_EQ(u.shortcut.url, "https://example.org/");
  EXPECT_EQ(u.shortcut.title, "Docs");
  // Same URL as itself is fine; another shortcut's URL is a duplicate.
  EXPECT_EQ(UpdateShortcut(*db, b.shortcut.id, std::nullopt, std::string_view("example.org")).error,
            StoreError::kNone);
  EXPECT_EQ(UpdateShortcut(*db, b.shortcut.id, std::nullopt, std::string_view("github.com")).error,
            StoreError::kDuplicate);
  EXPECT_EQ(UpdateShortcut(*db, b.shortcut.id, std::nullopt, std::string_view("file:///x")).error,
            StoreError::kInvalid);
  EXPECT_EQ(UpdateShortcut(*db, 9999, std::string_view("x"), std::nullopt).error,
            StoreError::kNotFound);

  // Remove keeps positions contiguous.
  EXPECT_EQ(RemoveShortcut(*db, c.shortcut.id), StoreError::kNone);
  EXPECT_EQ(RemoveShortcut(*db, c.shortcut.id), StoreError::kNotFound);
  EXPECT_EQ(Urls(*db), (std::vector<std::string>{"https://github.com/", "https://example.org/"}));
  ExpectContiguous(*db);
}

TEST(NewtabStore, MoveClampsAndReorders) {
  auto db = OpenMigrated();
  std::vector<int64_t> ids;
  for (const char* host : {"a.com", "b.com", "c.com", "d.com"}) {
    ids.push_back(AddShortcut(*db, host, host).shortcut.id);
  }
  EXPECT_EQ(MoveShortcut(*db, ids[0], 2), StoreError::kNone);
  EXPECT_EQ(Urls(*db), (std::vector<std::string>{"https://b.com/", "https://c.com/",
                                                 "https://a.com/", "https://d.com/"}));
  EXPECT_EQ(MoveShortcut(*db, ids[3], -5), StoreError::kNone);
  EXPECT_EQ(Urls(*db).front(), "https://d.com/");
  EXPECT_EQ(MoveShortcut(*db, ids[3], 1000), StoreError::kNone);
  EXPECT_EQ(Urls(*db).back(), "https://d.com/");
  EXPECT_EQ(MoveShortcut(*db, 12345, 0), StoreError::kNotFound);
  ExpectContiguous(*db);
}

TEST(NewtabStore, EnforcesLimit) {
  auto db = OpenMigrated();
  for (size_t i = 0; i < kMaxShortcuts; ++i) {
    ASSERT_EQ(AddShortcut(*db, "", "site" + std::to_string(i) + ".example").error,
              StoreError::kNone);
  }
  EXPECT_EQ(AddShortcut(*db, "", "one-more.example").error, StoreError::kFull);
  EXPECT_EQ(ListShortcuts(*db).size(), kMaxShortcuts);
}

TEST(NewtabStore, PersistsAcrossReopenOnWorker) {
  const auto path = std::filesystem::temp_directory_path() /
                    ("veyra_newtab_test_" + std::to_string(::testing::UnitTest::GetInstance()->random_seed()) + ".db");
  std::filesystem::remove(path);
  {
    veyra::db::DbWorker worker(path.string(), Migrations());
    worker.Post([](Database& db) {
      AddShortcut(db, "Veyra", "https://example.com/veyra");
      SaveConfig(db, {{"style", ConfigValue(std::string("clock"))}});
    });
    worker.Flush();
    EXPECT_TRUE(worker.healthy());
  }
  {
    veyra::db::DbWorker worker(path.string(), Migrations());
    std::vector<Shortcut> list;
    Config config;
    worker.Post([&](Database& db) {
      list = ListShortcuts(db);
      config = LoadConfig(db);
    });
    worker.Flush();
    ASSERT_EQ(list.size(), 1u);
    EXPECT_EQ(list[0].title, "Veyra");
    EXPECT_EQ(std::get<std::string>(config.at("style")), "clock");
  }
  std::error_code ec;
  std::filesystem::remove(path, ec);
  std::filesystem::remove(path.string() + "-wal", ec);
  std::filesystem::remove(path.string() + "-shm", ec);
}
