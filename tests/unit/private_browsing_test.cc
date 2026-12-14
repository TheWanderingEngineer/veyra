// Covers: INC-001 (disk check helpers), INC-003 (private marker, title)

#include "app/core/private_browsing.h"
#include "app/services/util/utf8_path.h"

#include <chrono>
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
    path_ = fs::temp_directory_path() /
            ("veyra_private_test_" + std::to_string(rng()));
    fs::create_directories(path_);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path_, ec);
  }
  const fs::path& path() const { return path_; }
  void Write(const std::string& rel, const std::string& bytes) const {
    const fs::path p = path_ / veyra::PathFromUtf8(rel);
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary | std::ios::trunc) << bytes;
  }

 private:
  fs::path path_;
};

}  // namespace

TEST(PrivateBrowsing, MarksHtmlTag) {
  EXPECT_EQ(MarkHtmlPrivate("<!doctype html>\n<html lang=\"en\"><head>"),
            "<!doctype html>\n<html data-private lang=\"en\"><head>");
  EXPECT_EQ(MarkHtmlPrivate("<HTML><body>"), "<HTML data-private><body>");
  EXPECT_EQ(MarkHtmlPrivate("<html>"), "<html data-private>");
}

TEST(PrivateBrowsing, MarkIgnoresLookalikesAndRepeats) {
  // <htmlx> is not the html tag; the doctype mentions "html" but is not a tag.
  EXPECT_EQ(MarkHtmlPrivate("<!doctype html><htmlx>"), "<!doctype html><htmlx>");
  EXPECT_EQ(MarkHtmlPrivate("no markup"), "no markup");
  EXPECT_EQ(MarkHtmlPrivate("<html data-private>"), "<html data-private>");
  EXPECT_EQ(MarkHtmlPrivate("<html"), "<html");  // Unterminated: unchanged.
  // Only the first tag is marked.
  EXPECT_EQ(MarkHtmlPrivate("<html><html>"), "<html data-private><html>");
}

TEST(PrivateBrowsing, WindowTitle) {
  EXPECT_EQ(WindowTitle("", false), "Veyra");
  EXPECT_EQ(WindowTitle("", true), "Veyra (Private)");
  EXPECT_EQ(WindowTitle("Example", false), "Example - Veyra");
  EXPECT_EQ(WindowTitle("Example", true), "Example - Veyra (Private)");
}

TEST(PrivateBrowsing, SnapshotAndDiff) {
  TempDir dir;
  dir.Write("a.txt", "one");
  dir.Write("sub/b.txt", "two");
  dir.Write("debug.log", "noise");
  const DirSnapshot before = SnapshotDirectory(dir.path(), {"debug.log"});
  ASSERT_EQ(before.size(), 2u);
  EXPECT_TRUE(before.count("a.txt"));
  EXPECT_TRUE(before.count("sub/b.txt"));  // Generic '/' separators.

  EXPECT_TRUE(DiffSnapshots(before, SnapshotDirectory(dir.path(), {"debug.log"})).empty());

  dir.Write("sub/b.txt", "two, longer");  // Size changes: modified.
  dir.Write("c.txt", "new");
  fs::remove(dir.path() / "a.txt");
  dir.Write("debug.log", "more noise");  // Excluded.
  const SnapshotDiff diff =
      DiffSnapshots(before, SnapshotDirectory(dir.path(), {"debug.log"}));
  EXPECT_EQ(diff.added, std::vector<std::string>{"c.txt"});
  EXPECT_EQ(diff.removed, std::vector<std::string>{"a.txt"});
  EXPECT_EQ(diff.modified, std::vector<std::string>{"sub/b.txt"});
  EXPECT_FALSE(diff.empty());
}

// A file written through a handle that stays open (like a SQLite -wal) is
// seen as changed at once (the snapshot reads the file itself, not the
// directory entry; the late-refresh case itself is covered by
// tests/privacy/private_disk_diff.ps1).
TEST(PrivateBrowsing, SnapshotSeesWriteThroughOpenHandle) {
  TempDir dir;
  std::ofstream open_file(dir.path() / "db-wal", std::ios::binary);
  ASSERT_TRUE(open_file.is_open());
  open_file << "header";
  open_file.flush();
  const DirSnapshot before = SnapshotDirectory(dir.path(), {});
  ASSERT_EQ(before.size(), 1u);
  EXPECT_EQ(before.at("db-wal").size, 6u);
  open_file << " and a frame";
  open_file.flush();  // Still open.
  const SnapshotDiff diff = DiffSnapshots(before, SnapshotDirectory(dir.path(), {}));
  EXPECT_EQ(diff.modified, std::vector<std::string>{"db-wal"});
}

TEST(PrivateBrowsing, DiffSeesSameSizeRewrite) {
  DirSnapshot a{{"f", FileStamp{3, 100}}};
  DirSnapshot b{{"f", FileStamp{3, 200}}};
  EXPECT_EQ(DiffSnapshots(a, b).modified, std::vector<std::string>{"f"});
}

