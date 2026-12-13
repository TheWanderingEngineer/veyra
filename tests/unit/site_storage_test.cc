// Covers: PRIV-022 follow-up (privacy audit P4): "Cookies" also clears site storage; the LevelDB key reader, the
// website / Veyra / extension decisions, the next-start removal and its marker; the per-site Preferences lists.

#include "app/core/profile_files.h"
#include "app/services/sitedata/leveldb_keys.h"
#include "app/services/sitedata/site_storage.h"
#include "app/services/util/utf8_path.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "sqlite3.h"
#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra;
using namespace veyra::sitedata;
namespace fs = std::filesystem;

namespace {

class TempDir {
 public:
  TempDir() {
    std::mt19937_64 rng(std::random_device{}());
    path_ = fs::temp_directory_path() / ("veyra_site_storage_test_" + std::to_string(rng()));
    fs::create_directories(path_);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path_, ec);
  }
  const fs::path& path() const { return path_; }
  void Write(const std::string& rel, const std::string& data = "x") const {
    const fs::path p = path_ / PathFromUtf8(rel);
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary | std::ios::trunc) << data;
  }
  bool Exists(const std::string& rel) const { return fs::exists(path_ / PathFromUtf8(rel)); }

 private:
  fs::path path_;
};

// ---------------------------------------------------------------- LevelDB writers (the formats the reader reads)

uint32_t Crc32c(std::string_view data, uint32_t crc = 0) {
  crc = ~crc;
  for (char ch : data) {
    crc ^= static_cast<unsigned char>(ch);
    for (int k = 0; k < 8; ++k) crc = (crc & 1) ? (crc >> 1) ^ 0x82f63b78u : crc >> 1;
  }
  return ~crc;
}
uint32_t Mask(uint32_t crc) { return ((crc >> 15) | (crc << 17)) + 0xa282ead8u; }

void PutFixed32(std::string* s, uint32_t v) {
  for (int i = 0; i < 4; ++i) s->push_back(static_cast<char>((v >> (8 * i)) & 0xff));
}
void PutFixed64(std::string* s, uint64_t v) {
  for (int i = 0; i < 8; ++i) s->push_back(static_cast<char>((v >> (8 * i)) & 0xff));
}
void PutVarint(std::string* s, uint64_t v) {
  while (v >= 0x80) {
    s->push_back(static_cast<char>((v & 0x7f) | 0x80));
    v >>= 7;
  }
  s->push_back(static_cast<char>(v));
}
void PutLengthPrefixed(std::string* s, std::string_view v) {
  PutVarint(s, v.size());
  s->append(v);
}

// A WriteBatch: puts (value non-empty) and deletions (value empty).
std::string Batch(const std::vector<std::pair<std::string, std::string>>& ops, uint64_t seq = 1) {
  std::string b;
  PutFixed64(&b, seq);
  PutFixed32(&b, static_cast<uint32_t>(ops.size()));
  for (const auto& [key, value] : ops) {
    b.push_back(value.empty() ? 0 : 1);
    PutLengthPrefixed(&b, key);
    if (!value.empty()) PutLengthPrefixed(&b, value);
  }
  return b;
}

// Appends |payload| as log records (split at 32 KiB block boundaries).
void AppendLogRecord(std::string* log, std::string_view payload) {
  bool first = true;
  do {
    size_t left = 32768 - log->size() % 32768;
    if (left < 7) {
      log->append(left, '\0');
      left = 32768;
    }
    const size_t n = std::min(payload.size(), left - 7);
    const bool last = n == payload.size();
    const char type = first && last ? 1 : first ? 2 : last ? 4 : 3;
    const std::string_view part = payload.substr(0, n);
    PutFixed32(log, Mask(Crc32c(part, Crc32c(std::string_view(&type, 1)))));
    log->push_back(static_cast<char>(n & 0xff));
    log->push_back(static_cast<char>(n >> 8));
    log->push_back(type);
    log->append(part);
    payload.remove_prefix(n);
    first = false;
  } while (!payload.empty());
}

