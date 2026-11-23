// Covers: REL-007 (no URLs in the debug log at the default level; size-capped
// rotation)

#include "app/services/diagnostics/log_files.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::diagnostics {
namespace {

namespace fs = std::filesystem;

// REL-007: at most 50 MB of logs in total. The rotated files and a full
// current file stay well below it, leaving room for one session's growth.
static_assert((kLogFilesKept + 1) * kLogRotateBytes <= 40ull * 1024 * 1024,
              "rotated logs must leave room in the 50 MB budget");

struct ScopedDir {
  fs::path path;
  ScopedDir() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    path = fs::temp_directory_path() / ("veyra_log_test_" + std::to_string(stamp));
    fs::create_directories(path);
  }
  ~ScopedDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

void WriteBytes(const fs::path& p, size_t n, char c) {
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  out << std::string(n, c);
}

std::string Read(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

TEST(DiagnosticsLog, RedactsUrlsByDefault) {
  SetLogUrls(false);
  const std::string redacted = RedactUrl("https://bank.example/account?id=42#top");
  EXPECT_EQ(redacted, "https://\xE2\x80\xA6");
  EXPECT_EQ(redacted.find("bank"), std::string::npos);
  EXPECT_EQ(RedactUrl("HTTP://Example.com/"), "http://\xE2\x80\xA6");
  EXPECT_EQ(RedactUrl("data:text/html,<secret>"), "data:\xE2\x80\xA6");
  EXPECT_EQ(RedactUrl("mailto:someone@example.com"), "mailto:\xE2\x80\xA6");
  EXPECT_EQ(RedactUrl("file:///C:/Users/me/doc.pdf"), "file://\xE2\x80\xA6");
  // Internal pages: the page, never its query (veyra://error carries the
  // failed URL there).
  EXPECT_EQ(RedactUrl("veyra://settings/#system"), "veyra://settings/");
  EXPECT_EQ(RedactUrl("veyra://error/?url=https%3A%2F%2Fbank.example"), "veyra://error/");
  EXPECT_EQ(RedactUrl(""), "<empty>");
  EXPECT_EQ(RedactUrl("just some words"), "<not a URL>");
  EXPECT_EQ(RedactUrl("search terms: with colon"), "<not a URL>");
}

TEST(DiagnosticsLog, TestSwitchShowsUrls) {
  SetLogUrls(true);
  EXPECT_EQ(RedactUrl("https://bank.example/a?b"), "https://bank.example/a?b");
  SetLogUrls(false);
  EXPECT_FALSE(LogUrlsEnabled());
}

TEST(DiagnosticsLog, RotatesLargeLogAndKeepsTwo) {
  ScopedDir dir;
  const fs::path log = dir.path / "veyra_debug.log";
  EXPECT_EQ(RotatedLogPath(log.string(), 1), (dir.path / "veyra_debug.1.log").string());
  WriteBytes(log, 10, 'a');
  EXPECT_FALSE(RotateLogFile(log.string(), 100, 2));  // Small: left alone.
  EXPECT_TRUE(fs::exists(log));
  for (char c : {'b', 'c', 'd'}) {
    WriteBytes(log, 200, c);
    EXPECT_TRUE(RotateLogFile(log.string(), 100, 2));
    EXPECT_FALSE(fs::exists(log));
  }
  // Newest rotation first; the oldest ('b') was dropped.
  EXPECT_EQ(Read(dir.path / "veyra_debug.1.log"), std::string(200, 'd'));
  EXPECT_EQ(Read(dir.path / "veyra_debug.2.log"), std::string(200, 'c'));
  EXPECT_FALSE(fs::exists(dir.path / "veyra_debug.3.log"));
  WriteBytes(log, 50, 'e');
  EXPECT_EQ(LogFilesSize(log.string(), 2), 450u);
  EXPECT_FALSE(RotateLogFile((dir.path / "missing.log").string(), 1, 2));
}

}  // namespace
}  // namespace veyra::diagnostics
