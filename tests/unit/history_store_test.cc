// Covers: HIS-001, HIS-002, HIS-004, HIS-005, HIS-007, OMN-002, OMN-004, OMN-009, ARC-020

#include "app/features/history/core/history_store.h"
#include "app/features/history/core/history_url.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>

#include "tests/gtest/include/gtest/gtest.h"

using veyra::db::Database;
using namespace veyra::history;

namespace {

constexpr int64_t kNow = 1'800'000'000'000;  // 2027-01-15, ms.
constexpr int64_t kHour = 3'600'000;
constexpr int64_t kDay = kMsPerDay;

struct Fixture {
  std::unique_ptr<Database> db;
  std::unique_ptr<HistoryStore> store;
  // The store's clock; tests move it to simulate time passing.
  std::shared_ptr<int64_t> now = std::make_shared<int64_t>(kNow);
};

Fixture Open(const std::string& path = ":memory:") {
  Fixture f;
  std::string error;
  f.db = Database::Open(path, &error);
  EXPECT_TRUE(f.db) << error;
  EXPECT_TRUE(f.db->Migrate(HistoryStore::Migrations(), &error)) << error;
  f.store = std::make_unique<HistoryStore>(*f.db, [now = f.now] { return *now; });
  return f;
}

void Visit(HistoryStore& s, const std::string& url, int64_t time, Transition t = Transition::kLink,
           const std::string& title = "") {
  ASSERT_EQ(s.RecordVisit(url, t, time), HistoryStore::RecordResult::kRecorded) << url;
  if (!title.empty()) s.SetTitle(url, title);
}

std::vector<std::string> Urls(const SuggestResult& r) {
  std::vector<std::string> out;
  for (const auto& i : r.items) out.push_back(i.url);
  return out;
}

int64_t FtsMatches(Database& db, const std::string& query) {
  auto s = db.Prepare("SELECT COUNT(*) FROM urls_fts WHERE urls_fts MATCH ?1;");
  EXPECT_TRUE(s);
  s->Bind(1, query);
  return s->Step() ? s->ColumnInt64(0) : -1;
}

}  // namespace

// ------------------------------------------------------------------ schema