// One block: every entry a restart point (no shared prefixes) except the
// second, which shares its prefix with the first.
std::string Block(const std::vector<std::pair<std::string, std::string>>& entries) {
  std::string b;
  std::vector<uint32_t> restarts;
  std::string last;
  for (size_t i = 0; i < entries.size(); ++i) {
    const auto& [key, value] = entries[i];
    size_t shared = 0;
    if (i == 1) {
      while (shared < last.size() && shared < key.size() && last[shared] == key[shared]) ++shared;
    } else {
      restarts.push_back(static_cast<uint32_t>(b.size()));
    }
    PutVarint(&b, shared);
    PutVarint(&b, key.size() - shared);
    PutVarint(&b, value.size());
    b.append(key.substr(shared));
    b.append(value);
    last = key;
  }
  if (restarts.empty()) restarts.push_back(0);
  for (uint32_t r : restarts) PutFixed32(&b, r);
  PutFixed32(&b, static_cast<uint32_t>(restarts.size()));
  return b;
}

// Snappy with literals only (valid Snappy; the reader also gets copies in
// SnappyUncompress's own tests).
std::string SnappyLiterals(std::string_view raw) {
  std::string s;
  PutVarint(&s, raw.size());
  while (!raw.empty()) {
    const size_t n = std::min<size_t>(raw.size(), 60);
    s.push_back(static_cast<char>((n - 1) << 2));
    s.append(raw.substr(0, n));
    raw.remove_prefix(n);
  }
  return s;
}

// Appends a block with its trailer; returns its handle.
std::string AddBlock(std::string* table, const std::string& contents, bool snappy) {
  std::string handle;
  PutVarint(&handle, table->size());
  const std::string stored = snappy ? SnappyLiterals(contents) : contents;
  PutVarint(&handle, stored.size());
  table->append(stored);
  const char type = snappy ? 1 : 0;
  table->push_back(type);
  PutFixed32(table, Mask(Crc32c(std::string_view(&type, 1), Crc32c(stored))));
  return handle;
}

std::string InternalKey(const std::string& user_key, uint64_t seq) {
  std::string k = user_key;
  PutFixed64(&k, (seq << 8) | 1);
  return k;
}

// A table with two data blocks (one Snappy-compressed) holding |keys|.
std::string Table(const std::vector<std::string>& keys) {
  std::string table;
  const size_t half = keys.size() / 2;
  std::vector<std::pair<std::string, std::string>> a, b;
  for (size_t i = 0; i < keys.size(); ++i) (i < half ? a : b).emplace_back(InternalKey(keys[i], i + 1), "v");
  const std::string h1 = AddBlock(&table, Block(a), false);
  const std::string h2 = AddBlock(&table, Block(b), true);
  const std::string meta = AddBlock(&table, Block({}), false);
  const std::string index = AddBlock(&table, Block({{"a", h1}, {"z", h2}}), false);
  std::string footer = meta + index;
  footer.resize(40, '\0');
  PutFixed64(&footer, 0xdb4775248b80fb57ull);
  return table + footer;
}

std::set<std::string> AsSet(const std::vector<std::string>& v) { return {v.begin(), v.end()}; }

void WriteQuotaDb(const fs::path& path, const std::vector<std::string>& keys) {
  fs::create_directories(path.parent_path());
  sqlite3* db = nullptr;
  ASSERT_EQ(sqlite3_open_v2(PathToUtf8(path).c_str(), &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr),
            SQLITE_OK);
  ASSERT_EQ(sqlite3_exec(db,
                         "CREATE TABLE buckets(id INTEGER PRIMARY KEY, storage_key TEXT NOT NULL, host TEXT NOT NULL,"
                         " name TEXT NOT NULL)",
                         nullptr, nullptr, nullptr),
            SQLITE_OK);
  for (const std::string& k : keys) {
    const std::string sql = "INSERT INTO buckets(storage_key, host, name) VALUES('" + k + "', 'h', 'default')";
    ASSERT_EQ(sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr), SQLITE_OK);
  }
  sqlite3_close(db);
}

