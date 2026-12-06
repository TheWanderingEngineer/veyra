// Covers: RL-001 (reading list store: add, order, remove, read state, progress, item IDs), RL-002 (the
// "readinglist" sync collection: record round trip, merge laws, deletes and re-adds, validation, the adapter on
// simulated devices converging under random edits, clock skew and offline periods), RL-003 (offline copies: snapshot
// stripping, size cap and eviction), PG-006 (the readerable check, page metadata, reading time).

#include <algorithm>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include "app/features/readinglist/core/page_snapshot.h"
#include "app/features/readinglist/core/reading_list_store.h"
#include "app/features/readinglist/core/reading_list_sync_access.h"
#include "app/features/readinglist/core/reading_list_url.h"
#include "app/features/sync/collections/core/readinglist_sync.h"
#include "tests/gtest/include/gtest/gtest.h"
#include "tests/unit/sync_sim_harness.h"

namespace veyra {
namespace {

using readinglist::ArticleInfo;
using readinglist::Entry;
using readinglist::ReadingListStore;
using sync::pb::PlainRecord;

// ------------------------------------------------------------------ URLs

TEST(ReadingListUrl, SaveableNormalizedAndStableIds) {
  using namespace readinglist;
  EXPECT_TRUE(IsSaveableUrl("https://example.com/a?b=c#d"));
  EXPECT_TRUE(IsSaveableUrl("http://example.com"));
  EXPECT_FALSE(IsSaveableUrl("ftp://example.com/"));
  EXPECT_FALSE(IsSaveableUrl("veyra://settings/"));
  EXPECT_FALSE(IsSaveableUrl("javascript:alert(1)"));
  EXPECT_FALSE(IsSaveableUrl("https:///nohost"));
  EXPECT_FALSE(IsSaveableUrl("https://exa mple.com/"));
  EXPECT_FALSE(IsSaveableUrl("https://example.com/\n"));
  EXPECT_FALSE(IsSaveableUrl("https://example.com/" + std::string(5000, 'a')));

  EXPECT_EQ(NormalizeUrl("HTTPS://Example.COM/Path?Q=1#frag"), "https://example.com/Path?Q=1");
  const std::string id = ItemIdForUrl("https://example.com/a");
  EXPECT_TRUE(IsItemId(id));
  EXPECT_EQ(id.size(), 32u);
  EXPECT_EQ(id, ItemIdForUrl("https://EXAMPLE.com/a#section-2"));
  EXPECT_NE(id, ItemIdForUrl("https://example.com/b"));
  EXPECT_EQ(ItemIdForUrl("veyra://x/"), "");
  EXPECT_FALSE(IsItemId("ABCDEF0123456789abcdef0123456789"));
  EXPECT_FALSE(IsItemId("abc"));
  EXPECT_EQ(SiteOfUrl("https://www.news.example/x"), "news.example");
  EXPECT_EQ(CleanText("  a\n\tb \x01 c  ", 100), "a b c");
  // UTF-8 safe cuts.
  EXPECT_EQ(CleanText("\xD8\xA7\xD9\x84\xD9\x82", 3), "\xD8\xA7");
}

// ------------------------------------------------------------------ page analysis

std::string Paragraphs(int n, const std::string& text) {
  std::string out;
  for (int i = 0; i < n; ++i) out += "<p>" + text + "</p>\n";
  return out;
}

const char kLong[] =
    "Reading slowly is not about speed but attention: the sentence, the turn of a phrase, the small pause before "
    "the next idea arrives and settles into place on the page.";

TEST(ReadingListPage, ReaderableArticleAndMetadata) {
  const std::string html =
      "<!doctype html><html lang=\"en-GB\"><head><title>Tab title</title>"
      "<meta property=\"og:title\" content=\"The quiet art\">"
      "<meta property=\"og:site_name\" content=\"Example Journal\">"
      "<meta name=\"description\" content=\"About slow reading.\">"
      "<meta property=\"og:image\" content=\"/img/lead.jpg\">"
      "<script>var x = '<p>not text</p>';</script></head><body><nav><p>" +
      std::string(kLong) + "</p></nav><article>" + Paragraphs(8, kLong) + "</article></body></html>";
  const readinglist::PageMeta m = readinglist::AnalyzePage(html, "https://example.com/post");
  EXPECT_TRUE(m.readerable);
  EXPECT_GT(m.score, 20);
  EXPECT_EQ(m.title, "The quiet art");
  EXPECT_EQ(m.site, "Example Journal");
  EXPECT_EQ(m.excerpt, "About slow reading.");
  EXPECT_EQ(m.lead_image, "https://example.com/img/lead.jpg");
  EXPECT_EQ(m.lang, "en-GB");
  EXPECT_GT(m.text_chars, 8 * 100u);
}

TEST(ReadingListPage, TitleWithoutSiteName) {
  auto title = [](std::string_view head, std::string_view url) {
    return readinglist::AnalyzePage(std::string("<head>") + std::string(head) + "</head>", url).title;
  };
  const std::string site = "<meta property=\"og:site_name\" content=\"Example News\">";
  EXPECT_EQ(title(site + "<title>The story | Example News</title>", "https://news.example/a"), "The story");
  EXPECT_EQ(title(site + "<title>EXAMPLE NEWS - The story</title>", "https://news.example/a"), "The story");
  // The host (without www.) counts as the site name; an en dash separates.
  EXPECT_EQ(title("<title>The story \xE2\x80\x93 e.com</title>", "https://www.e.com/a"), "The story");
  // Other separators and names stay; a title that is only the site name stays.
  EXPECT_EQ(title(site + "<title>Part one | Part two</title>", "https://news.example/a"), "Part one | Part two");
  EXPECT_EQ(title(site + "<title>Example News</title>", "https://news.example/a"), "Example News");
}

TEST(ReadingListPage, NotReaderable) {
  // Short pages, link lists and hidden text are not articles.
  EXPECT_FALSE(readinglist::AnalyzePage("<p>Hello</p>", "https://e.com/").readerable);
  std::string links = "<ul>";
  for (int i = 0; i < 40; ++i) links += "<li><a href=\"/x\">Link number " + std::to_string(i) + "</a></li>";
  EXPECT_FALSE(readinglist::AnalyzePage(links + "</ul>", "https://e.com/").readerable);
  const std::string hidden = "<div style=\"display:none\">" + Paragraphs(8, kLong) + "</div>";
  EXPECT_FALSE(readinglist::AnalyzePage(hidden, "https://e.com/").readerable);
  const std::string unlikely = "<div class=\"comment-list\">" + Paragraphs(8, kLong) + "</div>";
  EXPECT_FALSE(readinglist::AnalyzePage(unlikely, "https://e.com/").readerable);
  // Lead images must be https.
  EXPECT_EQ(readinglist::AnalyzePage("<meta property=\"og:image\" content=\"http://e.com/a.jpg\">", "http://e.com/")
                .lead_image,
            "");
}

TEST(ReadingListPage, ArabicArticle) {
  const std::string ar =
      "\xD8\xA7\xD9\x84\xD9\x82\xD8\xB1\xD8\xA7\xD8\xA1\xD8\xA9 \xD8\xA7\xD9\x84\xD8\xA8\xD8\xB7\xD9\x8A\xD8\xA6\xD8\xA9 ";
  std::string para;
  for (int i = 0; i < 12; ++i) para += ar;
  const std::string html = "<html lang=\"ar\" dir=\"rtl\"><body><article>" + Paragraphs(8, para) + "</article></body></html>";
  const readinglist::PageMeta m = readinglist::AnalyzePage(html, "https://ar.example/x");
  EXPECT_TRUE(m.readerable);
  EXPECT_EQ(m.lang, "ar");
  EXPECT_EQ(m.dir, "rtl");
}

TEST(ReadingListPage, SnapshotStripsActiveContent) {
  const std::string html =
      "<html><head><script>alert(1)</script><style>p{}</style><link rel=stylesheet href=x.css>"
      "<base href=\"https://evil.example/\"></head><body><!-- comment --><p onclick=\"x()\">Text</p>"
      "<iframe src=\"https://ads.example/\"></iframe><svg><script>y()</script></svg><template><p>t</p></template>"
      "<video src=v.mp4></video><img src=\"https://e.com/a.jpg\"></body></html>";
  const std::string s = readinglist::StripForSnapshot(html);
  EXPECT_EQ(s.find("alert"), std::string::npos);
  EXPECT_EQ(s.find("<style"), std::string::npos);
  EXPECT_EQ(s.find("<link"), std::string::npos);
  EXPECT_EQ(s.find("<base"), std::string::npos);
  EXPECT_EQ(s.find("comment"), std::string::npos);
  EXPECT_EQ(s.find("<iframe"), std::string::npos);
  EXPECT_EQ(s.find("y()"), std::string::npos);
  EXPECT_EQ(s.find("<template"), std::string::npos);
  EXPECT_EQ(s.find("<video"), std::string::npos);
  EXPECT_NE(s.find("Text"), std::string::npos);
  EXPECT_NE(s.find("https://e.com/a.jpg"), std::string::npos);
  // Capped.
  const std::string big = "<p>" + std::string(3 * 1024 * 1024, 'a') + "</p>";
  EXPECT_LE(readinglist::StripForSnapshot(big).size(), readinglist::kMaxSnapshotBytes);
}

TEST(ReadingListPage, ReadingTime) {
  EXPECT_EQ(readinglist::EstimateMinutes(0, "en"), 1u);
  EXPECT_EQ(readinglist::EstimateMinutes(9870, "en"), 10u);
  EXPECT_EQ(readinglist::EstimateMinutes(6120, "ar"), 10u);
  EXPECT_EQ(readinglist::EstimateMinutes(6120, "fa-IR"), 10u);
  EXPECT_EQ(readinglist::EstimateMinutes(9870, "unknown"), 10u);
}

// ------------------------------------------------------------------ store

class ReadingListStoreTest : public ::testing::Test {
 protected:
  void SetUp() override { db_ = sync::sim::OpenMigrated(ReadingListStore::Migrations()); }
  ReadingListStore Store() { return ReadingListStore(*db_); }
  std::unique_ptr<db::Database> db_;
};

ArticleInfo Info(const std::string& title, int minutes = 3) {
  ArticleInfo i;
  i.title = title;
  i.site = "Example";
  i.minutes = minutes;
  return i;
}

TEST_F(ReadingListStoreTest, AddListOrderAndFillIn) {
  ReadingListStore s = Store();
  bool created = false;
  ASSERT_TRUE(s.Add("https://e.com/1", Info("One"), 100, &created));
  EXPECT_TRUE(created);
  ASSERT_TRUE(s.Add("https://e.com/2", Info("Two"), 200));
  ASSERT_TRUE(s.Add("https://e.com/3", ArticleInfo(), 300));
  EXPECT_FALSE(s.Add("veyra://x/", Info("No"), 400));
  std::vector<Entry> list = s.List();
  ASSERT_EQ(list.size(), 3u);
  EXPECT_EQ(list[0].url, "https://e.com/3");
  EXPECT_EQ(list[2].info.title, "One");
  EXPECT_EQ(list[0].dirty, readinglist::kDirtyAdd | readinglist::kDirtyInfo);
  // Adding again keeps the place and fills in only what was missing.
  std::optional<Entry> again = s.Add("https://e.com/3#x", Info("Three", 7), 500, &created);
  ASSERT_TRUE(again);
  EXPECT_FALSE(created);
  EXPECT_EQ(again->added_ms, 300);
  EXPECT_EQ(again->info.title, "Three");
  again = s.Add("https://e.com/3", Info("Other"), 600);
  EXPECT_EQ(again->info.title, "Three");
  EXPECT_TRUE(s.FindByUrl("https://E.com/3#top"));
  EXPECT_FALSE(s.FindByUrl("https://e.com/4"));
}

TEST_F(ReadingListStoreTest, ReadProgressInfoMarkDirtyUnits) {
  ReadingListStore s = Store();
  const std::string id = s.Add("https://e.com/1", Info("One"), 100)->id;
  Entry e = *s.Get(id);
  e.dirty = 0;
  e.add = {5, "d"};
  ASSERT_TRUE(s.PutEntry(e));
  EXPECT_TRUE(s.SetRead(id, true, 200));
  EXPECT_TRUE(s.SetProgress(id, 2000, 300));
  e = *s.Get(id);
  EXPECT_TRUE(e.read);
  EXPECT_EQ(e.read_ms, 200);
  EXPECT_EQ(e.permille, 1000);
  EXPECT_EQ(e.dirty, readinglist::kDirtyState | readinglist::kDirtyProgress);
  EXPECT_TRUE(s.SetInfo(id, Info("New title")));
  EXPECT_EQ(s.Get(id)->dirty & readinglist::kDirtyInfo, readinglist::kDirtyInfo);
  EXPECT_FALSE(s.SetRead(readinglist::ItemIdForUrl("https://e.com/none"), true, 1));
}

TEST_F(ReadingListStoreTest, RemoveHardDeletesUnsyncedAndTombstonesSynced) {
  ReadingListStore s = Store();
  const std::string a = s.Add("https://e.com/a", Info("A"), 100)->id;
  const std::string b = s.Add("https://e.com/b", Info("B"), 100)->id;
  Entry eb = *s.Get(b);
  eb.add = {sync::HlcFromMs(100), "dev"};
  eb.dirty = 0;
  ASSERT_TRUE(s.PutEntry(eb));
  ASSERT_TRUE(s.SaveOffline(b, "<p>b</p>", "https://e.com/b", 100));
  EXPECT_TRUE(s.Remove(a, 200));
  EXPECT_FALSE(s.Get(a));  // nobody else knew it
  EXPECT_TRUE(s.Remove(b, 200));
  std::optional<Entry> t = s.Get(b);
  ASSERT_TRUE(t);
  EXPECT_FALSE(t->alive);
  EXPECT_EQ(t->url, "");
  EXPECT_EQ(t->dirty, readinglist::kDirtyDelete);
  EXPECT_FALSE(s.GetOffline(b));
  EXPECT_TRUE(s.List().empty());
  EXPECT_EQ(s.All().size(), 1u);
  EXPECT_FALSE(s.Remove(b, 300));
  // Re-adding revives it with every unit pending.
  std::optional<Entry> back = s.Add("https://e.com/b", Info("B2"), 400);
  ASSERT_TRUE(back);
  EXPECT_TRUE(back->alive);
  EXPECT_EQ(back->dirty, readinglist::kDirtyDelete | readinglist::kDirtyAdd | readinglist::kDirtyInfo |
                             readinglist::kDirtyState | readinglist::kDirtyProgress);
  // Tombstones go after 120 days.
  EXPECT_TRUE(s.Remove(b, 500));
  EXPECT_EQ(s.PurgeTombstones(500 + readinglist::kTombstoneRetentionMs - 1), 0);
  EXPECT_EQ(s.PurgeTombstones(500 + readinglist::kTombstoneRetentionMs + 1), 1);
}

TEST_F(ReadingListStoreTest, OfflineCopiesBudgetAndEviction) {
  ReadingListStore s = Store();
  std::vector<std::string> ids;
  for (int i = 0; i < 4; ++i) ids.push_back(s.Add("https://e.com/" + std::to_string(i), Info("x"), 100 + i)->id);
  const std::string page(400, 'p');
  ASSERT_TRUE(s.SaveOffline(ids[0], page, "https://e.com/0", 10, 1000));
  ASSERT_TRUE(s.SaveOffline(ids[1], page, "https://e.com/1", 20, 1000));
  EXPECT_TRUE(s.List()[2].has_offline);
  // A read item's copy goes first, even if it is newer.
  ASSERT_TRUE(s.SetRead(ids[1], true, 30));
  ASSERT_TRUE(s.SaveOffline(ids[2], page, "https://e.com/2", 40, 1000));
  EXPECT_TRUE(s.GetOffline(ids[0]));
  EXPECT_FALSE(s.GetOffline(ids[1]));
  // Then the least recently opened.
  s.TouchOffline(ids[0], 50);
  ASSERT_TRUE(s.SaveOffline(ids[3], page, "https://e.com/3", 60, 1000));
  EXPECT_TRUE(s.GetOffline(ids[0]));
  EXPECT_FALSE(s.GetOffline(ids[2]));
  EXPECT_LE(s.OfflineBytes(), 1000);
  // Too big for the budget, or not in the list: not kept.
  EXPECT_FALSE(s.SaveOffline(ids[0], std::string(2000, 'x'), "https://e.com/0", 70, 1000));
  EXPECT_FALSE(s.SaveOffline(readinglist::ItemIdForUrl("https://e.com/none"), page, "", 80, 1000));
  std::optional<readinglist::OfflineCopy> c = s.GetOffline(ids[0]);
  ASSERT_TRUE(c);
  EXPECT_EQ(c->base_url, "https://e.com/0");
  EXPECT_EQ(c->opened_ms, 50);
}

TEST_F(ReadingListStoreTest, CleanInfoLimits) {
  ArticleInfo i;
  i.title = std::string(2000, 't') + "\n";
  i.excerpt = "a\n\nb";
  i.lead_image = "http://e.com/a.jpg";
  i.minutes = 5000;
  i.dir = "sideways";
  const ArticleInfo c = readinglist::CleanInfo(i);
  EXPECT_LE(c.title.size(), readinglist::kMaxTitleBytes);
  EXPECT_EQ(c.excerpt, "a b");
  EXPECT_EQ(c.lead_image, "");
  EXPECT_EQ(c.minutes, 999);
  EXPECT_EQ(c.dir, "");
}

}  // namespace

// ------------------------------------------------------------------ sync records and merge

namespace sync {
namespace {

std::string Url(int n) { return "https://example.com/article/" + std::to_string(n); }
std::string Id(int n) { return readinglist::ItemIdForUrl(Url(n)); }

PlainRecord Record(int n) {
  PlainRecord r;
  r.schema = kRecordSchema;
  pb::ReadingListItem& m = r.reading_list.emplace();
  m.item_id = Id(n);
  return r;
}

TEST(ReadingListSync, RecordRoundTripKeepsUnknownFields) {
  PlainRecord r = Record(1);
  pb::ReadingListItem& m = *r.reading_list;
  m.url = Lww(Url(1), 100, "a");
  m.info.emplace();
  m.info->title = "T";
  m.info->minutes = 4;
  m.info->lang = "ar";
  m.info->dir = "rtl";
  m.info->hlc = 101;
  m.info->device_id = "a";
  m.state = pb::ReadingListState{true, 102, "b", {}};
  m.progress = pb::ReadingListProgress{500, 103, "c", {}};
  r.hlc = 103;
  r.device_id = "c";
  std::string bytes = pb::EncodeToString(r);
  bytes += std::string("\xA2\x06\x01x", 4);  // field 100 (bytes): a field of a newer client
  PlainRecord back;
  ASSERT_TRUE(pb::Decode(bytes, &back));
  ASSERT_TRUE(back.reading_list);
  EXPECT_EQ(back.reading_list->info->title, "T");
  EXPECT_EQ(back.reading_list->progress->permille, 500u);
  EXPECT_FALSE(back.unknown.empty());
  // Through the store entry and back: the same record (no upload loops), unknown fields kept.
  const readinglist::Entry e = ReadingListEntryOf(NormalizeReadingList(back), nullptr);
  EXPECT_TRUE(e.alive);
  EXPECT_TRUE(e.read);
  EXPECT_EQ(e.permille, 500);
  EXPECT_EQ(e.added_ms, HlcPhysicalMs(100));
  EXPECT_EQ(pb::EncodeToString(ReadingListRecordOf(e)), pb::EncodeToString(NormalizeReadingList(back)));
}

TEST(ReadingListSync, ValidationRejectsForeignOrBrokenRecords) {
  PlainRecord r = Record(1);
  r.reading_list->url = Lww(Url(1), 1, "a");
  EXPECT_TRUE(ValidReadingListRecord(r));
  PlainRecord wrong = r;
  wrong.reading_list->url->value = Url(2);  // URL of another item
  EXPECT_FALSE(ValidReadingListRecord(wrong));
  PlainRecord script = Record(1);
  script.reading_list->url = Lww("javascript:alert(1)", 1, "a");
  EXPECT_FALSE(ValidReadingListRecord(script));
  PlainRecord bad_id = r;
  bad_id.reading_list->item_id = "XYZ";
  EXPECT_FALSE(ValidReadingListRecord(bad_id));
  PlainRecord nul = r;
  nul.reading_list->info.emplace();
  nul.reading_list->info->title = std::string("a\0b", 3);
  EXPECT_FALSE(ValidReadingListRecord(nul));
  PlainRecord big = r;
  big.reading_list->progress = pb::ReadingListProgress{5000, 1, "a", {}};
  EXPECT_FALSE(ValidReadingListRecord(big));
  PlainRecord other;  // not a reading list record
  other.bookmark.emplace();
  EXPECT_FALSE(ValidReadingListRecord(other));
  // A tombstone (no URL) is fine.
  PlainRecord tomb = Record(1);
  tomb.reading_list->deleted_hlc = 5;
  tomb.reading_list->deleted_device = "a";
  EXPECT_TRUE(ValidReadingListRecord(tomb));
  EXPECT_TRUE(NormalizeReadingList(tomb).deleted);
}

TEST(ReadingListSync, DeleteBeatsEarlierEditsAndLaterAddRevives) {
  PlainRecord a = Record(1);  // added at 10, read at 30 on device a
  a.reading_list->url = Lww(Url(1), 10, "a");
  a.reading_list->state = pb::ReadingListState{true, 30, "a", {}};
  PlainRecord b = Record(1);  // b deleted it at 20 (it knew the add)
  b.reading_list->url = Lww(Url(1), 10, "a");
  b.reading_list->deleted_hlc = 20;
  b.reading_list->deleted_device = "b";
  PlainRecord m = MergeReadingList(a, b);
  // The read at 30 came after the delete, but the item's add did not: it stays deleted.
  EXPECT_TRUE(m.deleted);
  EXPECT_FALSE(m.reading_list->url);
  EXPECT_TRUE(m.reading_list->state);  // kept until an add after the delete
  // A concurrent edit older than the delete is dropped.
  PlainRecord c = a;
  c.reading_list->progress = pb::ReadingListProgress{400, 15, "c", {}};
  EXPECT_FALSE(MergeReadingList(c, b).reading_list->progress);
  // Added again after the delete: alive, with only what came after the delete.
  PlainRecord again = b;
  again.reading_list->url = Lww(Url(1), 40, "c");
  PlainRecord m2 = MergeReadingList(again, a);
  EXPECT_FALSE(m2.deleted);
  EXPECT_EQ(m2.reading_list->url->hlc, 40u);
  ASSERT_TRUE(m2.reading_list->state);
  EXPECT_EQ(m2.reading_list->state->hlc, 30u);
  EXPECT_EQ(m2.reading_list->deleted_hlc, 20u);
}

// Random records of one item from a small pool of stamps (ties included).
PlainRecord RandomRecord(std::mt19937& rng) {
  auto pick = [&](int n) { return static_cast<int>(rng() % static_cast<unsigned>(n)); };
  const char* devices[] = {"a", "b", "c"};
  PlainRecord r = Record(7);
  pb::ReadingListItem& m = *r.reading_list;
  if (pick(3)) m.url = Lww(Url(7), static_cast<uint64_t>(1 + pick(8)), devices[pick(3)]);
  if (pick(2)) {
    m.info.emplace();
    m.info->title = "Title " + std::to_string(pick(3));
    m.info->minutes = static_cast<uint32_t>(pick(20));
    m.info->hlc = static_cast<uint64_t>(1 + pick(8));
    m.info->device_id = devices[pick(3)];
  }
  if (pick(2)) m.state = pb::ReadingListState{pick(2) == 1, static_cast<uint64_t>(1 + pick(8)), devices[pick(3)], {}};
  if (pick(2)) m.progress = pb::ReadingListProgress{static_cast<uint32_t>(pick(1001)), static_cast<uint64_t>(1 + pick(8)), devices[pick(3)], {}};
  if (pick(3) == 0) {
    m.deleted_hlc = static_cast<uint64_t>(1 + pick(8));
    m.deleted_device = devices[pick(3)];
  }
  r.hlc = static_cast<uint64_t>(1 + pick(9));
  r.device_id = devices[pick(3)];
  return NormalizeReadingList(r);
}

TEST(ReadingListSync, MergeIsCommutativeAssociativeIdempotent) {
  std::mt19937 rng(20261206);
  auto same = [](const PlainRecord& x, const PlainRecord& y) { return pb::EncodeToString(x) == pb::EncodeToString(y); };
  for (int i = 0; i < 4000; ++i) {
    const PlainRecord a = RandomRecord(rng);
    const PlainRecord b = RandomRecord(rng);
    const PlainRecord c = RandomRecord(rng);
    ASSERT_TRUE(same(MergeReadingList(a, b), MergeReadingList(b, a))) << i;
    ASSERT_TRUE(same(MergeReadingList(MergeReadingList(a, b), c), MergeReadingList(a, MergeReadingList(b, c)))) << i;
    ASSERT_TRUE(same(MergeReadingList(a, a), a)) << i;
    const PlainRecord ab = MergeReadingList(a, b);
    ASSERT_TRUE(same(MergeReadingList(ab, b), ab)) << i;
  }
}

TEST(ReadingListSync, StampingOrdersDeleteAndReAdd) {
  readinglist::Entry e;
  e.id = Id(1);
  e.url = Url(1);
  e.alive = true;
  e.dirty = readinglist::kDirtyDelete | readinglist::kDirtyAdd | readinglist::kDirtyInfo | readinglist::kDirtyState;
  readinglist::Entry s = StampReadingListEntry(e, 100, 101, "d");
  EXPECT_EQ(s.del.hlc, 100u);
  EXPECT_EQ(s.add.hlc, 101u);
  EXPECT_EQ(s.info_stamp.hlc, 101u);
  EXPECT_EQ(s.state.hlc, 101u);
  EXPECT_EQ(s.progress.hlc, 0u);
  EXPECT_EQ(s.dirty, 0);
  EXPECT_FALSE(ReadingListRecordOf(s).deleted);
  // Added, then removed before a sync: the delete is the later event.
  e.alive = false;
  e.url.clear();
  s = StampReadingListEntry(e, 100, 101, "d");
  EXPECT_EQ(s.del.hlc, 101u);
  EXPECT_TRUE(ReadingListRecordOf(s).deleted);
}

// ------------------------------------------------------------------ simulated devices

class FakeReadingListAccess : public readinglist::ReadingListSyncAccess {
 public:
  explicit FakeReadingListAccess(db::Database* db) : db_(db) {}
  void PostDb(std::function<void(db::Database*)> task) override { task(available ? db_ : nullptr); }
  void ChangedFromSync() override { ++changed_from_sync; }
  void SetLocalChangeObserver(std::function<void()> observer) override { observer_ = std::move(observer); }
  void LocalChange() {
    if (observer_) observer_();
  }
  bool available = true;
  int changed_from_sync = 0;