TEST(PrivateBrowsing, KnownIdleWritesAreExactPaths) {
  EXPECT_TRUE(IsKnownIdleWrite("Default/WebStorage/QuotaManager"));
  EXPECT_TRUE(IsKnownIdleWrite("extensions_crx_cache/metadata.json"));
  // Browsing data stores are never excused.
  EXPECT_FALSE(IsKnownIdleWrite("Default/Network/Cookies"));
  EXPECT_FALSE(IsKnownIdleWrite("Default/Local Storage/leveldb/000003.log"));
  EXPECT_FALSE(IsKnownIdleWrite("Default/Veyra/history.db"));
  EXPECT_FALSE(IsKnownIdleWrite("Default/Preferences"));
  EXPECT_FALSE(IsKnownIdleWrite("Local State"));  // Checked key by key instead.
  EXPECT_FALSE(IsKnownIdleWrite("Default/WebStorage/QuotaManager/x"));
  // Atomic-write temp files of those paths.
  EXPECT_TRUE(IsKnownIdleWrite(
      "Default/Network/Network Persistent State72809efd-8090-4923-8c1f-99fd47fdad4e.tmp"));
  EXPECT_FALSE(IsKnownIdleWrite("Default/Network/Network Persistent State/x.tmp"));
  EXPECT_FALSE(IsKnownIdleWrite("Default/Network/Cookies123.tmp"));
  // Installation-wide GPU shader cache files, but nothing below them and no
  // per-profile caches.
  EXPECT_TRUE(IsKnownIdleWrite("GrShaderCache/data_0"));
  EXPECT_TRUE(IsKnownIdleWrite("GrShaderCache/index"));
  EXPECT_FALSE(IsKnownIdleWrite("GrShaderCache/sub/data_0"));
  EXPECT_FALSE(IsKnownIdleWrite("Default/GPUCache/data_0"));
  EXPECT_FALSE(IsKnownIdleWrite("GrShaderCacheX/data_0"));
}

TEST(PrivateBrowsing, LocalStateKeys) {
  const FlatJson before{{"a.b", "1"}, {"browser.window_count_max", "1"}, {"gone", "x"}};
  const FlatJson after{{"a.b", "1"},
                       {"browser.window_count_max", "3"},
                       {"profile.info_cache.Default.enterprise_label", "\"\""}};
  const std::vector<std::string> changed = ChangedKeys(before, after);
  EXPECT_EQ(changed, (std::vector<std::string>{"browser.window_count_max", "gone",
                                               "profile.info_cache.Default.enterprise_label"}));
  EXPECT_TRUE(IsAllowedLocalStateChange("browser.window_count_max"));
  EXPECT_TRUE(IsAllowedLocalStateChange("profile.info_cache.Default.enterprise_label"));
  EXPECT_TRUE(IsAllowedLocalStateChange("session_id_generator_last_value"));
  EXPECT_TRUE(IsAllowedLocalStateChange("password_manager.os_password_last_changed"));
  EXPECT_FALSE(IsAllowedLocalStateChange("password_manager.leak_detection"));
  EXPECT_FALSE(IsAllowedLocalStateChange("gone"));
  EXPECT_FALSE(IsAllowedLocalStateChange("profile.last_used"));
  EXPECT_FALSE(IsAllowedLocalStateChange("window_count_max.extra"));
}

TEST(PrivateBrowsing, FindsTokenAsciiAndUtf16) {
  TempDir dir;
  const std::string token = "vpt0123456789abcdef";
  dir.Write("plain.db", "xx" + token + "yy");
  std::string wide;
  for (char c : token) {
    wide.push_back(c);
    wide.push_back('\0');
  }
  dir.Write("leveldb/000003.log", std::string("\x01\x02", 2) + wide);
  dir.Write("clean.db", "nothing to see");
  dir.Write("debug.log", token);  // Excluded below.

  EXPECT_TRUE(FileContainsToken(dir.path() / "plain.db", token));
  EXPECT_TRUE(FileContainsToken(dir.path() / "leveldb/000003.log", token));
  EXPECT_FALSE(FileContainsToken(dir.path() / "clean.db", token));
  EXPECT_FALSE(FileContainsToken(dir.path() / "missing", token));
  EXPECT_FALSE(FileContainsToken(dir.path() / "plain.db", ""));
  EXPECT_FALSE(FileContainsToken(dir.path() / "plain.db", token, /*max_bytes=*/4));

  const std::vector<std::string> hits = FindToken(dir.path(), token, {"debug.log"});
  EXPECT_EQ(hits, (std::vector<std::string>{"leveldb/000003.log", "plain.db"}));
}

TEST(PrivateBrowsing, FindsTokenAcrossChunkBoundary) {
  TempDir dir;
  const std::string token = "boundarytoken42";
  // The scan reads 1 MiB chunks: put the token across the first boundary.
  std::string bytes((1 << 20) - 5, 'a');
  bytes += token;
  bytes += std::string(100, 'b');
  dir.Write("big.bin", bytes);
  EXPECT_TRUE(FileContainsToken(dir.path() / "big.bin", token));
}