std::string LocalStorageLog(const std::vector<std::string>& storage_keys) {
  std::vector<std::pair<std::string, std::string>> ops = {{"VERSION", "1"}};
  for (const std::string& k : storage_keys) {
    ops.emplace_back("META:" + k, "m");
    ops.emplace_back("_" + k + std::string(1, '\0') + "\x01id", "v");
  }
  std::string log;
  AppendLogRecord(&log, Batch(ops));
  return log;
}

}  // namespace

// ---------------------------------------------------------------- LevelDB reader

TEST(SiteStorage, SnappyLiteralsAndCopies) {
  std::string out;
  // "abcd" then a 1-byte-offset copy of 4 from offset 4 ("abcd"), then an
  // overlapping 2-byte-offset copy (run of "d").
  std::string in;
  PutVarint(&in, 4 + 4 + 5);
  in.push_back(static_cast<char>((4 - 1) << 2));
  in.append("abcd");
  in.push_back(static_cast<char>(1 | ((4 - 4) << 2)));  // copy-1, len 4, offset high bits 0
  in.push_back(4);
  in.push_back(static_cast<char>(2 | ((5 - 1) << 2)));  // copy-2, len 5, offset 1
  in.push_back(1);
  in.push_back(0);
  ASSERT_TRUE(SnappyUncompress(in, &out));
  EXPECT_EQ(out, "abcdabcdddddd");
  // Long literal (length in an extra byte).
  const std::string raw(100, 'q');
  std::string lit;
  PutVarint(&lit, raw.size());
  lit.push_back(static_cast<char>(60 << 2));
  lit.push_back(static_cast<char>(raw.size() - 1));
  lit.append(raw);
  ASSERT_TRUE(SnappyUncompress(lit, &out));
  EXPECT_EQ(out, raw);
  // Broken: a copy before any output, a truncated literal, a wrong length.
  EXPECT_FALSE(SnappyUncompress(std::string("\x04\x01\x01", 3), &out));
  EXPECT_FALSE(SnappyUncompress(std::string("\x05\x0c" "ab", 4), &out));
  EXPECT_FALSE(SnappyUncompress(std::string("\x09\x0c" "abcd", 6), &out));
}

TEST(SiteStorage, LogKeysAcrossBlocksAndAPartialTail) {
  std::string log;
  AppendLogRecord(&log, Batch({{"META:https://a.com", "1"}, {"gone", ""}}));
  // A batch larger than a block: FIRST / MIDDLE / LAST fragments.
  AppendLogRecord(&log, Batch({{"_https://b.com" + std::string(1, '\0') + "k", std::string(70000, 'v')}}, 9));
  AppendLogRecord(&log, Batch({{"META:https://c.com", "1"}}, 10));
  std::vector<std::string> keys;
  ASSERT_TRUE(ParseLogKeys(log, &keys));
  EXPECT_EQ(AsSet(keys), (std::set<std::string>{"META:https://a.com", "gone",
                                                 "_https://b.com" + std::string(1, '\0') + "k",
                                                 "META:https://c.com"}));
  // Chromium still writing: a cut-off record at the end is skipped.
  keys.clear();
  ASSERT_TRUE(ParseLogKeys(std::string_view(log).substr(0, log.size() - 5), &keys));
  EXPECT_EQ(keys.size(), 3u);
  // Damage before a valid record: incomplete.
  std::string damaged = log;
  damaged[10] ^= 0x55;
  keys.clear();
  EXPECT_FALSE(ParseLogKeys(damaged, &keys));
  EXPECT_FALSE(keys.empty());  // What follows is still read.
}

TEST(SiteStorage, TableKeysPlainAndSnappyBlocks) {
  const std::vector<std::string> keys = {"META:https://a.com", "META:https://a.com:8443", "METAACCESS:https://b.com",
                                         "VERSION", "_veyra://downloads" + std::string(1, '\0') + "x"};
  std::vector<std::string> got;
  ASSERT_TRUE(ParseTableKeys(Table(keys), &got));
  EXPECT_EQ(AsSet(got), AsSet(keys));
  // Bad magic, cut short, damaged block.
  std::string table = Table(keys);
  got.clear();
  EXPECT_FALSE(ParseTableKeys(table.substr(0, table.size() - 1), &got));
  table[3] ^= 0x20;
  EXPECT_FALSE(ParseTableKeys(table, &got));
}

