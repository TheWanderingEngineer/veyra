// Covers: IMP-001, IMP-003 (writing imported bookmarks and history: non-destructive, no duplicates, report counts,
// bookmark undo)

#include <chrono>
#include <memory>

#include "app/features/bookmarks/core/bookmark_store.h"
#include "app/features/history/core/history_store.h"
#include "app/features/import/core/import_apply.h"
#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::importer;
using veyra::db::Database;
namespace bm = veyra::bookmarks;

namespace {

constexpr char kBookmarks[] = R"json({"roots":{
  "bookmark_bar":{"children":[
    {"type":"url","name":"Example","url":"https://example.com/"},
    {"type":"folder","name":"Work","children":[
      {"type":"url","name":"Docs","url":"https://docs.test/"},
      {"type":"url","name":"Docs again","url":"https://docs.test/"}]},
    {"type":"folder","name":"Empty","children":[]}]},
  "other":{"children":[{"type":"url","name":"مرحبا","url":"https://ar.test/"}]},
  "synced":{"children":[{"type":"url","name":"Phone","url":"https://phone.test/"}]}}})json";

class ImportApplyTest : public ::testing::Test {
 protected:
  void SetUp() override {
    std::string error;
    db_ = Database::Open(":memory:", &error);
    ASSERT_TRUE(db_) << error;
    ASSERT_TRUE(db_->Migrate(bm::BookmarkStore::Migrations(), &error)) << error;
    store_ = std::make_unique<bm::BookmarkStore>(*db_);
  }
  int64_t FolderIn(int64_t parent, const std::string& title) {
    for (const bm::Node& n : store_->Children(parent)) {
      if (n.is_folder() && n.title == title) return n.id;
    }
    return 0;
  }
  std::unique_ptr<Database> db_;
  std::unique_ptr<bm::BookmarkStore> store_;
};

}  // namespace

TEST_F(ImportApplyTest, FolderModeAndRepeatAndUndo) {
  // Veyra already has one of the addresses: it is a duplicate, not imported again.
  ASSERT_EQ(store_->AddBookmark(bm::kBookmarksBarId, -1, "Mine", "https://ar.test/"), bm::Status::kOk);
  const ParsedBookmarks parsed = ParseChromiumBookmarks(kBookmarks);
  ASSERT_TRUE(parsed.ok);
  BookmarkImportResult r = ApplyBookmarks(*store_, parsed, BookmarkMode::kFolder, "Imported from Chrome");
  ASSERT_TRUE(r.ok);
  EXPECT_EQ(r.added, 3);       // example, docs, phone
  EXPECT_EQ(r.duplicates, 2);  // docs twice in the source; ar.test exists
  // The import folder, Work, Mobile bookmarks; no empty folders ("Empty", and "Other bookmarks" whose only item was
  // a duplicate).
  EXPECT_EQ(r.folders, 3);
  const int64_t top = FolderIn(bm::kOtherBookmarksId, "Imported from Chrome");
  ASSERT_NE(top, 0);
  EXPECT_NE(FolderIn(top, "Work"), 0);
  EXPECT_EQ(FolderIn(top, "Empty"), 0);
  EXPECT_EQ(FolderIn(top, "Other bookmarks"), 0);
  EXPECT_NE(FolderIn(top, "Mobile bookmarks"), 0);
  ASSERT_EQ(r.undo_ids.size(), 1u);  // Only the top folder: everything else is inside it.
  EXPECT_EQ(r.undo_ids[0], top);

  // The same import again adds nothing and creates no second folder.
  BookmarkImportResult again = ApplyBookmarks(*store_, parsed, BookmarkMode::kFolder, "Imported from Chrome");
  EXPECT_EQ(again.added, 0);
  EXPECT_EQ(again.folders, 0);
  EXPECT_EQ(again.duplicates, 5);
  EXPECT_TRUE(again.undo_ids.empty());

  // Undo: the import's nodes go to Recently deleted (restorable); the user's own bookmark stays.
  ASSERT_EQ(store_->Remove(r.undo_ids), bm::Status::kOk);
  EXPECT_EQ(FolderIn(bm::kOtherBookmarksId, "Imported from Chrome"), 0);
  EXPECT_EQ(store_->FindByUrl("https://ar.test/").size(), 1u);
  EXPECT_TRUE(store_->FindByUrl("https://example.com/").empty());
}

