// Covers: PIN-002 (pinned tabs persist), GRP-001 (groups persist with name,
// color and collapsed state), TAB-002 (a tab moved to another window keeps
// its session entry), MEM-006 (placeholder favicons), SES-001, SES-002
// (schema migration keeps existing sessions)

#include <string>
#include <vector>

#include "app/features/session/core/session_model.h"
#include "app/features/session/core/session_store.h"
#include "tests/gtest/include/gtest/gtest.h"

using veyra::db::Database;
using veyra::session::ClosedItem;
using veyra::session::ClosedKind;
using veyra::session::GroupState;
using veyra::session::SavedGroup;
using veyra::session::SavedTab;
using veyra::session::SavedWindow;
using veyra::session::SessionData;
using veyra::session::SessionModel;
using veyra::session::SessionStore;
using veyra::session::TabState;

namespace {

const char kIcon[] = "data:image/png;base64,iVBORw0KGgo=";

TabState Tab(int window, int id, const std::string& url, bool pinned = false,
             int group = 0, bool active = false) {
  TabState t;
  t.window_id = window;
  t.tab_id = id;
  t.url = url;
  t.title = "T " + url;
  t.pinned = pinned;
  t.group_id = group;
  t.active = active;
  return t;
}

std::unique_ptr<Database> OpenMigrated() {
  std::string error;
  auto db = Database::Open(":memory:", &error);
  EXPECT_TRUE(db) << error;
  EXPECT_TRUE(db->Migrate(SessionStore::Migrations(), &error)) << error;
  return db;
}

std::vector<std::string> Urls(const SavedWindow& w) {
  std::vector<std::string> out;
  for (const SavedTab& t : w.tabs) out.push_back(t.url);
  return out;
}

}  // namespace

TEST(SessionTabs, StripChangedReordersPinsAndGroups) {
  SessionModel m;
  m.TabCreated(Tab(1, 1, "https://a.test/", false, 0, true));
  m.TabCreated(Tab(1, 2, "https://b.test/"));
  m.TabCreated(Tab(1, 3, "https://c.test/"));
  TabState c = Tab(1, 3, "https://c.test/", true);
  c.favicon = kIcon;
  EXPECT_TRUE(m.StripChanged(
      1, {c, Tab(1, 1, "https://a.test/", false, 40, true), Tab(1, 2, "https://b.test/", false, 40)},
      {GroupState{40, "Work", "blue", true}}));
  // Same strip again: nothing changed.
  EXPECT_FALSE(m.StripChanged(
      1, {c, Tab(1, 1, "https://a.test/", false, 40, true), Tab(1, 2, "https://b.test/", false, 40)},
      {GroupState{40, "Work", "blue", true}}));
  const SessionData s = m.Snapshot();
  ASSERT_EQ(s.windows.size(), 1u);
  const SavedWindow& w = s.windows[0];
  EXPECT_EQ(Urls(w), (std::vector<std::string>{"https://c.test/", "https://a.test/",
                                               "https://b.test/"}));
  EXPECT_TRUE(w.tabs[0].pinned);
  EXPECT_EQ(w.tabs[0].favicon, kIcon);
  EXPECT_EQ(w.tabs[1].group, 1);  // Window-local ids, 1..n.
  EXPECT_EQ(w.tabs[2].group, 1);
  EXPECT_EQ(w.active_index, 1);
  ASSERT_EQ(w.groups.size(), 1u);
  EXPECT_EQ(w.groups[0], (SavedGroup{1, "Work", "blue", true}));
}

TEST(SessionTabs, StripChangedMovesTabBetweenWindows) {
  SessionModel m;
  m.TabCreated(Tab(1, 1, "https://a.test/", false, 0, true));
  m.TabCreated(Tab(1, 2, "https://b.test/"));
  // Tab 2 moved into new window 2 (same tab id).
  EXPECT_TRUE(m.StripChanged(2, {Tab(2, 2, "https://b.test/", false, 0, true)}, {}));
  m.StripChanged(1, {Tab(1, 1, "https://a.test/", false, 0, true)}, {});
  const SessionData s = m.Snapshot();
  ASSERT_EQ(s.windows.size(), 2u);
  EXPECT_EQ(Urls(s.windows[0]), (std::vector<std::string>{"https://a.test/"}));
  EXPECT_EQ(Urls(s.windows[1]), (std::vector<std::string>{"https://b.test/"}));
  EXPECT_TRUE(m.closed().empty());  // A move is not a close.
}