 private:
  db::Database* db_;
  std::function<void()> observer_;
};

constexpr char kColl[] = "readinglist_p1";

// One device: a real store on in-memory SQLite, the real adapter, and the engine's download / upload / conflict
// steps (the same as tests/unit/sync_sim_harness.h's Device, for one collection).
class RlDevice {
 public:
  RlDevice(int index, sim::FakeServer* server, const int64_t* now, int64_t skew)
      : server_(server), clock_(now, skew, "dev" + std::to_string(index)) {
    db_ = sim::OpenMigrated(readinglist::ReadingListStore::Migrations());
    access_ = std::make_unique<FakeReadingListAccess>(db_.get());
    AdapterEnv env;
    env.post_ui = [this](std::function<void()> t) { queue_.push_back(std::move(t)); };
    env.now_ms = [this] { return clock_.wall(); };
    adapter_ = CreateReadingListAdapter([this] { return access_.get(); }, env);
    adapter_->Start(&clock_, [this](OutgoingRecord r) { outbox_[r.natural_id] = std::move(r); });
    Pump();
  }

  readinglist::ReadingListStore Store() { return readinglist::ReadingListStore(*db_); }
  void Changed() {
    access_->LocalChange();
    Pump();
  }
  void Pump() {
    while (!queue_.empty()) {
      auto t = std::move(queue_.front());
      queue_.pop_front();
      t();
    }
  }