TEST_F(ImportApplyTest, MergeModeUsesOwnRootsAndFolders) {
  int64_t work = 0;
  ASSERT_EQ(store_->AddFolder(bm::kBookmarksBarId, -1, "Work", &work), bm::Status::kOk);
  ASSERT_EQ(store_->AddBookmark(work, -1, "Old", "https://old.test/"), bm::Status::kOk);
  const ParsedBookmarks parsed = ParseChromiumBookmarks(kBookmarks);
  BookmarkImportResult r = ApplyBookmarks(*store_, parsed, BookmarkMode::kMerge, "unused");
  ASSERT_TRUE(r.ok);
  EXPECT_EQ(r.added, 4);
  EXPECT_EQ(r.folders, 0);  // "Work" merged into the existing one; "Empty" never created.
  EXPECT_EQ(store_->Children(work).size(), 2u);
  EXPECT_EQ(store_->FindByUrl("https://phone.test/")[0].parent_id, bm::kOtherBookmarksId);
  // Undo ids: each new item at the top of what existed (example.com, docs in the existing Work, ar, phone).
  EXPECT_EQ(r.undo_ids.size(), 4u);
  ASSERT_EQ(store_->Remove(r.undo_ids), bm::Status::kOk);
  EXPECT_EQ(store_->Children(work).size(), 1u);
}

TEST_F(ImportApplyTest, ManyBookmarks) {
  std::string json = R"({"roots":{"other":{"children":[)";
  for (int i = 0; i < 3000; ++i) {
    if (i) json += ',';
    json += R"({"type":"url","name":"n","url":"https://many.test/)" + std::to_string(i) + "\"}";
  }
  json += "]}}}";
  BookmarkImportResult r = ApplyBookmarks(*store_, ParseChromiumBookmarks(json), BookmarkMode::kFolder, "Imported");
  EXPECT_EQ(r.added, 3000);
  EXPECT_EQ(store_->CountLive(), 3000 + 2);
}

TEST(ImportApplyHistory, AddsOnceAndRespectsRules) {
  std::string error;
  auto db = Database::Open(":memory:", &error);
  ASSERT_TRUE(db);
  ASSERT_TRUE(db->Migrate(veyra::history::HistoryStore::Migrations(), &error)) << error;
  const int64_t now = 1765000000000;  // 2025-12
  {
    veyra::history::HistoryStore store(*db, [&] { return now; });
    ASSERT_TRUE(store.AddExcludedHost("private.test"));
    ASSERT_EQ(store.RecordVisit("https://a.test/", veyra::history::Transition::kLink, now - 5000),
              veyra::history::HistoryStore::RecordResult::kRecorded);
  }
  std::vector<ChromiumVisit> visits = {
      {"https://a.test/", "A title", now - 5000, false},       // Veyra has this very visit: duplicate
      {"https://a.test/", "A title", now - 4000, true},        // same page, another time
      {"https://b.test/\xD8\xA8", "\xD8\xA8 B", now - 3000, false},
      {"https://private.test/x", "secret", now - 2000, false},  // excluded host
      {"https://old.test/", "too old", now - 400LL * 86400000, false},  // beyond 365 days
      {"chrome://settings/", "", now - 1000, false},
  };
  HistoryImportResult r = ApplyHistory(*db, visits, now);
  ASSERT_TRUE(r.ok);
  EXPECT_EQ(r.added, 2);
  EXPECT_EQ(r.pages, 2);
  EXPECT_EQ(r.duplicates, 1);
  EXPECT_EQ(r.skipped, 3);
  // Running it again adds nothing.
  HistoryImportResult again = ApplyHistory(*db, visits, now);
  EXPECT_EQ(again.added, 0);
  EXPECT_EQ(again.duplicates, 3);
  veyra::history::HistoryStore store(*db, [&] { return now; });
  EXPECT_EQ(store.VisitCount(), 3);
  EXPECT_EQ(store.UrlCount(), 2);
  // The title came from the import (Veyra had none for a.test) and the page is found by search.
  auto page = store.Search("title", -1, 0, 10);  // -1: no paging cursor.
  ASSERT_FALSE(page.items.empty());
  EXPECT_EQ(page.items[0].title, "A title");
}

TEST(ImportApplyHistory, ManyVisitsAreFast) {
  auto db = Database::Open(":memory:");
  ASSERT_TRUE(db->Migrate(veyra::history::HistoryStore::Migrations()));
  const int64_t now = 1765000000000;
  std::vector<ChromiumVisit> visits;
  for (int i = 0; i < 20000; ++i) visits.push_back({"https://p" + std::to_string(i % 4000) + ".test/", "t", now - i * 1000, false});
  const auto t0 = std::chrono::steady_clock::now();
  HistoryImportResult r = ApplyHistory(*db, visits, now);
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
  ASSERT_TRUE(r.ok);
  EXPECT_EQ(r.added, 20000);
  EXPECT_EQ(r.pages, 4000);
  EXPECT_LT(ms, 15000);
}