TEST(SessionTabs, StripChangedKeepsClosingTabsForRecentlyClosed) {
  SessionModel m;
  m.TabCreated(Tab(1, 1, "https://a.test/", false, 0, true));
  m.TabCreated(Tab(1, 2, "https://b.test/"));
  m.TabCreated(Tab(1, 3, "https://c.test/"));
  m.StripChanged(1, {Tab(1, 1, "https://a.test/", false, 0, true), Tab(1, 2, "https://b.test/", false, 9),
                     Tab(1, 3, "https://c.test/", false, 9)},
                 {GroupState{9, "G", "red", false}});
  // Tab 2 is closing (not listed any more) when another change arrives.
  m.StripChanged(1, {Tab(1, 3, "https://c.test/", false, 9), Tab(1, 1, "https://a.test/", false, 0, true)},
                 {GroupState{9, "G", "red", false}});
  EXPECT_EQ(Urls(m.Snapshot().windows[0]).size(), 3u);
  // Its close event still reaches the recently-closed list, with its group.
  EXPECT_TRUE(m.TabClosed(Tab(1, 2, "https://b.test/", false, 9), false, 100));
  ASSERT_EQ(m.closed().size(), 1u);
  const ClosedItem& item = m.closed().front();
  EXPECT_EQ(item.primary().url, "https://b.test/");
  EXPECT_EQ(item.primary().group, 1);
  ASSERT_EQ(item.window.groups.size(), 1u);
  EXPECT_EQ(item.window.groups[0].title, "G");
}

TEST(SessionTabs, ClosedPinnedTabStaysPinned) {
  SessionModel m;
  m.TabCreated(Tab(1, 1, "https://a.test/", false, 0, true));
  m.TabCreated(Tab(1, 2, "https://p.test/"));
  m.StripChanged(1, {Tab(1, 2, "https://p.test/", true), Tab(1, 1, "https://a.test/", false, 0, true)}, {});
  ASSERT_TRUE(m.TabClosed(Tab(1, 2, "https://p.test/", true), false, 5));
  EXPECT_TRUE(m.closed().front().primary().pinned);
}

TEST(SessionTabs, StripChangedIgnoredWhileWindowCloses) {
  SessionModel m;
  m.TabCreated(Tab(1, 1, "https://a.test/", false, 0, true));
  m.TabCreated(Tab(1, 2, "https://b.test/"));
  m.TabClosed(Tab(1, 1, "https://a.test/"), /*window_closing=*/true, 5);
  EXPECT_FALSE(m.StripChanged(1, {Tab(1, 2, "https://b.test/")}, {}));
  m.WindowClosed(1, /*last_window=*/true, 6);
  EXPECT_EQ(m.Snapshot().TabCount(), 2);
}

TEST(SessionTabs, NormalizeGroupsRenumbersAndDropsUnused) {
  SavedWindow w;
  w.tabs = {{"https://a.test/", "A", false, 30}, {"https://b.test/", "B", true, 30},
            {"https://c.test/", "C", false, 10}, {"https://d.test/", "D", false, 99}};
  w.groups = {{10, "Ten", "red", false}, {20, "Unused", "blue", false}, {30, "Thirty", "green", true}};
  veyra::session::NormalizeGroups(w);
  EXPECT_EQ(w.tabs[0].group, 1);
  EXPECT_EQ(w.tabs[1].group, 0);  // Pinned tabs are never grouped.
  EXPECT_EQ(w.tabs[2].group, 2);
  EXPECT_EQ(w.tabs[3].group, 0);  // Unknown group.
  ASSERT_EQ(w.groups.size(), 2u);
  EXPECT_EQ(w.groups[0], (SavedGroup{1, "Thirty", "green", true}));
  EXPECT_EQ(w.groups[1], (SavedGroup{2, "Ten", "red", false}));
}

TEST(SessionTabs, KnownGroupColors) {
  EXPECT_TRUE(veyra::session::IsKnownGroupColor("blue"));
  EXPECT_TRUE(veyra::session::IsKnownGroupColor("#7c5cff"));
  EXPECT_FALSE(veyra::session::IsKnownGroupColor("mauve"));
}

TEST(SessionTabs, SavableFavicons) {
  EXPECT_TRUE(veyra::session::IsSavableFavicon(kIcon));
  EXPECT_FALSE(veyra::session::IsSavableFavicon(""));
  EXPECT_FALSE(veyra::session::IsSavableFavicon("data:image/png;base64,"));
  EXPECT_FALSE(veyra::session::IsSavableFavicon("data:image/svg+xml,<svg/>"));
  EXPECT_FALSE(veyra::session::IsSavableFavicon("data:image/png;base64,abc\"x"));
  EXPECT_FALSE(veyra::session::IsSavableFavicon(
      "data:image/png;base64," + std::string(veyra::session::kMaxSavedFaviconLength, 'A')));
}

TEST(SessionTabs, StoreSavesPinnedTabsGroupsAndFavicons) {
  auto db = OpenMigrated();
  SessionStore store(*db);
  const int64_t run1 = store.BeginRun(1, nullptr);
  SessionData s;
  SavedWindow w;
  w.tabs = {{"https://pin.test/", "Pinned", true, 0, kIcon},
            {"https://g1.test/", "G1", false, 1, ""},
            {"https://g2.test/", "G2", false, 1, kIcon},
            {"https://other.test/", "Other", false, 2, ""}};
  w.groups = {{1, "Work", "blue", false}, {2, "Later", "#7c5cff", true}};  // A custom color.
  w.active_index = 1;
  s.windows.push_back(w);
  ASSERT_TRUE(store.Save(run1, s, {}, 10));
  const int64_t run2 = store.BeginRun(20, nullptr);
  auto loaded = store.LoadLatestSnapshot(run2);
  ASSERT_TRUE(loaded);
  EXPECT_EQ(loaded->data, s);
}