TEST(SiteStorage, ReadsADatabaseFolder) {
  TempDir dir;
  std::string log;
  AppendLogRecord(&log, Batch({{"META:https://new.com", "1"}}));
  dir.Write("db/000005.log", log);
  dir.Write("db/000004.ldb", Table({"META:https://old.com", "VERSION"}));
  dir.Write("db/CURRENT", "MANIFEST-000003\n");
  dir.Write("db/LOG", "text");
  std::vector<std::string> keys;
  ASSERT_TRUE(ReadLevelDbKeys(dir.path() / "db", &keys));
  EXPECT_EQ(AsSet(keys), (std::set<std::string>{"META:https://new.com", "META:https://old.com", "VERSION"}));
  keys.clear();
  EXPECT_FALSE(ReadLevelDbKeys(dir.path() / "missing", &keys));
  dir.Write("bad/000001.ldb", "not a table");
  EXPECT_FALSE(ReadLevelDbKeys(dir.path() / "bad", &keys));
}

// ---------------------------------------------------------------- Keys and decisions

TEST(SiteStorage, StorageKeysOfWebsitesOnly) {
  EXPECT_EQ(StorageKeyOrigin("https://a.com/"), "https://a.com");
  EXPECT_EQ(StorageKeyOrigin("https://a.com"), "https://a.com");
  EXPECT_EQ(StorageKeyOrigin("https://t.com/^0https://site.com"), "https://t.com");
  EXPECT_TRUE(IsWebStorageKey("https://a.com/"));
  EXPECT_TRUE(IsWebStorageKey("http://127.0.0.1:8080"));
  EXPECT_TRUE(IsWebStorageKey("https://t.com/^0chrome-extension://abc"));
  // Veyra's own pages, extensions, Chrome pages, files, opaque keys: kept.
  for (const char* k : {"veyra://downloads", "chrome-extension://abcdefghijklmnop/", "chrome://settings/",
                        "file:///", "", "null", "https://", "https://a.com/x", "ftp://a.com"}) {
    EXPECT_FALSE(IsWebStorageKey(k)) << k;
  }
  EXPECT_EQ(NormalizeStorageKey("https://a.com/"), "https://a.com");
  EXPECT_EQ(NormalizeStorageKey("https://t.com/^0https://site.com"), "https://t.com/^0https://site.com");
}

TEST(SiteStorage, OriginIdentifiers) {
  EXPECT_EQ(OriginFromIdentifier("https_example.com_0"), "https://example.com");
  EXPECT_EQ(OriginFromIdentifier("http_127.0.0.1_8080"), "http://127.0.0.1:8080");
  EXPECT_EQ(OriginFromIdentifier("http_my_host.test_80"), "http://my_host.test:80");
  EXPECT_EQ(OriginFromIdentifier("http_[__1]_8080"), "http://[::1]:8080");
  for (const char* id : {"chrome-extension_abcdefghijklmnop_0", "veyra_downloads_0", "file__0", "https_a.com_x",
                         "https_a.com_99999", "https__0", "https_0", "", "https_a/b_0"}) {
    EXPECT_EQ(OriginFromIdentifier(id), "") << id;
  }
}

TEST(SiteStorage, TabOriginsAndClearCalls) {
  EXPECT_EQ(WebOriginOfUrl("https://a.com:8443/x?y#z"), "https://a.com:8443");
  EXPECT_EQ(WebOriginOfUrl("http://user:pw@a.com/"), "http://a.com");
  EXPECT_EQ(WebOriginOfUrl("veyra://settings/"), "");
  EXPECT_EQ(WebOriginOfUrl("about:blank"), "");
  const ClearCall first = ClearCallFor("https://a.com");
  EXPECT_EQ(first.method, "Storage.clearDataForOrigin");
  EXPECT_EQ(first.param, "origin");
  EXPECT_EQ(first.value, "https://a.com");
  const ClearCall third = ClearCallFor("https://t.com/^0https://site.com");
  EXPECT_EQ(third.method, "Storage.clearDataForStorageKey");
  EXPECT_EQ(third.param, "storageKey");
  EXPECT_EQ(third.value, "https://t.com/^0https://site.com");
}