TEST(HistoryStore, MigrationCreatesSchemaAndIsIdempotent) {
  const auto dir = std::filesystem::temp_directory_path() /
                   ("veyra_history_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  std::filesystem::create_directories(dir);
  const std::string path = (dir / "history.db").string();
  {
    Fixture f = Open(path);
    EXPECT_EQ(f.db->SchemaVersion(), 2);  // v2: sync state.
    Visit(*f.store, "https://example.com/", kNow, Transition::kTyped, "Example");
    ASSERT_TRUE(f.store->AddExcludedHost("private.test"));
    ASSERT_TRUE(f.store->SetRetentionDays(30));
    EXPECT_TRUE(f.db->CheckIntegrity());
    // WAL mode and foreign keys (ARC-020).
    auto wal = f.db->Prepare("PRAGMA journal_mode;");
    ASSERT_TRUE(wal->Step());
    EXPECT_EQ(wal->ColumnText(0), "wal");
    auto fk = f.db->Prepare("PRAGMA foreign_keys;");
    ASSERT_TRUE(fk->Step());
    EXPECT_EQ(fk->ColumnInt(0), 1);
  }
  {
    // Reopening keeps data and settings; migrating again is a no-op.
    Fixture f = Open(path);
    EXPECT_EQ(f.db->SchemaVersion(), 2);  // v2: sync state.
    EXPECT_EQ(f.store->UrlCount(), 1);
    EXPECT_EQ(f.store->RetentionDays(), 30);
    ASSERT_EQ(f.store->ExcludedHosts().size(), 1u);
    EXPECT_EQ(f.store->ExcludedHosts()[0], "private.test");
    EXPECT_EQ(FtsMatches(*f.db, "example"), 1);
  }
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
}

TEST(HistoryStore, RefusesNewerSchema) {
  auto db = Database::Open(":memory:");
  ASSERT_TRUE(db->Execute("PRAGMA user_version = 99;"));
  EXPECT_FALSE(db->Migrate(HistoryStore::Migrations()));
}

TEST(HistoryStore, VisitsCascadeWithUrls) {
  Fixture f = Open();
  Visit(*f.store, "https://a.com/", kNow);
  Visit(*f.store, "https://a.com/", kNow + 1);
  EXPECT_EQ(f.store->VisitCount(), 2);
  ASSERT_TRUE(f.db->Execute("DELETE FROM urls;"));
  EXPECT_EQ(f.store->VisitCount(), 0);  // ON DELETE CASCADE with foreign_keys on.
  EXPECT_EQ(FtsMatches(*f.db, "a"), 0);
}

// ------------------------------------------------------------------ record

TEST(HistoryStore, RecordsVisitsAndCounts) {
  Fixture f = Open();
  Visit(*f.store, "https://example.com/a", kNow - 2 * kHour, Transition::kTyped);
  Visit(*f.store, "https://example.com/a", kNow - kHour, Transition::kLink);
  Visit(*f.store, "https://example.com/a", kNow - 3 * kHour, Transition::kTyped);  // Out of order.
  EXPECT_EQ(f.store->UrlCount(), 1);
  EXPECT_EQ(f.store->VisitCount(), 3);
  auto r = f.store->Suggest("example", 5);
  ASSERT_EQ(r.items.size(), 1u);
  EXPECT_EQ(r.items[0].visit_count, 3);
  EXPECT_EQ(r.items[0].typed_count, 2);
  EXPECT_EQ(r.items[0].last_visit, kNow - kHour);
}

TEST(HistoryStore, SkipsInternalSchemesAndExcludedHosts) {
  Fixture f = Open();
  using R = HistoryStore::RecordResult;
  EXPECT_EQ(f.store->RecordVisit("veyra://history/", Transition::kTyped, kNow), R::kSkipped);
  EXPECT_EQ(f.store->RecordVisit("about:blank", Transition::kTyped, kNow), R::kSkipped);
  EXPECT_EQ(f.store->RecordVisit("data:text/html,x", Transition::kLink, kNow), R::kSkipped);
  ASSERT_TRUE(f.store->AddExcludedHost("bank.example"));
  EXPECT_TRUE(f.store->IsExcluded("www.bank.example"));
  EXPECT_FALSE(f.store->IsExcluded("notbank.example"));
  EXPECT_EQ(f.store->RecordVisit("https://bank.example/login", Transition::kTyped, kNow), R::kSkipped);
  EXPECT_EQ(f.store->RecordVisit("https://www.bank.example/", Transition::kTyped, kNow), R::kSkipped);
  EXPECT_EQ(f.store->RecordVisit("https://notbank.example/", Transition::kTyped, kNow), R::kRecorded);
  EXPECT_EQ(f.store->UrlCount(), 1);
  ASSERT_TRUE(f.store->RemoveExcludedHost("bank.example"));
  EXPECT_EQ(f.store->RecordVisit("https://bank.example/", Transition::kTyped, kNow), R::kRecorded);
}

TEST(HistoryStore, TitlesUpdateTheSearchIndex) {
  Fixture f = Open();
  Visit(*f.store, "https://example.com/", kNow);
  EXPECT_TRUE(f.store->SetTitle("https://example.com/", "Old Title"));
  EXPECT_FALSE(f.store->SetTitle("https://example.com/", "Old Title"));      // Unchanged.
  EXPECT_FALSE(f.store->SetTitle("https://example.com/", "https://example.com/"));  // URL as title.
  EXPECT_FALSE(f.store->SetTitle("https://unknown.com/", "Nope"));          // Not recorded.
  EXPECT_TRUE(f.store->SetTitle("https://example.com/", "Fresh Name"));
  EXPECT_EQ(f.store->Search("old", -1, 0, 10).items.size(), 0u);
  ASSERT_EQ(f.store->Search("fresh", -1, 0, 10).items.size(), 1u);
  EXPECT_EQ(f.store->Search("fresh", -1, 0, 10).items[0].title, "Fresh Name");
  // Long titles are cut at a UTF-8 boundary.
  EXPECT_TRUE(f.store->SetTitle("https://example.com/", std::string(2000, 'x')));
  EXPECT_EQ(f.store->Search("", -1, 0, 1).items[0].title.size(), kMaxTitleBytes);
  EXPECT_FALSE(f.store->SetTitle("https://example.com/", "bad \xC3"));
}

// ------------------------------------------------------------- suggestions

TEST(HistoryStore, SuggestInlineCompletesHost) {
  Fixture f = Open();
  Visit(*f.store, "https://github.com/chromiumembedded/cef", kNow - kHour, Transition::kLink, "CEF");
  Visit(*f.store, "https://www.google.com/", kNow - kHour, Transition::kTyped, "Google");
  auto r = f.store->Suggest("git", 8);
  ASSERT_FALSE(r.items.empty());
  EXPECT_EQ(r.items[0].url, "https://github.com/chromiumembedded/cef");
  EXPECT_EQ(r.inline_completion, "hub.com");
  EXPECT_EQ(r.inline_url, "https://github.com/");

  // Scheme and www are ignored when matching; case-insensitive.
  r = f.store->Suggest("https://www.GOO", 8);
  EXPECT_EQ(r.inline_completion, "gle.com");
  EXPECT_EQ(r.inline_url, "https://www.google.com/");

  // With a '/', the whole URL completes.
  r = f.store->Suggest("github.com/chr", 8);
  EXPECT_EQ(r.inline_completion, "omiumembedded/cef");
  EXPECT_EQ(r.inline_url, "https://github.com/chromiumembedded/cef");

  // Fully typed host: nothing more to complete inline.
  r = f.store->Suggest("github.com", 8);
  EXPECT_EQ(r.inline_completion, "");
  EXPECT_FALSE(r.items.empty());

  // Spaces mean a search: no inline completion.
  EXPECT_EQ(f.store->Suggest("git ", 8).inline_completion, "");
  EXPECT_EQ(f.store->Suggest("git hub", 8).inline_completion, "");
}

TEST(HistoryStore, SuggestMatchesTitleWords) {
  Fixture f = Open();
  Visit(*f.store, "https://en.wikipedia.org/wiki/Chromium_(web_browser)", kNow - kHour, Transition::kLink,
        "Chromium (web browser) - Wikipedia");
  Visit(*f.store, "https://developer.mozilla.org/en-US/docs/Web/HTTP/CSP", kNow - kHour, Transition::kLink,
        "Content Security Policy (CSP) - HTTP | MDN");
  EXPECT_EQ(Urls(f.store->Suggest("chromium wiki", 8)),
            std::vector<std::string>{"https://en.wikipedia.org/wiki/Chromium_(web_browser)"});
  EXPECT_EQ(Urls(f.store->Suggest("mdn csp", 8)),
            std::vector<std::string>{"https://developer.mozilla.org/en-US/docs/Web/HTTP/CSP"});
  // Word match only: no inline completion.
  auto r = f.store->Suggest("security", 8);
  EXPECT_EQ(r.items.size(), 1u);
  EXPECT_EQ(r.inline_completion, "");
  // Accent-insensitive (remove_diacritics).
  Visit(*f.store, "https://cafe.example/", kNow, Transition::kLink, "Caf\xC3\xA9 Menu");
  EXPECT_EQ(f.store->Suggest("cafe menu", 8).items.size(), 1u);
}

TEST(HistoryStore, SuggestRanksByFrecency) {
  Fixture f = Open();
  // Visited often but long ago.
  for (int i = 0; i < 10; ++i) Visit(*f.store, "https://docs.old.example/", kNow - 200 * kDay + i);
  // Visited a few times recently.
  for (int i = 0; i < 3; ++i) Visit(*f.store, "https://docs.new.example/", kNow - kHour + i);
  // Typed once, recently.
  Visit(*f.store, "https://docs.typed.example/", kNow - kHour, Transition::kTyped);
  // Recent and typed: 3 link visits (3 * 100) == 1 typed visit (3 * 100);
  // the old one has 10 * 10.
  auto r = f.store->Suggest("docs", 8);
  ASSERT_EQ(r.items.size(), 3u);
  EXPECT_EQ(r.items[2].url, "https://docs.old.example/");
  // A second typed visit puts it clearly first.
  Visit(*f.store, "https://docs.typed.example/", kNow - 1, Transition::kTyped);
  r = f.store->Suggest("docs", 8);
  EXPECT_EQ(r.items[0].url, "https://docs.typed.example/");
  EXPECT_EQ(r.inline_completion, ".typed.example");
}

TEST(HistoryStore, FrecencyDecaysOnRefresh) {
  Fixture f = Open();
  for (int i = 0; i < 4; ++i) Visit(*f.store, "https://fade.example/", kNow + i);
  Visit(*f.store, "https://fresh.example/", kNow + 40 * kDay);
  // Recorded 40 days later, but the fade visits still carry their old weight.
  *f.now = kNow + 40 * kDay;
  Visit(*f.store, "https://fresh.example/", kNow + 40 * kDay + 1);
  // fade: 4 visits x 100 (stale) = 400 > fresh: 2 x 100 = 200.
  EXPECT_EQ(f.store->Suggest("f", 8).items[0].url, "https://fade.example/");
  ASSERT_TRUE(f.store->RefreshFrecency());
  // fade: 4 x 30 (31..90 days) = 120 < 200.
  EXPECT_EQ(f.store->Suggest("f", 8).items[0].url, "https://fresh.example/");
}

TEST(HistoryStore, SuggestPrefersPrefixAndSiteRoot) {
  Fixture f = Open();
  // Word match with more visits vs. a host-prefix match.
  for (int i = 0; i < 2; ++i) {
    Visit(*f.store, "https://news.example/story-about-rust", kNow - kHour + i, Transition::kLink, "Rust story");
  }
  Visit(*f.store, "https://rust-lang.org/", kNow - kHour);
  Visit(*f.store, "https://rust-lang.org/learn/get-started", kNow - kHour);
  auto r = f.store->Suggest("rust", 8);
  ASSERT_EQ(r.items.size(), 3u);
  EXPECT_EQ(r.items[0].url, "https://rust-lang.org/");  // Prefix x4, root x1.5.
  EXPECT_EQ(r.items[1].url, "https://rust-lang.org/learn/get-started");
  EXPECT_EQ(r.items[2].url, "https://news.example/story-about-rust");
  EXPECT_EQ(r.inline_completion, "-lang.org");
  EXPECT_EQ(f.store->Suggest("rust", 2).items.size(), 2u);  // Limit.
}

TEST(HistoryStore, SuggestHandlesHostileInput) {
  Fixture f = Open();
  Visit(*f.store, "https://example.com/", kNow, Transition::kTyped, "Example");
  for (const char* text : {"'", "\"", "\" OR 1=1 --", "'; DROP TABLE urls; --", "*", "NEAR(", "%", "_", "\\",
                           "\xF4\x8F\xBF\xBF", "   ", ""}) {
    auto r = f.store->Suggest(text, 8);
    EXPECT_TRUE(r.items.empty()) << text;
  }
  EXPECT_TRUE(f.store->Suggest(std::string(kMaxQueryBytes + 1, 'e'), 8).items.empty());
  EXPECT_TRUE(f.store->Suggest("\xC3", 8).items.empty());
  EXPECT_EQ(f.store->UrlCount(), 1);
  EXPECT_EQ(f.store->Suggest("exa", 8).items.size(), 1u);
}

TEST(HistoryStore, SuggestIsFastOnLargeHistory) {
  Fixture f = Open();
  // 50k URLs over 1000 hosts, inserted directly for speed.
  ASSERT_TRUE(f.db->BeginTransaction());
  auto ins = f.db->Prepare(
      "INSERT INTO urls(url, url_key, host, title, visit_count, typed_count, last_visit)"
      " VALUES (?1, ?2, ?3, ?4, ?5, 0, ?6);");
  for (int i = 0; i < 50000; ++i) {
    const std::string host = "site" + std::to_string(i % 1000) + ".example";
    const std::string key = host + "/page/" + std::to_string(i);
    ASSERT_TRUE(ins->Bind(1, "https://" + key)
                    .Bind(2, key)
                    .Bind(3, host)
                    .Bind(4, "Page number " + std::to_string(i) + " about topic" + std::to_string(i % 97))
                    .Bind(5, 1 + i % 13)
                    .Bind(6, kNow - (i % 400) * kDay)
                    .Run());
    ins->Reset();
  }
  ASSERT_TRUE(f.db->Commit());
  ASSERT_TRUE(f.store->RefreshFrecency());

  double worst_ms = 0;
  for (const char* text : {"s", "si", "site1", "site12.example/page/1", "page", "topic5", "number 42"}) {
    const auto start = std::chrono::steady_clock::now();
    auto r = f.store->Suggest(text, 8);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    worst_ms = std::max(worst_ms, ms);
    std::printf("[history]   %-24s %.2f ms\n", text, ms);
    EXPECT_FALSE(r.items.empty()) << text;
  }
  std::printf("[history] worst suggest time on 50k URLs: %.2f ms\n", worst_ms);
  // OMN-004 budget is 30 ms end to end; leave headroom for slow CI machines.
  EXPECT_LT(worst_ms, 40.0);
}

// ------------------------------------------------------------------ search

TEST(HistoryStore, SearchPagesNewestFirst) {
  Fixture f = Open();
  for (int i = 0; i < 25; ++i) {
    Visit(*f.store, "https://site" + std::to_string(i % 5) + ".example/", kNow - i * kHour, Transition::kLink,
          i % 5 == 0 ? "Zero site" : "Other site");
  }
  // Two visits at the very same millisecond must not be lost at a page edge.
  Visit(*f.store, "https://tie-a.example/", kNow - 100 * kHour);
  Visit(*f.store, "https://tie-b.example/", kNow - 100 * kHour);

  std::vector<VisitRow> all;
  int64_t before = -1, before_id = 0;
  for (int pages = 0; pages < 20; ++pages) {
    SearchPage p = f.store->Search("", before, before_id, 4);
    all.insert(all.end(), p.items.begin(), p.items.end());
    if (!p.has_more) break;
    before = p.items.back().time;
    before_id = p.items.back().id;
  }
  ASSERT_EQ(all.size(), 27u);
  for (size_t i = 1; i < all.size(); ++i) {
    EXPECT_TRUE(all[i - 1].time > all[i].time || (all[i - 1].time == all[i].time && all[i - 1].id > all[i].id));
  }
  EXPECT_EQ(all[0].time, kNow);

  SearchPage zero = f.store->Search("zero", -1, 0, 100);
  EXPECT_EQ(zero.items.size(), 5u);
  EXPECT_FALSE(zero.has_more);
  EXPECT_EQ(f.store->Search("site3 example", -1, 0, 100).items.size(), 5u);
  EXPECT_EQ(f.store->Search("...", -1, 0, 100).items.size(), 0u);
  EXPECT_EQ(f.store->Search("\" OR *", -1, 0, 100).items.size(), 0u);
}

// --------------------------------------------------------------- top sites

TEST(HistoryStore, TopSitesOnePerHostRecentOnly) {
  Fixture f = Open();
  for (int i = 0; i < 5; ++i) Visit(*f.store, "https://a.example/one", kNow - kHour + i, Transition::kLink, "A1");
  for (int i = 0; i < 3; ++i) Visit(*f.store, "https://www.a.example/two", kNow - kHour + i);
  for (int i = 0; i < 4; ++i) Visit(*f.store, "https://b.example/", kNow - kHour + i, Transition::kLink, "B");
  for (int i = 0; i < 50; ++i) Visit(*f.store, "https://old.example/", kNow - 120 * kDay + i);
  auto top = f.store->TopSites(10);
  ASSERT_EQ(top.size(), 2u);
  EXPECT_EQ(top[0].url, "https://a.example/one");
  EXPECT_EQ(top[0].title, "A1");
  EXPECT_EQ(top[0].visit_count, 5);
  EXPECT_EQ(top[1].url, "https://b.example/");
  EXPECT_EQ(f.store->TopSites(1).size(), 1u);
}

// ----------------------------------------------------------------- deletes

TEST(HistoryStore, DeleteUrlRemovesEverywhere) {
  Fixture f = Open();
  Visit(*f.store, "https://gone.example/", kNow, Transition::kTyped, "Gone");
  Visit(*f.store, "https://gone.example/", kNow + 1);
  Visit(*f.store, "https://kept.example/", kNow);
  ASSERT_TRUE(f.store->DeleteUrl("https://gone.example/"));  // OMN-009 Shift+Delete.
  EXPECT_EQ(f.store->UrlCount(), 1);
  EXPECT_EQ(f.store->VisitCount(), 1);
  EXPECT_TRUE(f.store->Suggest("gone", 8).items.empty());
  EXPECT_EQ(FtsMatches(*f.db, "gone"), 0);
  EXPECT_TRUE(f.store->DeleteUrl("https://never.example/"));  // Unknown: fine.
}

TEST(HistoryStore, DeleteVisitsRecomputesCounts) {
  Fixture f = Open();
  Visit(*f.store, "https://a.example/", kNow - 3 * kHour, Transition::kTyped);
  Visit(*f.store, "https://a.example/", kNow - 2 * kHour, Transition::kLink);
  Visit(*f.store, "https://a.example/", kNow - kHour, Transition::kTyped);
  Visit(*f.store, "https://b.example/", kNow);
  SearchPage p = f.store->Search("", -1, 0, 10);
  ASSERT_EQ(p.items.size(), 4u);
  // Delete the newest visit of a.example and b's only visit.
  ASSERT_TRUE(f.store->DeleteVisits({p.items[0].id, p.items[1].id}));
  EXPECT_EQ(f.store->UrlCount(), 1);
  auto r = f.store->Suggest("a.example", 8);
  ASSERT_EQ(r.items.size(), 1u);
  EXPECT_EQ(r.items[0].visit_count, 2);
  EXPECT_EQ(r.items[0].typed_count, 1);
  EXPECT_EQ(r.items[0].last_visit, kNow - 2 * kHour);
  EXPECT_TRUE(f.store->DeleteVisits({999999}));
}

TEST(HistoryStore, DeleteRangeIsInclusive) {
  Fixture f = Open();
  for (int i = 0; i < 10; ++i) Visit(*f.store, "https://r.example/" + std::to_string(i), kNow - i * kHour);
  Visit(*f.store, "https://r.example/0", kNow - 20 * kHour);  // Second visit, outside the range.
  ASSERT_TRUE(f.store->DeleteRange(kNow - 5 * kHour, kNow - 2 * kHour));
  EXPECT_EQ(f.store->VisitCount(), 7);
  EXPECT_EQ(f.store->UrlCount(), 6);
  ASSERT_TRUE(f.store->DeleteRange(kNow - kHour, kNow));
  // r.example/0 keeps its older visit and moves back in time.
  auto r = f.store->Suggest("r.example/0", 8);
  ASSERT_EQ(r.items.size(), 1u);
  EXPECT_EQ(r.items[0].last_visit, kNow - 20 * kHour);
  EXPECT_EQ(r.items[0].visit_count, 1);
  EXPECT_TRUE(f.store->DeleteRange(kNow, kNow - kDay));  // Empty range: no-op.
  EXPECT_EQ(f.store->VisitCount(), 5);
}

TEST(HistoryStore, DeleteHostIncludesSubdomainsOnly) {
  Fixture f = Open();
  Visit(*f.store, "https://example.com/", kNow);
  Visit(*f.store, "https://www.example.com/a", kNow);
  Visit(*f.store, "https://docs.example.com/b", kNow);
  Visit(*f.store, "https://badexample.com/", kNow);
  Visit(*f.store, "https://example.org/", kNow);
  ASSERT_TRUE(f.store->DeleteHost("example.com"));
  EXPECT_EQ(f.store->UrlCount(), 2);
  EXPECT_EQ(f.store->VisitCount(), 2);
  EXPECT_EQ(f.store->Suggest("badexample", 8).items.size(), 1u);
}

TEST(HistoryStore, ClearAllEmptiesEverything) {
  Fixture f = Open();
  Visit(*f.store, "https://a.example/", kNow, Transition::kTyped, "Alpha");
  Visit(*f.store, "https://b.example/", kNow, Transition::kTyped, "Beta");
  ASSERT_TRUE(f.store->AddExcludedHost("x.example"));
  ASSERT_TRUE(f.store->ClearAll());
  EXPECT_EQ(f.store->UrlCount(), 0);
  EXPECT_EQ(f.store->VisitCount(), 0);
  EXPECT_EQ(FtsMatches(*f.db, "alpha"), 0);
  EXPECT_TRUE(f.store->ExcludedHosts().size() == 1u);  // Settings survive.
  Visit(*f.store, "https://a.example/", kNow, Transition::kTyped, "Alpha again");
  EXPECT_EQ(FtsMatches(*f.db, "alpha"), 1);
  EXPECT_TRUE(f.db->CheckIntegrity());
}

// --------------------------------------------------------------- retention

TEST(HistoryStore, RetentionPrunesOldVisits) {
  Fixture f = Open();
  EXPECT_EQ(f.store->RetentionDays(), kDefaultRetentionDays);
  Visit(*f.store, "https://old.example/", kNow - 400 * kDay);
  Visit(*f.store, "https://both.example/", kNow - 380 * kDay);
  Visit(*f.store, "https://both.example/", kNow - 10 * kDay);
  Visit(*f.store, "https://new.example/", kNow - kDay);
  ASSERT_TRUE(f.store->PruneExpired());
  EXPECT_EQ(f.store->UrlCount(), 2);
  EXPECT_EQ(f.store->VisitCount(), 2);
  EXPECT_TRUE(f.store->Suggest("old.example", 8).items.empty());

  ASSERT_TRUE(f.store->SetRetentionDays(7));
  ASSERT_TRUE(f.store->PruneExpired());
  EXPECT_EQ(f.store->UrlCount(), 1);

  ASSERT_TRUE(f.store->SetRetentionDays(0));  // Forever.
  Visit(*f.store, "https://ancient.example/", kNow - 5000 * kDay);
  ASSERT_TRUE(f.store->PruneExpired());
  EXPECT_EQ(f.store->UrlCount(), 2);

  EXPECT_FALSE(f.store->SetRetentionDays(-1));
  EXPECT_FALSE(f.store->SetRetentionDays(kMaxRetentionDays + 1));
  EXPECT_EQ(f.store->RetentionDays(), 0);
}

TEST(HistoryStore, ExcludedHostLimits) {
  Fixture f = Open();
  EXPECT_FALSE(f.store->AddExcludedHost(""));
  for (size_t i = 0; i < kMaxExcludedHosts; ++i) {
    ASSERT_TRUE(f.store->AddExcludedHost("h" + std::to_string(i) + ".example"));
  }
  EXPECT_TRUE(f.store->AddExcludedHost("h1.example"));  // Already there.
  EXPECT_FALSE(f.store->AddExcludedHost("one-too-many.example"));
}