TEST(SessionTabs, StoreClosedItemsKeepPinnedAndGroup) {
  auto db = OpenMigrated();
  SessionStore store(*db);
  const int64_t run = store.BeginRun(1, nullptr);
  ClosedItem tab;
  tab.kind = ClosedKind::kTab;
  tab.closed_at_ms = 5;
  tab.window.tabs = {{"https://a.test/", "A", false, 1}};
  tab.window.groups = {{1, "Research", "green", false}};
  ClosedItem pinned;
  pinned.kind = ClosedKind::kTab;
  pinned.closed_at_ms = 4;
  pinned.window.tabs = {{"https://p.test/", "P", true}};
  SessionData s;
  s.windows.push_back(SavedWindow{{{"https://x.test/", "X"}}, 0, {}});
  ASSERT_TRUE(store.Save(run, s, {tab, pinned}, 10));
  const auto closed = store.LoadClosed();
  ASSERT_EQ(closed.size(), 2u);
  EXPECT_EQ(closed[0].window, tab.window);
  EXPECT_TRUE(closed[1].window.tabs[0].pinned);
  EXPECT_TRUE(closed[1].window.groups.empty());
}

TEST(SessionTabs, StoreLoadDropsDanglingGroupsAndBadFavicons) {
  auto db = OpenMigrated();
  SessionStore store(*db);
  const int64_t run = store.BeginRun(1, nullptr);
  SessionData s;
  SavedWindow w;
  w.tabs = {{"https://a.test/", "A", false, 5, "javascript:alert(1)"},
            {"https://b.test/", "B", true, 7, ""},
            {"https://c.test/", "C", false, 7, ""}};
  w.groups = {{7, "Seven", "red", false}};
  s.windows.push_back(w);
  ASSERT_TRUE(store.Save(run, s, {}, 10));
  auto loaded = store.LoadLatestSnapshot(0);
  ASSERT_TRUE(loaded);
  const SavedWindow& got = loaded->data.windows[0];
  EXPECT_EQ(got.tabs[0].group, 0);
  EXPECT_EQ(got.tabs[0].favicon, "");
  EXPECT_EQ(got.tabs[1].group, 0);
  EXPECT_EQ(got.tabs[2].group, 1);
  ASSERT_EQ(got.groups.size(), 1u);
  EXPECT_EQ(got.groups[0].title, "Seven");
}

// Schema v1 (before pinned tabs and groups) -> v2: existing sessions and the
// recently-closed list load as unpinned, ungrouped tabs.
TEST(SessionTabs, StoreMigratesFromSchemaVersion1) {
  std::string error;
  auto db = Database::Open(":memory:", &error);
  ASSERT_TRUE(db) << error;
  const std::vector<veyra::db::Migration> v1 = {SessionStore::Migrations().front()};
  ASSERT_EQ(v1[0].version, 1);
  ASSERT_TRUE(db->Migrate(v1, &error)) << error;
  ASSERT_TRUE(db->Execute(
      "INSERT INTO runs(id, started_at, clean_exit) VALUES (1, 100, 1);"
      "INSERT INTO snapshots(id, run_id, saved_at) VALUES (1, 1, 150);"
      "INSERT INTO snapshot_windows VALUES (1, 0, 1);"
      "INSERT INTO snapshot_tabs VALUES (1, 0, 0, 'https://a.test/', 'A');"
      "INSERT INTO snapshot_tabs VALUES (1, 0, 1, 'https://b.test/', 'B');"
      "INSERT INTO closed_items VALUES (0, 0, 140, 3, 2, 0);"
      "INSERT INTO closed_tabs VALUES (0, 0, 'https://c.test/', 'C');",
      &error))
      << error;
  ASSERT_TRUE(db->Migrate(SessionStore::Migrations(), &error)) << error;
  // The latest schema (v3 added window placement, WIN-004).
  EXPECT_EQ(db->SchemaVersion(), SessionStore::Migrations().back().version);
  SessionStore store(*db);
  const int64_t run = store.BeginRun(200, nullptr);
  auto loaded = store.LoadLatestSnapshot(run);
  ASSERT_TRUE(loaded);
  SessionData expected;
  expected.windows.push_back(
      SavedWindow{{{"https://a.test/", "A"}, {"https://b.test/", "B"}}, 1, {}});
  EXPECT_EQ(loaded->data, expected);
  const auto closed = store.LoadClosed();
  ASSERT_EQ(closed.size(), 1u);
  EXPECT_EQ(closed[0].primary().url, "https://c.test/");
  EXPECT_FALSE(closed[0].primary().pinned);
  // The migrated database takes the new columns.
  SessionData pinned = expected;
  pinned.windows[0].tabs[0].pinned = true;
  ASSERT_TRUE(store.Save(run, pinned, closed, 300));
  EXPECT_TRUE(store.LoadLatestSnapshot(0)->data.windows[0].tabs[0].pinned);
}
