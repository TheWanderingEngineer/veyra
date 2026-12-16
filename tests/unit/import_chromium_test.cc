// Covers: IMP-001, IMP-002 (Chromium readers: profiles, Bookmarks JSON, History / Web Data copies), IMP-003
// All data comes from fixture profiles these tests write themselves; nothing reads a real browser's folders.

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

#include "app/features/import/core/chromium_import.h"
#include "app/features/import/core/import_json.h"
#include "app/services/db/database.h"
#include "app/services/util/utf8_path.h"
#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::importer;
namespace fs = std::filesystem;

namespace {

// 2024-01-01T00:00:00Z as Chromium time (µs since 1601).
constexpr int64_t kJan2024Unix = 1704067200000;
constexpr int64_t kJan2024Chromium = (kJan2024Unix + 11644473600000LL) * 1000;

fs::path NewDir(const std::string& tag) {
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  fs::path dir = fs::path(::testing::TempDir()) / ("veyra_import_" + tag + "_" + std::to_string(stamp));
  fs::create_directories(dir);
  return dir;
}

void WriteFile(const fs::path& p, const std::string& text) {
  fs::create_directories(p.parent_path());
  std::ofstream out(p, std::ios::binary);
  out << text;
}

// A Chromium History database with the columns Veyra reads.
void MakeHistory(const fs::path& p, const std::vector<std::tuple<std::string, std::string, int64_t, int>>& rows) {
  auto db = veyra::db::Database::Open(veyra::PathToUtf8(p));
  ASSERT_TRUE(db);
  ASSERT_TRUE(db->Execute(
      "CREATE TABLE urls(id INTEGER PRIMARY KEY AUTOINCREMENT, url LONGVARCHAR, title LONGVARCHAR,"
      " visit_count INTEGER DEFAULT 0 NOT NULL, typed_count INTEGER DEFAULT 0 NOT NULL,"
      " last_visit_time INTEGER NOT NULL DEFAULT 0, hidden INTEGER DEFAULT 0 NOT NULL);"
      "CREATE TABLE visits(id INTEGER PRIMARY KEY AUTOINCREMENT, url INTEGER NOT NULL, visit_time INTEGER NOT NULL,"
      " from_visit INTEGER, transition INTEGER DEFAULT 0 NOT NULL);"));
  for (const auto& [url, title, time, transition] : rows) {
    auto u = db->Prepare("INSERT INTO urls(url, title) VALUES (?1, ?2) RETURNING id;");
    u->Bind(1, url).Bind(2, title);
    ASSERT_TRUE(u->Step());
    const int64_t id = u->ColumnInt64(0);
    while (u->Step()) {
    }
    u.reset();
    auto v = db->Prepare("INSERT INTO visits(url, visit_time, transition) VALUES (?1, ?2, ?3);");
    ASSERT_TRUE(v->Bind(1, id).Bind(2, time).Bind(3, transition).Run());
  }
}

constexpr char kBookmarks[] = R"json({
  "checksum": "0123",
  "roots": {
    "bookmark_bar": {"children": [
      {"date_added": "13350000000000000", "guid": "a", "id": "5", "name": "Example", "type": "url", "url": "https://example.com/"},
      {"children": [
        {"name": "Nested \u00e9 caf\u00e9 \ud83d\ude00", "type": "url", "url": "https://nested.test/a?b=1&c=2"},
        {"name": "Bookmarklet", "type": "url", "url": "javascript:alert(1)"}
       ], "name": "Work", "type": "folder"}
    ], "name": "Bookmarks bar", "type": "folder"},
    "other": {"children": [
      {"name": "\u0645\u0631\u062d\u0628\u0627 Arabic", "type": "url", "url": "https://ar.example/"},
      {"name": "Settings page", "type": "url", "url": "chrome://settings/"}
    ], "name": "Other bookmarks", "type": "folder"},
    "synced": {"children": [], "name": "Mobile bookmarks", "type": "folder"}
  },
  "version": 1
})json";

}  // namespace

