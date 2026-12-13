// Covers: ARC-021, PRIV-022 (Chromium's copies of browsing records removed from a profile at startup; its host lists after a clear)

#include "app/core/profile_files.h"
#include "app/services/util/utf8_path.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra;
namespace fs = std::filesystem;

namespace {

class TempDir {
 public:
  TempDir() {
    std::mt19937_64 rng(std::random_device{}());
    path_ = fs::temp_directory_path() / ("veyra_profile_files_test_" + std::to_string(rng()));
    fs::create_directories(path_);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path_, ec);
  }
  const fs::path& path() const { return path_; }
  void Write(const std::string& rel) const {
    const fs::path p = path_ / PathFromUtf8(rel);
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary | std::ios::trunc) << "x";
  }
  bool Exists(const std::string& rel) const { return fs::exists(path_ / PathFromUtf8(rel)); }

 private:
  fs::path path_;
};

}  // namespace

TEST(ProfileFiles, RemovesChromiumCopiesOfBrowsingRecords) {
  TempDir dir;
  // Chromium's copies: session restore folders (plain and encrypted), history
  // databases, the favicon database with page addresses, SQLite side files.
  for (const char* f : {"Sessions/Session_1", "Sessions_Encrypted/Session_2", "History", "History-journal",
                        "Top Sites", "Shortcuts-journal", "Network Action Predictor", "Favicons",
                        "Favicons-journal", "Favicons-wal"}) {
    dir.Write(f);
  }
  // What must stay: Veyra's own data, cookies, preferences, site storage.
  for (const char* f : {"Veyra/history.db", "Veyra/session.db", "Network/Cookies", "Preferences",
                        "Local Storage/leveldb/CURRENT", "Favicons.bak", "MyFavicons", "DIPS"}) {
    dir.Write(f);
  }
  const int removed = CleanChromiumProfileFiles(PathToUtf8(dir.path()));
  EXPECT_EQ(removed, 10);
  for (const char* f : {"Sessions", "Sessions_Encrypted", "History", "History-journal", "Top Sites",
                        "Shortcuts-journal", "Network Action Predictor", "Favicons", "Favicons-journal",
                        "Favicons-wal"}) {
    EXPECT_FALSE(dir.Exists(f)) << f;
  }
  for (const char* f : {"Veyra/history.db", "Veyra/session.db", "Network/Cookies", "Preferences",
                        "Local Storage/leveldb/CURRENT", "Favicons.bak", "MyFavicons", "DIPS"}) {
    EXPECT_TRUE(dir.Exists(f)) << f;
  }
  // Nothing left to do on a second run.
  EXPECT_EQ(CleanChromiumProfileFiles(PathToUtf8(dir.path())), 0);
}

TEST(ProfileFiles, EmptyOrMissingFolderIsANoOp) {
  EXPECT_EQ(CleanChromiumProfileFiles(""), 0);
  TempDir dir;
  EXPECT_EQ(CleanChromiumProfileFiles(PathToUtf8(dir.path() / "missing")), 0);
}

TEST(ProfileFiles, ListNamesOnlyPlainEntries) {
  for (std::string_view name : ChromiumProfileFilesToRemove()) {
    EXPECT_FALSE(name.empty());
    EXPECT_EQ(name.find('/'), std::string_view::npos) << name;
    EXPECT_EQ(name.find('\\'), std::string_view::npos) << name;
    EXPECT_EQ(name.find(".."), std::string_view::npos) << name;
  }
  const auto& names = ChromiumProfileFilesToRemove();
  EXPECT_NE(std::find(names.begin(), names.end(), "Favicons"), names.end());
  EXPECT_NE(std::find(names.begin(), names.end(), "Sessions_Encrypted"), names.end());
}

// PRIV-022 / privacy audit P4: Chromium's hidden lists of visited sites go at
// the next start after a clear asked for it (marker in <profile>/Veyra).
TEST(ProfileFiles, HostListsStayWithoutAClearRequest) {
  TempDir dir;
  for (std::string_view f : ChromiumHostListFiles()) dir.Write(std::string(f));
  EXPECT_FALSE(HostListsClearPending(PathToUtf8(dir.path())));
  const ProfileCleanResult r = CleanChromiumProfile(PathToUtf8(dir.path()), true);
  EXPECT_EQ(r.removed, 0);
  EXPECT_FALSE(r.host_lists_cleared);
  for (std::string_view f : ChromiumHostListFiles()) EXPECT_TRUE(dir.Exists(std::string(f))) << f;
}

