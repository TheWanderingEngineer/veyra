// Covers: PRF-001, PRF-002, PRF-003, PRF-007 (profile list storage)

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "app/services/prefs/prefs.h"
#include "app/services/profiles/profile_store.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::profiles {
namespace {

std::filesystem::path TempDir() {
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  std::filesystem::path dir = std::filesystem::temp_directory_path() /
                              ("veyra_profiles_test_" + std::to_string(stamp));
  std::filesystem::create_directories(dir);
  return dir;
}

struct ScopedDir {
  std::filesystem::path path = TempDir();
  ~ScopedDir() {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
  }
  std::string db() const { return (path / "profiles.db").string(); }
};

auto NoDirs() {
  return [](const std::string&) { return false; };
}

std::vector<std::string> Names(const ProfileStore& store) {
  std::vector<std::string> out;
  for (const Profile& p : store.profiles()) out.push_back(p.name);
  return out;
}

TEST(ProfilesStore, StartsWithDefault) {
  ProfileStore store;
  ASSERT_TRUE(store.Load(":memory:", 1000));
  ASSERT_EQ(store.profiles().size(), 1u);
  const Profile& def = store.profiles().front();
  EXPECT_EQ(def.id, kDefaultProfileId);
  EXPECT_TRUE(def.is_default());
  EXPECT_EQ(def.dir, "Default");
  EXPECT_EQ(def.name, "Default");
  EXPECT_EQ(def.color, "indigo");
  EXPECT_FALSE(store.picker_at_startup());
  EXPECT_FALSE(store.keep_running_without_windows());  // Closing the last window quits.
  EXPECT_TRUE(store.open_profiles().empty());
}

TEST(ProfilesStore, CreateRenameRecolor) {
  ProfileStore store;
  store.Load(":memory:", 1000);
  Profile work;
  ASSERT_EQ(store.Create("Work", "", "", 2000, NoDirs(), &work), Error::kNone);
  EXPECT_EQ(work.id, 2);
  EXPECT_EQ(work.dir, "Profile-work");
  EXPECT_EQ(work.color, "blue");  // First unused palette color.
  EXPECT_EQ(work.created_at_ms, 2000);
  Profile unnamed;
  ASSERT_EQ(store.Create("", "red", "\xF0\x9F\x98\x80", 3000, NoDirs(), &unnamed), Error::kNone);
  EXPECT_EQ(unnamed.name, "Profile 3");
  EXPECT_EQ(unnamed.color, "red");
  EXPECT_EQ(unnamed.avatar, "\xF0\x9F\x98\x80");

  EXPECT_EQ(store.Create("work", "", "", 0, NoDirs(), nullptr), Error::kDuplicateName);
  EXPECT_EQ(store.Create("x", "purple", "", 0, NoDirs(), nullptr), Error::kInvalidColor);
  EXPECT_EQ(store.Create("x", "", "A", 0, NoDirs(), nullptr), Error::kInvalidAvatar);
  EXPECT_EQ(store.Create("\n", "", "", 0, NoDirs(), nullptr), Error::kInvalidName);

  EXPECT_EQ(store.Update(2, "Job", std::nullopt, std::nullopt), Error::kNone);
  EXPECT_EQ(store.Find(2)->name, "Job");
  EXPECT_EQ(store.Find(2)->dir, "Profile-work");  // Directory never changes.
  EXPECT_EQ(store.Update(2, "default", std::nullopt, std::nullopt), Error::kDuplicateName);
  EXPECT_EQ(store.Update(2, "JOB", std::nullopt, std::nullopt), Error::kNone);  // Own name.
  EXPECT_EQ(store.Update(2, std::nullopt, "teal", ""), Error::kNone);
  EXPECT_EQ(store.Find(2)->color, "teal");
  EXPECT_EQ(store.Update(2, std::nullopt, "nope", std::nullopt), Error::kInvalidColor);
  EXPECT_EQ(store.Update(99, "x", std::nullopt, std::nullopt), Error::kNotFound);
  EXPECT_EQ(store.Update(kDefaultProfileId, "Personal", "green", std::nullopt), Error::kNone);
  EXPECT_EQ(store.FindByNameOrDir("personal")->id, kDefaultProfileId);
  EXPECT_EQ(store.FindByNameOrDir("Default")->id, kDefaultProfileId);  // By dir.
  EXPECT_EQ(store.FindByNameOrDir("profile-WORK")->id, 2);
  EXPECT_EQ(store.FindByNameOrDir("missing"), nullptr);
}

TEST(ProfilesStore, DirectoriesOnDiskAreNotReused) {
  ProfileStore store;
  store.Load(":memory:", 0);
  Profile p;
  ASSERT_EQ(store.Create("Work", "", "", 0,
                         [](const std::string& d) { return d == "Profile-work"; }, &p),
            Error::kNone);
  EXPECT_EQ(p.dir, "Profile-work-2");
}

TEST(ProfilesStore, ReorderAndDelete) {
  ProfileStore store;
  store.Load(":memory:", 0);
  store.Create("A", "", "", 0, NoDirs(), nullptr);
  store.Create("B", "", "", 0, NoDirs(), nullptr);
  EXPECT_EQ(Names(store), (std::vector<std::string>{"Default", "A", "B"}));
  EXPECT_EQ(store.Reorder({3, 1, 2}), Error::kNone);
  EXPECT_EQ(Names(store), (std::vector<std::string>{"B", "Default", "A"}));
  EXPECT_EQ(store.Reorder({3, 1}), Error::kInvalidOrder);
  EXPECT_EQ(store.Reorder({3, 1, 1}), Error::kInvalidOrder);
  EXPECT_EQ(store.Reorder({3, 1, 9}), Error::kInvalidOrder);

  EXPECT_EQ(store.Remove(kDefaultProfileId), Error::kIsDefault);
  EXPECT_EQ(store.Remove(42), Error::kNotFound);
  store.SetOpenProfiles({1, 2});
  EXPECT_EQ(store.Remove(2), Error::kNone);
  EXPECT_EQ(Names(store), (std::vector<std::string>{"B", "Default"}));
  EXPECT_EQ(store.pending_deletions(), (std::vector<std::string>{"Profile-a"}));
  EXPECT_EQ(store.open_profiles(), (std::vector<int64_t>{1}));
  // A pending directory is not handed to a new profile of the same name.
  Profile again;
  store.Create("A", "", "", 0, NoDirs(), &again);
  EXPECT_EQ(again.dir, "Profile-a-2");
  EXPECT_EQ(again.id, 4);  // Ids are never reused.
  store.ClearPendingDeletion("Profile-a");
  EXPECT_TRUE(store.pending_deletions().empty());
}

TEST(ProfilesStore, PersistsAcrossLoads) {
  ScopedDir dir;
  {
    ProfileStore store;
    ASSERT_TRUE(store.Load(dir.db(), 10));
    store.Create("Work", "green", "\xE2\x98\x85", 20, NoDirs(), nullptr);
    store.Create("Home", "", "", 30, NoDirs(), nullptr);
    store.Reorder({3, 2, 1});
    store.Touch(2, 99);
    store.SetPickerAtStartup(true);
    store.SetKeepRunningWithoutWindows(true);
    store.SetOpenProfiles({2, 3});
    store.Remove(3);
    store.Shutdown();
  }
  ProfileStore store;
  ASSERT_TRUE(store.Load(dir.db(), 50));
  EXPECT_FALSE(store.recovered_from_corruption());
  EXPECT_EQ(Names(store), (std::vector<std::string>{"Work", "Default"}));
  const Profile* work = store.Find(2);
  ASSERT_NE(work, nullptr);
  EXPECT_EQ(work->color, "green");
  EXPECT_EQ(work->avatar, "\xE2\x98\x85");
  EXPECT_EQ(work->created_at_ms, 20);
  EXPECT_EQ(work->last_used_ms, 99);
  EXPECT_TRUE(store.picker_at_startup());
  EXPECT_TRUE(store.keep_running_without_windows());
  EXPECT_EQ(store.open_profiles(), (std::vector<int64_t>{2}));
  EXPECT_EQ(store.pending_deletions(), (std::vector<std::string>{"Profile-home"}));
  Profile next;
  store.Create("Next", "", "", 0, NoDirs(), &next);
  EXPECT_EQ(next.id, 4);
}

TEST(ProfilesStore, RecoversFromCorruptedFile) {
  ScopedDir dir;
  {
    std::ofstream out(dir.db(), std::ios::binary);
    out << "this is not a sqlite database, just garbage bytes \x01\x02\x03";
    for (int i = 0; i < 200; ++i) out << "garbage";
  }
  ProfileStore store;
  EXPECT_TRUE(store.Load(dir.db(), 1234));
  EXPECT_TRUE(store.recovered_from_corruption());
  ASSERT_EQ(store.profiles().size(), 1u);
  EXPECT_TRUE(store.profiles().front().is_default());
  EXPECT_TRUE(std::filesystem::exists(dir.db() + ".corrupt-1234"));
  // The fresh file works.
  store.Create("Work", "", "", 0, NoDirs(), nullptr);
  store.Shutdown();
  ProfileStore again;
  EXPECT_TRUE(again.Load(dir.db(), 0));
  EXPECT_FALSE(again.recovered_from_corruption());
  EXPECT_EQ(again.profiles().size(), 2u);
}

// PRF-001: each profile has its own prefs store; a change in one never shows
// in another (FeatureHost::Prefs() returns the profile's store).
TEST(ProfilesStore, PrefsAreIsolatedPerProfile) {
  ScopedDir dir;
  const std::string a_path = (dir.path / "a.db").string();
  const std::string b_path = (dir.path / "b.db").string();
  {
    prefs::Prefs a;
    prefs::Prefs b;
    a.Load(a_path);
    b.Load(b_path);
    a.Register("search.engine", std::string("brave"));
    b.Register("search.engine", std::string("brave"));
    EXPECT_TRUE(b.Set("search.engine", std::string("duckduckgo")));
    EXPECT_EQ(a.GetString("search.engine"), "brave");
    EXPECT_EQ(b.GetString("search.engine"), "duckduckgo");
    a.Shutdown();
    b.Shutdown();
  }
  prefs::Prefs a;
  prefs::Prefs b;
  a.Load(a_path);
  b.Load(b_path);
  a.Register("search.engine", std::string("brave"));
  b.Register("search.engine", std::string("brave"));
  EXPECT_EQ(a.GetString("search.engine"), "brave");
  EXPECT_EQ(b.GetString("search.engine"), "duckduckgo");
}

}  // namespace
}  // namespace veyra::profiles