TEST(ImportJson, ParsesAndRejects) {
  auto v = ParseJson(R"({"a": [1, 2.5e1, -3], "b": "x\u00e9\ud83d\ude00", "c": true, "d": null, "a": "last"})");
  ASSERT_TRUE(v);
  EXPECT_EQ(v->StringOf("a"), "last");  // Duplicate keys: the last one wins.
  EXPECT_EQ(v->StringOf("b"), "x\xC3\xA9\xF0\x9F\x98\x80");
  EXPECT_FALSE(ParseJson("{"));
  EXPECT_FALSE(ParseJson("{\"a\":1,}"));
  EXPECT_FALSE(ParseJson("[1] x"));
  EXPECT_FALSE(ParseJson("\"\x01\""));
  EXPECT_FALSE(ParseJson("01"));
  // A lone surrogate becomes U+FFFD; invalid UTF-8 bytes too.
  EXPECT_EQ(ParseJson("\"\\ud800x\"")->string, "\xEF\xBF\xBDx");
  EXPECT_EQ(ParseJson("\"a\xFF" "b\"")->string, "a\xEF\xBF\xBD" "b");
  // A UTF-8 byte order mark is allowed.
  EXPECT_TRUE(ParseJson("\xEF\xBB\xBF{}"));
  // Depth limit: no stack overflow on hostile nesting.
  std::string deep(100000, '[');
  std::string error;
  EXPECT_FALSE(ParseJson(deep, JsonLimits{}, &error));
  EXPECT_EQ(error, "too deep");
  JsonLimits small;
  small.max_bytes = 4;
  EXPECT_FALSE(ParseJson("[1,2,3]", small));
}

TEST(ImportChromium, TimeConversion) {
  EXPECT_EQ(ChromiumTimeToUnixMs(kJan2024Chromium), kJan2024Unix);
  EXPECT_EQ(ChromiumTimeToUnixMs(0), 0);
  EXPECT_EQ(ChromiumTimeToUnixMs(-5), 0);
}

TEST(ImportChromium, KnownBrowsersPerPlatform) {
  auto win = KnownBrowsers("C:/Users/x/AppData/Local", false);
  ASSERT_EQ(win.size(), 3u);
  EXPECT_EQ(win[0].id, "chrome");
  EXPECT_NE(win[0].user_data.find("User Data"), std::string::npos);
  EXPECT_NE(win[1].user_data.find("Edge"), std::string::npos);
  EXPECT_NE(win[2].user_data.find("Brave-Browser"), std::string::npos);
  auto mac = KnownBrowsers("/Users/x/Library/Application Support", true);
  ASSERT_EQ(mac.size(), 3u);
  EXPECT_EQ(mac[0].user_data.find("User Data"), std::string::npos);
  EXPECT_NE(mac[1].user_data.find("Microsoft Edge"), std::string::npos);
  EXPECT_TRUE(KnownBrowsers("", false).empty());
}

TEST(ImportChromium, DetectsFixtureProfiles) {
  const fs::path base = NewDir("detect");
  const auto browsers = KnownBrowsers(veyra::PathToUtf8(base), false);
  const fs::path chrome = veyra::PathFromUtf8(browsers[0].user_data);
  // Local State names two profiles (one with a unicode name); a third folder is only on disk; a guest and a system
  // profile are never offered; an unused profile (no files) is left out.
  WriteFile(chrome / "Local State",
            R"({"profile":{"info_cache":{"Profile 2":{"name":"\u0639\u0645\u0644 Work"},"Default":{"name":"Me"},)"
            R"("Guest Profile":{"name":"Guest"}}}})");
  WriteFile(chrome / "Default" / "Bookmarks", kBookmarks);
  WriteFile(chrome / "Profile 2" / "History", "x");
  WriteFile(chrome / "Profile 7" / "Bookmarks", "{}");
  WriteFile(chrome / "Guest Profile" / "Bookmarks", "{}");
  WriteFile(chrome / "System Profile" / "Bookmarks", "{}");
  fs::create_directories(chrome / "Profile 9");
  // Brave with a broken Local State: profiles come from the folders.
  const fs::path brave = veyra::PathFromUtf8(browsers[2].user_data);
  WriteFile(brave / "Local State", "{not json");
  WriteFile(brave / "Default" / "History", "x");
  WriteFile(brave / "Default" / "Web Data", "x");

  const auto profiles = DetectProfiles(browsers);
  ASSERT_EQ(profiles.size(), 4u);
  EXPECT_EQ(profiles[0].dir_name, "Profile 2");  // Local State's order.
  EXPECT_EQ(profiles[0].name, "\xD8\xB9\xD9\x85\xD9\x84 Work");
  EXPECT_TRUE(profiles[0].history);
  EXPECT_FALSE(profiles[0].bookmarks);
  EXPECT_EQ(profiles[1].dir_name, "Default");
  EXPECT_EQ(profiles[1].name, "Me");
  EXPECT_TRUE(profiles[1].bookmarks);
  EXPECT_EQ(profiles[2].dir_name, "Profile 7");
  EXPECT_EQ(profiles[2].name, "Profile 7");
  EXPECT_EQ(profiles[3].browser, "brave");
  EXPECT_EQ(profiles[3].browser_name, "Brave");
  EXPECT_TRUE(profiles[3].engines);
  fs::remove_all(base);
}