  void Sync() {
    Pump();
    if (!online) return;
    uint64_t next = 0;
    bool more = false;
    std::vector<sim::FakeServer::Change> changes = server_->Changes(kColl, last_seq_, 1000, &next, &more);
    if (!changes.empty()) {
      std::vector<IncomingRecord> in;
      for (const auto& ch : changes) in.push_back({ch.record.payload, ch.record.deleted});
      ApplyResult result;
      bool called = false;
      adapter_->ApplyRemoteResult(in, [&](ApplyResult r) {
        result = std::move(r);
        called = true;
      });
      Pump();
      ASSERT_TRUE(called);
      if (!result.applied) return;
      for (const auto& ch : changes) versions_[ch.id] = ch.record.version;
      std::set<std::string> returned;
      for (OutgoingRecord& r : result.upload) {
        returned.insert(r.natural_id);
        outbox_[r.natural_id] = std::move(r);
      }
      for (const auto& ch : changes) {
        auto pending = outbox_.find(ch.id);
        if (pending == outbox_.end() || returned.count(ch.id)) continue;
        OutgoingRecord rebased = adapter_->MergeConflict(pending->second, {ch.record.payload, ch.record.deleted});
        if (sim::Device::SameRecord(rebased.plain_record, ch.record.payload)) {
          outbox_.erase(pending);
        } else {
          pending->second = std::move(rebased);
        }
      }
    }
    last_seq_ = next;
    if (!collected_) {
      collected_ = true;
      adapter_->CollectAll([&](std::vector<OutgoingRecord> out) {
        for (OutgoingRecord& r : out) {
          const auto& recs = server_->Records(kColl);
          auto sr = recs.find(r.natural_id);
          if (sr != recs.end() && sim::Device::SameRecord(r.plain_record, sr->second.payload)) continue;
          outbox_[r.natural_id] = std::move(r);
        }
      });
      Pump();
    }
    std::vector<std::string> ids;
    for (const auto& [id, r] : outbox_) ids.push_back(id);
    for (const std::string& id : ids) {
      OutgoingRecord& r = outbox_[id];
      sim::FakeServer::Record current;
      const uint64_t expected = versions_.count(id) ? versions_[id] : 0;
      if (server_->Put(kColl, id, expected, r.plain_record, r.deleted, &current)) {
        versions_[id] = current.version;
        outbox_.erase(id);
      } else {
        r = adapter_->MergeConflict(r, {current.payload, current.deleted});
        versions_[id] = current.version;
      }
    }
  }