TEST(SiteStorage, StoreIndexKeys) {
  StoreKeys ls;
  AddLocalStorageKeys({"VERSION", "META:https://a.com", "METAACCESS:https://b.com:444",
                       "_https://c.com/^0https://d.com" + std::string(1, '\0') + "k"},
                      &ls);
  EXPECT_EQ(ls.web, (std::set<std::string>{"https://a.com", "https://b.com:444", "https://c.com/^0https://d.com"}));
  EXPECT_FALSE(ls.other);
  AddLocalStorageKeys({"_veyra://downloads" + std::string(1, '\0') + "k"}, &ls);
  EXPECT_TRUE(ls.other);

  StoreKeys sw;
  AddServiceWorkerKeys({"INITDATA_DB_VERSION", "INITDATA_UNIQUE_ORIGIN:https://a.com/",
                        "REG:https://b.com/" + std::string(1, '\0') + "7", "RES:12"},
                       &sw);
  EXPECT_EQ(sw.web, (std::set<std::string>{"https://a.com", "https://b.com"}));
  EXPECT_FALSE(sw.other);
  AddServiceWorkerKeys({"INITDATA_UNIQUE_ORIGIN:chrome-extension://abc/"}, &sw);
  EXPECT_TRUE(sw.other);

  StoreKeys fsys;
  AddFileSystemKeys({"LAST_PATH", "ORIGIN:https_a.com_0"}, &fsys);
  EXPECT_EQ(fsys.web, (std::set<std::string>{"https://a.com"}));
  EXPECT_FALSE(fsys.other);
  AddFileSystemKeys({"ORIGIN:chrome-extension_abc_0"}, &fsys);
  EXPECT_TRUE(fsys.other);
}

TEST(SiteStorage, CollectsEveryStoreWhileChromiumRuns) {
  TempDir dir;
  dir.Write("Local Storage/leveldb/000003.log", LocalStorageLog({"https://ls.com", "veyra://downloads"}));
  std::string sw_log;
  AppendLogRecord(&sw_log, Batch({{"INITDATA_UNIQUE_ORIGIN:https://sw.com/", "1"}}));
  dir.Write("Service Worker/Database/000003.log", sw_log);
  dir.Write("IndexedDB/https_idb.com_0.indexeddb.leveldb/CURRENT");
  dir.Write("IndexedDB/chrome-extension_abc_0.indexeddb.leveldb/CURRENT");
  WriteQuotaDb(dir.path() / "WebStorage" / "QuotaManager",
               {"https://cache.com/", "https://t.com/^0https://site.com", "chrome-extension://abc/"});
  bool complete = false;
  const std::set<std::string> keys = CollectWebStorageKeys(dir.path(), dir.path() / "scan", &complete);
  EXPECT_TRUE(complete);
  EXPECT_EQ(keys, (std::set<std::string>{"https://ls.com", "https://sw.com", "https://idb.com", "https://cache.com",
                                         "https://t.com/^0https://site.com"}));
  EXPECT_FALSE(dir.Exists("scan/QuotaManager.copy"));  // The copy is removed.
  // A store that cannot be read makes it incomplete (the next start does the rest).
  dir.Write("File System/Origins/000001.ldb", "garbage");
  CollectWebStorageKeys(dir.path(), dir.path() / "scan", &complete);
  EXPECT_FALSE(complete);
}

// ---------------------------------------------------------------- Next start

