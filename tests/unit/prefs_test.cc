// Covers: UI-020 (settings store)

#include "app/services/prefs/prefs.h"

#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::prefs {
namespace {

std::filesystem::path TempDb() {
  const auto stamp =
      std::chrono::steady_clock::now().time_since_epoch().count();
  return std::filesystem::temp_directory_path() /
         ("veyra_prefs_test_" + std::to_string(stamp) + ".db");
}

void RemoveDb(const std::filesystem::path& path) {
  std::error_code ec;
  for (const char* suffix : {"", "-wal", "-shm"}) {
    std::filesystem::remove(path.string() + suffix, ec);
  }
}

TEST(PrefsTest, DefaultsAndTypedGetters) {
  Prefs prefs;
  prefs.Register("a.flag", true);
  prefs.Register("a.count", int64_t{7});
  prefs.Register("a.name", std::string("x"));
  EXPECT_TRUE(prefs.GetBool("a.flag"));
  EXPECT_EQ(prefs.GetInt("a.count"), 7);
  EXPECT_EQ(prefs.GetString("a.name"), "x");
  // Unknown key or wrong type: zero value.
  EXPECT_FALSE(prefs.GetBool("missing"));
  EXPECT_EQ(prefs.GetInt("a.name"), 0);
  EXPECT_EQ(prefs.Find("missing"), nullptr);
}

TEST(PrefsTest, SetRejectsUnknownKeysAndWrongTypes) {
  Prefs prefs;
  prefs.Register("a.count", int64_t{1});
  EXPECT_FALSE(prefs.Set("a.other", int64_t{2}));
  EXPECT_FALSE(prefs.Set("a.count", std::string("2")));
  EXPECT_FALSE(prefs.Set("a.count", true));
  EXPECT_EQ(prefs.GetInt("a.count"), 1);
  EXPECT_TRUE(prefs.Set("a.count", int64_t{2}));
  EXPECT_EQ(prefs.GetInt("a.count"), 2);
}

TEST(PrefsTest, ObserversSeeEffectiveChangesOnly) {
  Prefs prefs;
  prefs.Register("t.theme", std::string("system"));
  std::vector<std::string> seen;
  const int id = prefs.AddObserver([&](const std::string& key) { seen.push_back(key); });
  EXPECT_TRUE(prefs.Set("t.theme", std::string("system")));  // No change.
  EXPECT_TRUE(prefs.Set("t.theme", std::string("dark")));
  EXPECT_TRUE(prefs.Reset("t.theme"));
  EXPECT_TRUE(prefs.Reset("t.theme"));  // Already default.
  ASSERT_EQ(seen.size(), 2u);
  EXPECT_EQ(seen[0], "t.theme");
  prefs.RemoveObserver(id);
  prefs.Set("t.theme", std::string("light"));
  EXPECT_EQ(seen.size(), 2u);
}

TEST(PrefsTest, ReRegisteringKeepsValue) {
  Prefs prefs;
  prefs.Register("a.n", int64_t{1});
  prefs.Set("a.n", int64_t{5});
  prefs.Register("a.n", int64_t{1});
  prefs.Register("a.n", std::string("wrong type ignored"));
  EXPECT_EQ(prefs.GetInt("a.n"), 5);
}

TEST(PrefsTest, PersistsAcrossLoads) {
  const auto path = TempDb();
  {
    Prefs prefs;
    prefs.Load(path.string());
    prefs.Register("d.dir", std::string());
    prefs.Register("d.ask", false);
    prefs.Register("d.count", int64_t{0});
    prefs.Register("d.reset", int64_t{3});
    EXPECT_TRUE(prefs.Set("d.dir", std::string("C:\\Downloads \xE2\x9C\x93")));
    EXPECT_TRUE(prefs.Set("d.ask", true));
    EXPECT_TRUE(prefs.Set("d.count", int64_t{-42}));
    EXPECT_TRUE(prefs.Set("d.reset", int64_t{9}));
    EXPECT_TRUE(prefs.Reset("d.reset"));
    prefs.Shutdown();
  }
  {
    Prefs prefs;
    prefs.Load(path.string());
    // Loaded before registration: stored values apply on Register.
    prefs.Register("d.dir", std::string());
    prefs.Register("d.ask", false);
    prefs.Register("d.reset", int64_t{3});
    // Stored as int, registered as string: the default wins.
    prefs.Register("d.count", std::string("default"));
    EXPECT_EQ(prefs.GetString("d.dir"), "C:\\Downloads \xE2\x9C\x93");
    EXPECT_TRUE(prefs.GetBool("d.ask"));
    EXPECT_EQ(prefs.GetInt("d.reset"), 3);
    EXPECT_EQ(prefs.GetString("d.count"), "default");
    prefs.Shutdown();
  }
  RemoveDb(path);
}

// Covers: ONB-001 (a brand-new profile is told apart from one that existed before: the welcome page)
TEST(PrefsTest, WasNewOnlyWhenTheDatabaseIsCreated) {
  const auto path = TempDb();
  {
    Prefs prefs;
    EXPECT_FALSE(prefs.WasNew());  // Before Load.
    prefs.Load(path.string());
    EXPECT_TRUE(prefs.WasNew());
    prefs.Shutdown();
  }
  {
    Prefs prefs;
    prefs.Load(path.string());  // The file exists now, even with no rows.
    EXPECT_FALSE(prefs.WasNew());
    prefs.Shutdown();
  }
  Prefs memory;
  memory.Load(":memory:");
  EXPECT_TRUE(memory.WasNew());
  memory.Shutdown();
  RemoveDb(path);
}

TEST(PrefsTest, AllIsSorted) {
  Prefs prefs;
  prefs.Register("b", true);
  prefs.Register("a", int64_t{1});
  const auto all = prefs.All();
  ASSERT_EQ(all.size(), 2u);
  EXPECT_EQ(all[0].first, "a");
  EXPECT_EQ(all[1].first, "b");
}

}  // namespace
}  // namespace veyra::prefs
