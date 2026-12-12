// Covers: ARC-021, PRIV-022 (Chromium's copies of browsing records removed from a profile at startup)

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