TEST(SiteStorage, NextStartRemovesWebsiteOnlyStores) {
  TempDir dir;
  // Website data only.
  for (const char* f : {"Session Storage/000003.log", "Platform Notifications/CURRENT", "CdmStorage.db",
                        "CdmStorage.db-journal", "databases/Databases.db", "IndexedDB/https_a.com_0.indexeddb.leveldb/x",
                        "IndexedDB/https_a.com_0.indexeddb.blob/1/00/2", "IndexedDB/http_127.0.0.1_8080/x",
                        "Service Worker/ScriptCache/index", "Service Worker/CacheStorage/abc/index.txt",
                        "File System/000/t/Paths/CURRENT", "WebStorage/3/IndexedDB/indexeddb.leveldb/x"}) {
    dir.Write(f);
  }
  dir.Write("Local Storage/leveldb/000003.log", LocalStorageLog({"https://a.com"}));
  std::string sw_log;
  AppendLogRecord(&sw_log, Batch({{"INITDATA_UNIQUE_ORIGIN:https://a.com/", "1"}}));
  dir.Write("Service Worker/Database/000003.log", sw_log);
  std::string fs_log;
  AppendLogRecord(&fs_log, Batch({{"ORIGIN:https_a.com_0", "000"}}));
  dir.Write("File System/Origins/000003.log", fs_log);
  WriteQuotaDb(dir.path() / "WebStorage" / "QuotaManager", {"https://a.com/", "https://t.com/^0https://a.com"});
  // Never touched.
  const char* keep[] = {"IndexedDB/chrome-extension_abcdefghijklmnop_0.indexeddb.leveldb/x", "Network/Cookies",
                        "Login Data", "Web Data", "Bookmarks", "Preferences", "Extensions/abc/1.0/manifest.json",
                        "Local Extension Settings/abc/000003.log", "Extension State/CURRENT", "Veyra/history.db",
                        "Veyra/passwords.db", "Code Cache/js/index", "Cache/Cache_Data/index"};
  for (const char* f : keep) dir.Write(f);

  const SiteDataRemoval r = RemoveSiteData(dir.path());
  EXPECT_TRUE(r.all_gone);
  EXPECT_TRUE(r.kept.empty());
  for (const char* f : {"Session Storage", "Platform Notifications", "CdmStorage.db", "CdmStorage.db-journal",
                        "databases", "IndexedDB/https_a.com_0.indexeddb.leveldb",
                        "IndexedDB/https_a.com_0.indexeddb.blob", "IndexedDB/http_127.0.0.1_8080", "Local Storage",
                        "Service Worker", "File System", "WebStorage"}) {
    EXPECT_FALSE(dir.Exists(f)) << f;
  }
  for (const char* f : keep) EXPECT_TRUE(dir.Exists(f)) << f;
}

TEST(SiteStorage, NextStartKeepsStoresSharedWithVeyraOrExtensions) {
  TempDir dir;
  // Veyra's downloads page keeps a setting in Local Storage; an extension has a bucket.
  dir.Write("Local Storage/leveldb/000003.log", LocalStorageLog({"https://a.com", "veyra://downloads"}));
  dir.Write("Service Worker/ScriptCache/index");
  dir.Write("File System/000/t/x");
  WriteQuotaDb(dir.path() / "WebStorage" / "QuotaManager", {"https://a.com/", "chrome-extension://abc/"});
  dir.Write("IndexedDB/https_a.com_0.indexeddb.leveldb/x");
  dir.Write("Session Storage/x");
  const SiteDataRemoval r = RemoveSiteData(dir.path());
  EXPECT_TRUE(r.all_gone);
  EXPECT_EQ(std::set<std::string>(r.kept.begin(), r.kept.end()),
            (std::set<std::string>{"Local Storage", "Service Worker", "File System", "WebStorage"}));
  for (const char* f : {"Local Storage/leveldb/000003.log", "Service Worker/ScriptCache/index", "File System/000/t/x",
                        "WebStorage/QuotaManager"}) {
    EXPECT_TRUE(dir.Exists(f)) << f;
  }
  // Per-site folders and website-only stores still go.
  EXPECT_FALSE(dir.Exists("IndexedDB/https_a.com_0.indexeddb.leveldb"));
  EXPECT_FALSE(dir.Exists("Session Storage"));
}

