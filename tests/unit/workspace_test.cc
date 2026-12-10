// Covers: WRK-001 (workspace documents: kinds, ids, titles, create / get / save with revisions and conflicts / list /
// delete / restore within 30 days / the recently deleted list (WRK-007) / duplicate / purge after 30 days, the bridge's JSON replies; the sidebar menu pref)

#include <memory>
#include <set>
#include <string>

#include "app/features/workspace/core/workspace_menu.h"
#include "app/features/workspace/core/workspace_store.h"
#include "app/services/db/database.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::workspace {
namespace {

class WorkspaceStoreTest : public ::testing::Test {
 protected:
  void SetUp() override {
    db_ = db::Database::Open(":memory:");
    ASSERT_TRUE(db_);
    ASSERT_TRUE(db_->Migrate(WorkspaceStore::Migrations()));
    store_ = std::make_unique<WorkspaceStore>(*db_);
  }
  std::unique_ptr<db::Database> db_;
  std::unique_ptr<WorkspaceStore> store_;
};

constexpr char kA[] = "0123456789abcdef";
constexpr char kB[] = "fedcba9876543210";
constexpr char kC[] = "00000000000000aa";

TEST(Workspace, KindsAndIds) {
  for (Kind k : kKinds) {
    EXPECT_EQ(ParseKind(KindName(k)), k);
    EXPECT_FALSE(DefaultTitle(k).empty());
  }
  EXPECT_EQ(KindName(Kind::kMindmap), "mindmap");
  EXPECT_EQ(DefaultTitle(Kind::kKanban), "Kanban board");
  EXPECT_FALSE(ParseKind("Kanban"));
  EXPECT_FALSE(ParseKind(""));
  EXPECT_TRUE(IsDocId(kA));
  EXPECT_FALSE(IsDocId("0123456789ABCDEF"));
  EXPECT_FALSE(IsDocId("0123456789abcde"));
  EXPECT_FALSE(IsDocId("0123456789abcdeg"));
  std::set<std::string> ids;
  for (int i = 0; i < 50; ++i) {
    const std::string id = NewDocId();
    EXPECT_TRUE(IsDocId(id)) << id;
    ids.insert(id);
  }
  EXPECT_EQ(ids.size(), 50u);
  EXPECT_EQ(DocUrl(Kind::kPomodoro, kA), "veyra://pomodoro/?id=0123456789abcdef");
}

TEST(Workspace, CleanTitle) {
  EXPECT_EQ(CleanTitle("  Sprint 12 \n"), "Sprint 12");
  EXPECT_EQ(CleanTitle("a\tb\x01" "c"), "a bc");
  EXPECT_EQ(CleanTitle("   "), "");
  EXPECT_EQ(CleanTitle("\xE3\x80\x80x\xC2\xA0"), "x");  // Ideographic and no-break spaces trimmed.
  EXPECT_EQ(CleanTitle("bad \xC3"), "");                 // Not UTF-8.
  EXPECT_EQ(CleanTitle("\xC0\xAF"), "");                 // Overlong.
  const std::string arabic = "\xD9\x84\xD9\x88\xD8\xAD\xD8\xA9";  // 4 code points.
  std::string long_title;
  for (int i = 0; i < 40; ++i) long_title += arabic;  // 160 code points.
  const std::string cut = CleanTitle(long_title);
  EXPECT_EQ(cut.size(), 120u * 2);  // 120 two-byte code points, never cut inside one.
  EXPECT_EQ(CleanTitle(std::string(119, 'a') + " b"), std::string(119, 'a'));
}

TEST(Workspace, JsonReplies) {
  EXPECT_EQ(JsonString("a\"b\\c\n"), "\"a\\\"b\\\\c\\u000a\"");
  DocMeta m{kA, Kind::kCanvas, "My \"canvas\"", 1, 2, 3, 0};
  EXPECT_EQ(MetaJson(m),
            "{\"id\":\"0123456789abcdef\",\"kind\":\"canvas\",\"title\":\"My \\\"canvas\\\"\",\"createdMs\":1,"
            "\"modifiedMs\":2,\"rev\":3}");
  EXPECT_EQ(DocJson(Doc{m, "{\"v\":1}"}),
            "{\"id\":\"0123456789abcdef\",\"kind\":\"canvas\",\"title\":\"My \\\"canvas\\\"\",\"createdMs\":1,"
            "\"modifiedMs\":2,\"rev\":3,\"data\":{\"v\":1}}");
}

TEST_F(WorkspaceStoreTest, CreateGetSaveAndConflicts) {
  const auto m = store_->Create(kA, Kind::kKanban, "", "", 1000);
  ASSERT_TRUE(m);
  EXPECT_EQ(m->title, "Kanban board");
  EXPECT_EQ(m->rev, 1);
  EXPECT_FALSE(store_->Create(kA, Kind::kKanban, "", "", 1000));  // Taken.
  EXPECT_FALSE(store_->Create("nope", Kind::kKanban, "", "", 1000));
  auto d = store_->Get(kA);
  ASSERT_TRUE(d);
  EXPECT_EQ(d->data, "{}");

  const std::string data = "{\"v\":1,\"cards\":[1,2]}";
  SaveResult r = store_->Save(kA, 1, &data, nullptr, 2000);
  EXPECT_EQ(r.status, SaveStatus::kOk);
  EXPECT_EQ(r.rev, 2);
  // A save based on an old rev: 409 with the current one; nothing changes.
  const std::string other = "{\"v\":9}";
  r = store_->Save(kA, 1, &other, nullptr, 3000);
  EXPECT_EQ(r.status, SaveStatus::kConflict);
  EXPECT_EQ(r.rev, 2);
  d = store_->Get(kA);
  EXPECT_EQ(d->data, data);
  EXPECT_EQ(d->meta.modified_ms, 2000);
  // Rename only: the data stays; a title that cleans to nothing keeps the old one.
  const std::string title = "  Launch plan ";
  r = store_->Save(kA, 2, nullptr, &title, 4000);
  EXPECT_EQ(r.rev, 3);
  d = store_->Get(kA);
  EXPECT_EQ(d->meta.title, "Launch plan");
  EXPECT_EQ(d->data, data);
  const std::string blank = " ";
  EXPECT_EQ(store_->Save(kA, 3, nullptr, &blank, 5000).rev, 4);
  EXPECT_EQ(store_->Get(kA)->meta.title, "Launch plan");
  EXPECT_EQ(store_->Save(kB, 1, &data, nullptr, 5000).status, SaveStatus::kNotFound);
}

TEST_F(WorkspaceStoreTest, ListNewestFirstByKind) {
  store_->Create(kA, Kind::kKanban, "A", "", 1000);
  store_->Create(kB, Kind::kPomodoro, "B", "", 2000);
  store_->Create(kC, Kind::kKanban, "C", "", 3000);
  auto all = store_->List(std::nullopt);
  ASSERT_EQ(all.size(), 3u);
  EXPECT_EQ(all[0].id, kC);
  EXPECT_EQ(all[2].id, kA);
  const std::string data = "{}";
  store_->Save(kA, 1, &data, nullptr, 9000);
  EXPECT_EQ(store_->List(std::nullopt)[0].id, kA);
  auto kanban = store_->List(Kind::kKanban);
  ASSERT_EQ(kanban.size(), 2u);
  EXPECT_EQ(store_->List(Kind::kCanvas).size(), 0u);
  EXPECT_EQ(store_->List(std::nullopt, 1).size(), 1u);
}

TEST_F(WorkspaceStoreTest, DeleteRestoreAndPurge) {
  constexpr int64_t kDay = 24LL * 60 * 60 * 1000;
  store_->Create(kA, Kind::kMindmap, "Ideas", "{\"n\":1}", 1000);
  store_->Create(kB, Kind::kMindmap, "Old", "", 1000);
  EXPECT_TRUE(store_->Delete(kA, 10 * kDay));
  EXPECT_FALSE(store_->Delete(kA, 10 * kDay));  // Already deleted.
  EXPECT_FALSE(store_->Get(kA));
  EXPECT_TRUE(store_->Get(kA, true));
  EXPECT_EQ(store_->List(std::nullopt).size(), 1u);
  const std::string data = "{}";
  EXPECT_EQ(store_->Save(kA, 2, &data, nullptr, 11 * kDay).status, SaveStatus::kNotFound);
  // Restored within 30 days: back with its data and a new rev.
  EXPECT_TRUE(store_->Restore(kA, 39 * kDay));
  auto d = store_->Get(kA);
  ASSERT_TRUE(d);
  EXPECT_EQ(d->data, "{\"n\":1}");
  EXPECT_EQ(d->meta.rev, 3);
  EXPECT_TRUE(store_->Restore(kA, 39 * kDay));  // Live: nothing to do.
  // Too late: not restorable, and the purge removes it.
  EXPECT_TRUE(store_->Delete(kB, 10 * kDay));
  EXPECT_FALSE(store_->Restore(kB, 40 * kDay));
  EXPECT_EQ(store_->PurgeDeleted(40 * kDay - 1), 0);
  EXPECT_EQ(store_->PurgeDeleted(40 * kDay), 1);
  EXPECT_FALSE(store_->Get(kB, true));
  EXPECT_TRUE(store_->Get(kA));
  EXPECT_FALSE(store_->Restore(kC, 40 * kDay));
}

TEST_F(WorkspaceStoreTest, RecentlyDeletedList) {
  // WRK-007: the sidebar menu's "Recently deleted": newest deleted first, only what Restore can still bring back.
  constexpr int64_t kDay = 24LL * 60 * 60 * 1000;
  store_->Create(kA, Kind::kKanban, "Board", "{}", 1000);
  store_->Create(kB, Kind::kCanvas, "Sketch", "{}", 1000);
  store_->Create(kC, Kind::kMindmap, "Live", "{}", 1000);
  EXPECT_TRUE(store_->ListDeleted(5 * kDay).empty());
  ASSERT_TRUE(store_->Delete(kA, 1 * kDay));
  ASSERT_TRUE(store_->Delete(kB, 2 * kDay));
  auto gone = store_->ListDeleted(5 * kDay);
  ASSERT_EQ(gone.size(), 2u);
  EXPECT_EQ(gone[0].id, kB);
  EXPECT_EQ(gone[1].id, kA);
  EXPECT_EQ(gone[1].deleted_ms, 1 * kDay);
  EXPECT_NE(MetaJson(gone[1]).find("\"deletedMs\":" + std::to_string(1 * kDay)), std::string::npos);
  EXPECT_EQ(MetaJson(*store_->GetMeta(kC)).find("deletedMs"), std::string::npos);  // Live: no deletedMs.
  EXPECT_EQ(store_->ListDeleted(5 * kDay, 1).size(), 1u);
  // 30 days after its delete a document is not restorable any more, so not listed (the purge removes it).
  gone = store_->ListDeleted(31 * kDay);
  ASSERT_EQ(gone.size(), 1u);
  EXPECT_EQ(gone[0].id, kB);
  EXPECT_FALSE(store_->Restore(kA, 31 * kDay));
  // Restored: back in the live list, out of this one.
  EXPECT_TRUE(store_->Restore(kB, 31 * kDay));
  EXPECT_TRUE(store_->ListDeleted(31 * kDay).empty());
  EXPECT_EQ(store_->List(std::nullopt).size(), 2u);
}

TEST_F(WorkspaceStoreTest, Duplicate) {
  store_->Create(kA, Kind::kCanvas, std::string(118, 'x'), "{\"s\":[1]}", 1000);
  auto copy = store_->Duplicate(kA, kB, 2000);
  ASSERT_TRUE(copy);
  EXPECT_EQ(copy->title, std::string(118, 'x') + " c");  // Cut to 120 characters.
  EXPECT_EQ(copy->rev, 1);
  EXPECT_EQ(copy->kind, Kind::kCanvas);
  EXPECT_EQ(store_->Get(kB)->data, "{\"s\":[1]}");
  EXPECT_FALSE(store_->Duplicate(kC, "1111111111111111", 2000));
}

TEST(WorkspaceMenu, NormalizesThePref) {
  EXPECT_EQ(DefaultMenuPref(), "kanban,canvas,mindmap,dashboard,pomodoro,vault,stash");
  EXPECT_EQ(NormalizeMenuPref(""), DefaultMenuPref());
  EXPECT_EQ(NormalizeMenuPref("pomodoro,!kanban,x,pomodoro,!!canvas,,stash"),
            "pomodoro,!kanban,stash,canvas,mindmap,dashboard,vault");
  EXPECT_EQ(NormalizeMenuPref("!vault,!stash"), "!vault,!stash,kanban,canvas,mindmap,dashboard,pomodoro");
  EXPECT_EQ(NormalizeMenuPref(std::string(600, ',') + "kanban"), DefaultMenuPref());
}

}  // namespace
}  // namespace veyra::workspace