  bool Idle() const { return outbox_.empty() && queue_.empty() && last_seq_ == server_->Head(kColl); }

  // What the user sees, one line per live item.
  std::string View() {
    std::string out;
    std::vector<readinglist::Entry> items = Store().List();
    std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
    for (const readinglist::Entry& e : items) {
      out += e.id + " " + e.url + " read=" + std::to_string(e.read) + " p=" + std::to_string(e.permille) +
             " title=" + e.info.title + " min=" + std::to_string(e.info.minutes) + "\n";
    }
    return out;
  }
  // The canonical records of every row (tombstones included).
  std::string Records() {
    std::string out;
    std::vector<readinglist::Entry> all = Store().All();
    std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
    for (const readinglist::Entry& e : all) out += HexEncode(pb::EncodeToString(ReadingListRecordOf(e))) + "\n";
    return out;
  }

  sim::FakeClock& clock() { return clock_; }
  FakeReadingListAccess& access() { return *access_; }
  bool online = true;

 private:
  sim::FakeServer* server_;
  sim::FakeClock clock_;
  std::unique_ptr<db::Database> db_;
  std::unique_ptr<FakeReadingListAccess> access_;
  std::unique_ptr<CollectionAdapter> adapter_;
  std::deque<std::function<void()>> queue_;
  std::map<std::string, OutgoingRecord> outbox_;
  std::map<std::string, uint64_t> versions_;
  uint64_t last_seq_ = 0;
  bool collected_ = false;
};

bool SettleAll(std::vector<std::unique_ptr<RlDevice>>& devices) {
  for (auto& d : devices) d->online = true;
  for (int round = 0; round < 20; ++round) {
    for (auto& d : devices) d->Sync();
    bool quiet = true;
    for (auto& d : devices) quiet = quiet && d->Idle();
    if (quiet) return true;
  }
  return false;
}

TEST(ReadingListSyncSim, AddReadDeleteReachEveryDevice) {
  sim::FakeServer server;
  int64_t now = 1'800'000'000'000;
  std::vector<std::unique_ptr<RlDevice>> devs;
  for (int i = 0; i < 2; ++i) devs.push_back(std::make_unique<RlDevice>(i, &server, &now, i * 700));
  ASSERT_TRUE(devs[0]->Store().Add(Url(1), readinglist::ArticleInfo{"Slow reading", "Journal", "", "", 4, "en", ""}, now));
  devs[0]->Changed();
  ASSERT_TRUE(SettleAll(devs));
  EXPECT_EQ(devs[1]->View(), devs[0]->View());
  EXPECT_NE(devs[1]->View().find("title=Slow reading"), std::string::npos);
  EXPECT_GT(devs[1]->access().changed_from_sync, 0);
  // Offline copies never travel.
  EXPECT_FALSE(devs[1]->Store().List()[0].has_offline);

  now += 1000;
  ASSERT_TRUE(devs[1]->Store().SetRead(Id(1), true, now));
  ASSERT_TRUE(devs[1]->Store().SetProgress(Id(1), 1000, now));
  devs[1]->Changed();
  ASSERT_TRUE(SettleAll(devs));
  EXPECT_NE(devs[0]->View().find("read=1 p=1000"), std::string::npos);

  now += 1000;
  ASSERT_TRUE(devs[0]->Store().Remove(Id(1), now));
  devs[0]->Changed();
  ASSERT_TRUE(SettleAll(devs));
  EXPECT_EQ(devs[1]->View(), "");
  EXPECT_EQ(devs[0]->Records(), devs[1]->Records());
}

TEST(ReadingListSyncSim, ConcurrentEditsAndOfflineDevicesConverge) {
  for (uint32_t seed = 1; seed <= 12; ++seed) {
    std::mt19937 rng(seed * 7919);
    sim::FakeServer server;
    int64_t now = 1'800'000'000'000;
    std::vector<std::unique_ptr<RlDevice>> devs;
    // Clocks up to 3 minutes apart.
    for (int i = 0; i < 3; ++i) devs.push_back(std::make_unique<RlDevice>(i, &server, &now, (static_cast<int64_t>(rng() % 360'000)) - 180'000));
    for (int step = 0; step < 160; ++step) {
      now += 1 + rng() % 5000;
      RlDevice& d = *devs[rng() % devs.size()];
      const int n = static_cast<int>(rng() % 6);
      readinglist::ReadingListStore s = d.Store();
      switch (rng() % 9) {
        case 0:
        case 1:
          s.Add(Url(n), readinglist::ArticleInfo{"T" + std::to_string(rng() % 3), "", "", "", static_cast<int>(rng() % 9), "", ""},
                d.clock().wall());
          break;
        case 2:
          s.Remove(Id(n), d.clock().wall());
          break;
        case 3:
          s.SetRead(Id(n), rng() % 2 == 0, d.clock().wall());
          break;
        case 4:
          s.SetProgress(Id(n), static_cast<int>(rng() % 1001), d.clock().wall());
          break;
        case 5:
          s.SetInfo(Id(n), readinglist::ArticleInfo{"Edited " + std::to_string(rng() % 4), "S", "", "", 3, "ar", "rtl"});
          break;
        case 6:
          d.online = !d.online;  // goes offline / comes back
          break;
        default:
          d.Sync();
          break;
      }
      d.Changed();
    }
    ASSERT_TRUE(SettleAll(devs)) << "seed " << seed;
    for (size_t i = 1; i < devs.size(); ++i) {
      EXPECT_EQ(devs[i]->View(), devs[0]->View()) << "seed " << seed;
      EXPECT_EQ(devs[i]->Records(), devs[0]->Records()) << "seed " << seed;
    }
    // Nothing more to say: a further round changes nothing.
    const int writes = server.writes();
    for (auto& d : devs) d->Sync();
    EXPECT_EQ(server.writes(), writes) << "seed " << seed;
  }
}

TEST(ReadingListSyncSim, UnavailableStoreRetriesLater) {
  sim::FakeServer server;
  int64_t now = 1'800'000'000'000;
  std::vector<std::unique_ptr<RlDevice>> devs;
  for (int i = 0; i < 2; ++i) devs.push_back(std::make_unique<RlDevice>(i, &server, &now, 0));
  ASSERT_TRUE(devs[0]->Store().Add(Url(3), readinglist::ArticleInfo(), now));
  devs[0]->Changed();
  devs[0]->Sync();
  devs[1]->access().available = false;
  devs[1]->Sync();
  EXPECT_EQ(devs[1]->View(), "");
  devs[1]->access().available = true;
  ASSERT_TRUE(SettleAll(devs));
  EXPECT_EQ(devs[1]->View(), devs[0]->View());
}

}  // namespace
}  // namespace sync
}  // namespace veyra