TEST(SiteStorage, NextStartKeepsWhatItCannotRead) {
  TempDir dir;
  dir.Write("Local Storage/leveldb/000003.ldb", "unreadable");
  dir.Write("WebStorage/QuotaManager", "not sqlite");
  dir.Write("Service Worker/Database/CURRENT");
  const SiteDataRemoval r = RemoveSiteData(dir.path());
  EXPECT_TRUE(dir.Exists("Local Storage/leveldb/000003.ldb"));
  EXPECT_TRUE(dir.Exists("WebStorage/QuotaManager"));
  EXPECT_TRUE(dir.Exists("Service Worker/Database/CURRENT"));
  EXPECT_EQ(r.kept.size(), 3u);
}

TEST(SiteStorage, SiteDataMarkerRunsAtTheNextStartOnly) {
  TempDir dir;
  const std::string profile = PathToUtf8(dir.path());
  dir.Write("Session Storage/x");
  dir.Write("IndexedDB/https_a.com_0.indexeddb.leveldb/x");
  EXPECT_FALSE(SiteDataClearPending(profile));
  // No marker: nothing goes (a plain start).
  EXPECT_FALSE(CleanChromiumProfile(profile, true).site_data_cleared);
  EXPECT_TRUE(dir.Exists("Session Storage/x"));

  ASSERT_TRUE(RequestSiteDataClear(profile, 1765500000000));
  EXPECT_TRUE(SiteDataClearPending(profile));
  EXPECT_TRUE(dir.Exists(std::string("Veyra/") + std::string(kSiteDataClearMarker)));
  EXPECT_FALSE(HostListsClearPending(profile));  // Its own marker.
  // Chromium may have the profile open: wait.
  ProfileCleanResult r = CleanChromiumProfile(profile, false);
  EXPECT_FALSE(r.site_data_cleared);
  EXPECT_TRUE(dir.Exists("Session Storage/x"));
  r = CleanChromiumProfile(profile, true);
  EXPECT_TRUE(r.site_data_cleared);
  EXPECT_FALSE(r.host_lists_cleared);
  EXPECT_FALSE(SiteDataClearPending(profile));
  EXPECT_FALSE(dir.Exists("Session Storage"));
  EXPECT_FALSE(dir.Exists("IndexedDB/https_a.com_0.indexeddb.leveldb"));
  EXPECT_TRUE(dir.Exists("Veyra"));
  EXPECT_FALSE(RequestSiteDataClear("", 1));
}

TEST(SiteStorage, NamesStayInsideTheProfile) {
  std::vector<std::string_view> names = SiteDataFiles();
  names.insert(names.end(), SharedSiteDataStores().begin(), SharedSiteDataStores().end());
  for (std::string_view name : names) {
    EXPECT_FALSE(name.empty());
    EXPECT_EQ(name.find_first_of("/\\:"), std::string_view::npos) << name;
    EXPECT_EQ(name.find(".."), std::string_view::npos) << name;
    for (std::string_view never : {"Veyra", "Cookies", "Login Data", "Web Data", "Bookmarks", "Preferences",
                                   "Extensions", "Local Extension Settings", "Extension State", "Network"}) {
      EXPECT_NE(name, never);
    }
  }
}

TEST(SiteStorage, PreferenceLists) {
  const auto& visits = VisitRecordPrefs();
  const auto& state = SiteStatePrefs();
  for (const auto* list : {&visits, &state}) {
    for (std::string_view name : *list) {
      EXPECT_EQ(name.substr(0, 36), "profile.content_settings.exceptions.") << name;
    }
  }
  for (std::string_view must : {"profile.content_settings.exceptions.site_engagement",
                                "profile.content_settings.exceptions.media_engagement",
                                "profile.content_settings.exceptions.important_site_info"}) {
    EXPECT_NE(std::find(visits.begin(), visits.end(), must), visits.end()) << must;
  }
  EXPECT_NE(std::find(state.begin(), state.end(), "profile.content_settings.exceptions.client_hints"), state.end());
  // Never the user's own choices (permissions, cookie and HTTPS exceptions).
  for (std::string_view name : visits) {
    for (std::string_view never : {"cookies", "notifications", "geolocation", "http_allowed", "javascript"}) {
      EXPECT_NE(name, std::string("profile.content_settings.exceptions.") + std::string(never));
    }
    EXPECT_EQ(std::find(state.begin(), state.end(), name), state.end()) << name;  // One list each.
  }
}