TEST(ProfileFiles, ClearRequestRemovesHostListsAtTheNextStart) {
  TempDir dir;
  const std::string profile = PathToUtf8(dir.path());
  // The lists as CEF 158 writes them (files, SQLite side files, LevelDB folders).
  const char* lists[] = {"Network/Network Persistent State", "Network/Reporting and NEL",
                         "Network/Reporting and NEL-journal", "Network/TransportSecurity",
                         "Network/Trust Tokens", "Network/Trust Tokens-journal", "Shared Dictionary/db",
                         "Shared Dictionary/cache/index", "DIPS", "DIPS-wal",
                         "Site Characteristics Database/LOG", "PersistentOriginTrials/LOG",
                         "heavy_ad_intervention_opt_out.db"};
  for (const char* f : lists) dir.Write(f);
  // What must stay: cookies and other network files, site storage, Veyra's data.
  const char* keep[] = {"Network/Cookies", "Network/Cookies-journal", "Network/Trust Tokens.bak",
                        "Network/Device Bound Sessions", "Local Storage/leveldb/CURRENT", "IndexedDB/x",
                        "Preferences", "Veyra/history.db", "Veyra/prefs.db", "Network Persistent State.old"};
  for (const char* f : keep) dir.Write(f);

  ASSERT_TRUE(RequestHostListsClear(profile, 1765500000000));
  EXPECT_TRUE(HostListsClearPending(profile));
  EXPECT_TRUE(dir.Exists(std::string("Veyra/") + std::string(kHostListsClearMarker)));

  // A profile Chromium may still have open (reloaded in the same run): the
  // marker waits, nothing of the lists goes.
  ProfileCleanResult r = CleanChromiumProfile(profile, /*host_lists_allowed=*/false);
  EXPECT_FALSE(r.host_lists_cleared);
  EXPECT_TRUE(HostListsClearPending(profile));
  for (const char* f : lists) EXPECT_TRUE(dir.Exists(f)) << f;

  r = CleanChromiumProfile(profile, true);
  EXPECT_TRUE(r.host_lists_cleared);
  EXPECT_FALSE(HostListsClearPending(profile));
  for (const char* f : {"Network/Network Persistent State", "Network/Reporting and NEL",
                        "Network/Reporting and NEL-journal", "Network/TransportSecurity", "Network/Trust Tokens",
                        "Network/Trust Tokens-journal", "Shared Dictionary", "DIPS",
                        "DIPS-wal", "Site Characteristics Database", "PersistentOriginTrials",
                        "heavy_ad_intervention_opt_out.db"}) {
    EXPECT_FALSE(dir.Exists(f)) << f;
  }
  for (const char* f : keep) EXPECT_TRUE(dir.Exists(f)) << f;
  EXPECT_TRUE(dir.Exists("Network"));
  EXPECT_TRUE(dir.Exists("Veyra"));

  // Done: the next start leaves new lists alone.
  dir.Write("Network/TransportSecurity");
  r = CleanChromiumProfile(profile, true);
  EXPECT_FALSE(r.host_lists_cleared);
  EXPECT_TRUE(dir.Exists("Network/TransportSecurity"));
}

TEST(ProfileFiles, ClearRequestWithoutListsStillEnds) {
  // A fresh profile has none of the lists yet: the marker is carried out anyway.
  TempDir dir;
  const std::string profile = PathToUtf8(dir.path());
  ASSERT_TRUE(RequestHostListsClear(profile, 1));
  EXPECT_TRUE(CleanChromiumProfile(profile, true).host_lists_cleared);
  EXPECT_FALSE(HostListsClearPending(profile));
  EXPECT_FALSE(RequestHostListsClear("", 1));
  EXPECT_FALSE(HostListsClearPending(""));
}

TEST(ProfileFiles, HostListNamesStayInsideTheProfile) {
  for (std::string_view name : ChromiumHostListFiles()) {
    EXPECT_FALSE(name.empty());
    EXPECT_NE(name.front(), '/') << name;
    EXPECT_EQ(name.find('\\'), std::string_view::npos) << name;
    EXPECT_EQ(name.find(".."), std::string_view::npos) << name;
    EXPECT_EQ(name.find(':'), std::string_view::npos) << name;
    // Never the cookie jar, Veyra's own data or the profile's preferences.
    EXPECT_EQ(name.find("Cookies"), std::string_view::npos) << name;
    EXPECT_NE(name.substr(0, 6), "Veyra/") << name;
    EXPECT_NE(name, "Preferences");
  }
  const auto& names = ChromiumHostListFiles();
  for (std::string_view must : {"Network/Network Persistent State", "Network/Reporting and NEL",
                                "Network/TransportSecurity", "Shared Dictionary", "DIPS"}) {
    EXPECT_NE(std::find(names.begin(), names.end(), must), names.end()) << must;
  }
}

TEST(ProfileFiles, ProfileDirOfDataDir) {
  const std::string base = PathToUtf8(fs::path("x") / "Default");
  EXPECT_EQ(ProfileDirOfDataDir(base + "/Veyra"), base);
  EXPECT_EQ(ProfileDirOfDataDir(base + "/Veyra/"), base);
  EXPECT_EQ(ProfileDirOfDataDir(base + "/Other"), "");
  EXPECT_EQ(ProfileDirOfDataDir(""), "");
  EXPECT_EQ(ProfileDirOfDataDir("Veyra"), "");
}

TEST(ProfileFiles, ClearRequestCoversTheMacLayout) {
  // macOS keeps the network service's files in the profile folder itself.
  TempDir dir;
  const std::string profile = PathToUtf8(dir.path());
  const char* lists[] = {"Network Persistent State", "Reporting and NEL", "Reporting and NEL-journal",
                         "TransportSecurity", "SCT Auditing Pending Reports", "Trust Tokens", "DIPS"};
  const char* keep[] = {"Cookies", "Cookies-journal", "Device Bound Sessions", "Preferences", "Login Data"};
  for (const char* f : lists) dir.Write(f);
  for (const char* f : keep) dir.Write(f);
  ASSERT_TRUE(RequestHostListsClear(profile, 2));
  EXPECT_TRUE(CleanChromiumProfile(profile, true).host_lists_cleared);
  for (const char* f : lists) EXPECT_FALSE(dir.Exists(f)) << f;
  for (const char* f : keep) EXPECT_TRUE(dir.Exists(f)) << f;
}