// Covers: IMP-001 (profiles listed in the browser's own order)
TEST(ImportChromium, FollowsProfilesOrder) {
  const fs::path base = NewDir("order");
  const auto browsers = KnownBrowsers(veyra::PathToUtf8(base), false);
  const fs::path edge = veyra::PathFromUtf8(browsers[1].user_data);
  WriteFile(edge / "Local State",
            R"({"profile":{"info_cache":{"Profile 3":{"name":"C"},"Profile 1":{"name":"B"},"Default":{"name":"A"}},)"
            R"("profiles_order":["Default","Profile 1"]}})");
  for (const char* dir : {"Default", "Profile 1", "Profile 3"}) WriteFile(edge / dir / "Bookmarks", kBookmarks);
  const auto profiles = DetectProfiles(browsers);
  ASSERT_EQ(profiles.size(), 3u);
  EXPECT_EQ(profiles[0].name, "A");
  EXPECT_EQ(profiles[1].name, "B");
  EXPECT_EQ(profiles[2].name, "C");  // Not in profiles_order: after the ones that are.
}

TEST(ImportChromium, ParsesBookmarks) {
  ParsedBookmarks b = ParseChromiumBookmarks(kBookmarks);
  ASSERT_TRUE(b.ok) << b.error;
  EXPECT_EQ(b.bookmarks, 3);
  EXPECT_EQ(b.folders, 1);
  EXPECT_EQ(b.skipped, 2);  // javascript: and chrome://
  ASSERT_EQ(b.bar.size(), 2u);
  EXPECT_EQ(b.bar[0].url, "https://example.com/");
  EXPECT_GT(b.bar[0].added_ms, 0);
  ASSERT_TRUE(b.bar[1].folder);
  EXPECT_EQ(b.bar[1].title, "Work");
  ASSERT_EQ(b.bar[1].children.size(), 1u);
  EXPECT_EQ(b.bar[1].children[0].title, "Nested \xC3\xA9 caf\xC3\xA9 \xF0\x9F\x98\x80");
  ASSERT_EQ(b.other.size(), 1u);
  EXPECT_EQ(b.other[0].title, "\xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8\xD8\xA7 Arabic");
  EXPECT_TRUE(b.mobile.empty());
}

TEST(ImportChromium, OddBookmarkFiles) {
  EXPECT_FALSE(ParseChromiumBookmarks("").ok);
  EXPECT_FALSE(ParseChromiumBookmarks("{\"version\":1}").ok);
  EXPECT_FALSE(ParseChromiumBookmarks("{\"roots\":[]}").ok);
  // Roots of the wrong type, nodes without a type or url, numbers instead of strings: skipped, never a crash.
  ParsedBookmarks b = ParseChromiumBookmarks(
      R"({"roots":{"bookmark_bar":{"children":[{"type":"url"},{"name":5,"type":"url","url":"https://a.test/"},)"
      R"({"type":"folder"},7,"x"]},"other":"nope","synced":{"children":{}}}})");
  ASSERT_TRUE(b.ok);
  EXPECT_EQ(b.bookmarks, 1);
  EXPECT_EQ(b.bar[0].title, "");
  EXPECT_EQ(b.folders, 1);
}

TEST(ImportChromium, DeepAndHugeBookmarkFiles) {
  // 150 nested folders: Veyra's tree allows fewer; the deepest folder takes the rest (the bookmark survives).
  std::string deep = R"({"roots":{"bookmark_bar":{"children":[)";
  for (int i = 0; i < 150; ++i) deep += R"({"type":"folder","name":"f","children":[)";
  deep += R"({"type":"url","name":"deep","url":"https://deep.test/"})";
  for (int i = 0; i < 150; ++i) deep += "]}";
  deep += "]}}}";
  ParsedBookmarks d = ParseChromiumBookmarks(deep);
  ASSERT_TRUE(d.ok) << d.error;
  EXPECT_EQ(d.bookmarks, 1);
  EXPECT_LT(d.folders, veyra::bookmarks::kMaxDepth);
  // 120,000 bookmarks: parsed quickly; at most max_nodes kept, the rest counted as skipped.
  std::string huge = R"({"roots":{"other":{"children":[)";
  for (int i = 0; i < 120000; ++i) {
    if (i) huge += ',';
    huge += R"({"type":"url","name":"n)" + std::to_string(i) + R"(","url":"https://h.test/)" + std::to_string(i) + "\"}";
  }
  huge += "]}}}";
  const auto t0 = std::chrono::steady_clock::now();
  ParsedBookmarks h = ParseChromiumBookmarks(huge, 100000);
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
  ASSERT_TRUE(h.ok);
  EXPECT_EQ(h.bookmarks, 100000);
  EXPECT_EQ(h.skipped, 20000);
  EXPECT_LT(ms, 5000);
}

TEST(ImportChromium, ReadsHistoryCopy) {
  const fs::path dir = NewDir("history");
  const fs::path src = dir / "History";
  MakeHistory(src, {{"https://a.test/", "A", kJan2024Chromium, 1},
                    {"https://b.test/x", "B \xD8\xA8", kJan2024Chromium + 60'000'000, 0x30000000},
                    {"chrome://newtab/", "New tab", kJan2024Chromium + 1, 1},
                    {"https://old.test/", "Old", 1000, 0}});
  const std::string copy = veyra::PathToUtf8(dir / "copy.db");
  ASSERT_TRUE(CopyDatabase(veyra::PathToUtf8(src), copy));
  ParsedHistory h = ReadChromiumHistory(copy, kJan2024Unix - 1000);
  ASSERT_TRUE(h.ok) << h.error;
  ASSERT_EQ(h.visits.size(), 2u);  // Newest first; chrome:// skipped; the old one is before |since|.
  EXPECT_EQ(h.visits[0].url, "https://b.test/x");
  EXPECT_EQ(h.visits[0].time_ms, kJan2024Unix + 60'000);
  EXPECT_FALSE(h.visits[0].typed);
  EXPECT_TRUE(h.visits[1].typed);
  EXPECT_EQ(h.skipped, 1);
  // Not a history database / missing file.
  WriteFile(dir / "junk.db", "this is not sqlite");
  EXPECT_FALSE(ReadChromiumHistory(veyra::PathToUtf8(dir / "junk.db"), 0).ok);
  EXPECT_FALSE(CopyDatabase(veyra::PathToUtf8(dir / "missing"), copy));
  fs::remove_all(dir);
}

TEST(ImportChromium, ReadsOwnSearchEngines) {
  const fs::path dir = NewDir("engines");
  {
    auto db = veyra::db::Database::Open(veyra::PathToUtf8(dir / "Web Data"));
    ASSERT_TRUE(db);
    ASSERT_TRUE(db->Execute(
        "CREATE TABLE keywords(id INTEGER PRIMARY KEY, short_name VARCHAR NOT NULL, keyword VARCHAR NOT NULL,"
        " url VARCHAR NOT NULL, prepopulate_id INTEGER DEFAULT 0, safe_for_autoreplace INTEGER);"
        "INSERT INTO keywords VALUES (1,'Google','google.com','{google:baseURL}search?q={searchTerms}',1,1);"
        "INSERT INTO keywords VALUES (2,'Wiki','w','https://en.wikipedia.org/w/index.php?search={searchTerms}&ie={inputEncoding}',0,0);"
        "INSERT INTO keywords VALUES (3,'Auto site','site.test','https://site.test/s?q={searchTerms}',0,1);"
        "INSERT INTO keywords VALUES (4,'Bad','b','javascript:{searchTerms}',0,0);"
        "INSERT INTO keywords VALUES (5,'Wiki again','w2','https://en.wikipedia.org/w/index.php?search={searchTerms}&ie={inputEncoding}',0,0);"));
  }
  const std::string copy = veyra::PathToUtf8(dir / "copy.db");
  ASSERT_TRUE(CopyDatabase(veyra::PathToUtf8(dir / "Web Data"), copy));
  ParsedEngines e = ReadChromiumEngines(copy);
  ASSERT_TRUE(e.ok) << e.error;
  ASSERT_EQ(e.engines.size(), 1u);
  EXPECT_EQ(e.engines[0].name, "Wiki");
  EXPECT_EQ(e.engines[0].keyword, "w");
  EXPECT_EQ(e.engines[0].url_template, "https://en.wikipedia.org/w/index.php?search=%s&ie=");
  fs::remove_all(dir);
}
