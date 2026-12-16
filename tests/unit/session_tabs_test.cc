// Covers: PIN-002 (pinned tabs persist), GRP-001 (groups persist with name,
// color and collapsed state), TAB-002 (a tab moved to another window keeps
// its session entry), MEM-006 (placeholder favicons), SES-001, SES-002
// (schema migration keeps existing sessions), TAB-014 (tab names persist,
// schema v5)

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

// TAB-014: a tab's name follows it through navigation, pin/group changes,
// a move to another window and closing; the page title stays its own.
TEST(SessionTabs, CustomTitleFollowsTheTab) {
  SessionModel m;
  m.TabCreated(Tab(1, 1, "https://a.test/", false, 0, true));
  TabState renamed = Tab(1, 2, "https://yt.test/");
  m.TabCreated(renamed);
  renamed.custom_title = "Music";
  // The window reports a rename as a strip change.
  EXPECT_TRUE(m.StripChanged(1, {Tab(1, 1, "https://a.test/", false, 0, true), renamed}, {}));
  EXPECT_FALSE(m.StripChanged(1, {Tab(1, 1, "https://a.test/", false, 0, true), renamed}, {}));
  SavedTab saved = m.Snapshot().windows[0].tabs[1];
  EXPECT_EQ(saved.custom_title, "Music");
  EXPECT_EQ(saved.title, "T https://yt.test/");
  EXPECT_EQ(saved.display_title(), "Music");
  // Navigation: new URL and page title, the name stays.
  TabState navigated = renamed;
  navigated.url = "https://yt.test/watch";
  navigated.title = "(195) YouTube";
  EXPECT_TRUE(m.TabUpdated(navigated));
  saved = m.Snapshot().windows[0].tabs[1];
  EXPECT_EQ(saved.url, "https://yt.test/watch");
  EXPECT_EQ(saved.title, "(195) YouTube");
  EXPECT_EQ(saved.custom_title, "Music");
  // Pinned, then into window 2 (same tab id): still named.
  navigated.pinned = true;
  m.StripChanged(1, {navigated, Tab(1, 1, "https://a.test/", false, 0, true)}, {});
  EXPECT_TRUE(m.Snapshot().windows[0].tabs[0].pinned);
  navigated.window_id = 2;
  navigated.pinned = false;
  navigated.active = true;
  m.StripChanged(2, {navigated}, {});
  m.StripChanged(1, {Tab(1, 1, "https://a.test/", false, 0, true)}, {});
  const SessionData s = m.Snapshot();
  ASSERT_EQ(s.windows.size(), 2u);
  EXPECT_EQ(s.windows[1].tabs[0].custom_title, "Music");
  // Recently closed keeps it; its entry shows the name.
  ASSERT_TRUE(m.TabClosed(navigated, false, 50));
  ASSERT_EQ(m.closed().size(), 1u);
  EXPECT_EQ(m.closed().front().primary().custom_title, "Music");
  EXPECT_EQ(m.closed().front().primary().display_title(), "Music");
  // Reset: an empty name shows the page title again.
  TabState reset = Tab(1, 1, "https://a.test/", false, 0, true);
  reset.custom_title = "Mine";
  EXPECT_TRUE(m.TabUpdated(reset));
  reset.custom_title.clear();
  EXPECT_TRUE(m.TabUpdated(reset));
  EXPECT_EQ(m.Snapshot().windows[0].tabs[0].display_title(), "T https://a.test/");
}

TEST(SessionTabs, StoreSavesCustomTitles) {
  auto db = OpenMigrated();
  SessionStore store(*db);
  const int64_t run = store.BeginRun(1, nullptr);
  SessionData session;
  SavedWindow w;
  w.tabs.push_back({"https://yt.test/", "(195) YouTube"});
  w.tabs.back().custom_title = "Music";
  w.tabs.push_back({"https://b.test/", "B"});
  session.windows.push_back(w);
  ClosedItem closed;
  closed.kind = ClosedKind::kTab;
  closed.closed_at_ms = 5;
  closed.window.tabs.push_back({"https://c.test/", "C"});
  closed.window.tabs.back().custom_title = "Recipes";
  ASSERT_TRUE(store.Save(run, session, {closed}, 10));
  auto loaded = store.LoadLatestSnapshot(0);
  ASSERT_TRUE(loaded);
  EXPECT_EQ(loaded->data, session);
  EXPECT_EQ(loaded->data.windows[0].tabs[0].custom_title, "Music");
  EXPECT_EQ(loaded->data.windows[0].tabs[1].custom_title, "");
  const auto list = store.LoadClosed();
  ASSERT_EQ(list.size(), 1u);
  EXPECT_EQ(list[0].primary().custom_title, "Recipes");
  // A name edited into the file obeys the rename rules (one line, trimmed).
  ASSERT_TRUE(db->Execute(
      "UPDATE snapshot_tabs SET custom_title = '  a' || char(10) || 'b  ' WHERE position = 1;"));
  EXPECT_EQ(store.LoadLatestSnapshot(0)->data.windows[0].tabs[1].custom_title, "a b");
}

// Schema v5 (TAB-014): a v4 database keeps its tabs; they are not renamed,
// and the migrated tables take names.
TEST(SessionTabs, StoreMigratesFromSchemaVersion4) {
  std::string error;
  auto db = Database::Open(":memory:", &error);
  ASSERT_TRUE(db) << error;
  const auto& all = SessionStore::Migrations();
  const std::vector<veyra::db::Migration> v4(all.begin(), all.begin() + 4);
  ASSERT_EQ(v4.back().version, 4);
  ASSERT_TRUE(db->Migrate(v4, &error)) << error;
  ASSERT_TRUE(db->Execute(
      "INSERT INTO runs(id, started_at, clean_exit) VALUES (1, 100, 1);"
      "INSERT INTO snapshots(id, run_id, saved_at) VALUES (1, 1, 150);"
      "INSERT INTO snapshot_windows(snapshot_id, position, active_index) VALUES (1, 0, 0);"
      "INSERT INTO snapshot_tabs(snapshot_id, window_position, position, url, title) "
      "VALUES (1, 0, 0, 'https://a.test/', 'A');"
      "INSERT INTO closed_items(position, kind, closed_at, window_id, tab_index, active_index) "
      "VALUES (0, 0, 140, 3, 2, 0);"
      "INSERT INTO closed_tabs(item_position, position, url, title) VALUES (0, 0, "
      "'https://c.test/', 'C');",
      &error))
      << error;
  ASSERT_TRUE(db->Migrate(all, &error)) << error;
  // 6: mirror ids (SYNC-018), 7: ghost tabs (TAB-017), 8: muted + window flags, 9: newtab -> restore once,
  // 10: runs.wrote (SES-012), 11: keep awake (MEM-009), 12: spaces and last used (WS-002, TAB-013), 13: split view pairs (WS-001).
  EXPECT_EQ(db->SchemaVersion(), 13);
  EXPECT_EQ(all.back().version, 13);
  SessionStore store(*db);
  const int64_t run = store.BeginRun(200, nullptr);
  auto loaded = store.LoadLatestSnapshot(run);
  ASSERT_TRUE(loaded);
  ASSERT_EQ(loaded->data.windows.size(), 1u);
  EXPECT_EQ(loaded->data.windows[0].tabs[0].title, "A");
  EXPECT_EQ(loaded->data.windows[0].tabs[0].custom_title, "");
  auto closed = store.LoadClosed();
  ASSERT_EQ(closed.size(), 1u);
  EXPECT_EQ(closed[0].primary().display_title(), "C");
  SessionData named = loaded->data;
  named.windows[0].tabs[0].custom_title = "Mine";
  closed[0].window.tabs[0].custom_title = "Old C";
  ASSERT_TRUE(store.Save(run, named, closed, 300));
  EXPECT_EQ(store.LoadLatestSnapshot(0)->data.windows[0].tabs[0].custom_title, "Mine");
  EXPECT_EQ(store.LoadClosed()[0].primary().custom_title, "Old C");
}

// SES-001 (0.3.1, schema v9): a stored "newtab" (the old default, saved by the Settings page with any startup edit)
// becomes "restore" once; "pages" stays; a "newtab" chosen after the upgrade is kept.
TEST(SessionTabs, StoreMovesStoredNewTabToRestoreOnce) {
  using veyra::session::StartupMode;
  using veyra::session::StartupSettings;
  const auto& all = SessionStore::Migrations();
  const std::vector<veyra::db::Migration> v8(all.begin(), all.begin() + 8);
  ASSERT_EQ(v8.back().version, 8);
  for (const char* stored : {"newtab", "pages"}) {
    std::string error;
    auto db = Database::Open(":memory:", &error);
    ASSERT_TRUE(db) << error;
    ASSERT_TRUE(db->Migrate(v8, &error)) << error;
    ASSERT_TRUE(db->Execute(std::string("INSERT INTO settings(key, value) VALUES ('startup_mode', '") + stored + "');",
                            &error))
        << error;
    ASSERT_TRUE(db->Migrate(all, &error)) << error;
    SessionStore store(*db);
    EXPECT_EQ(store.LoadStartup().mode,
              std::string(stored) == "newtab" ? StartupMode::kRestore : StartupMode::kPages)
        << stored;
    // A later choice of the new tab page survives (the migration ran once).
    StartupSettings chosen;
    chosen.mode = StartupMode::kNewTab;
    ASSERT_TRUE(store.SaveStartup(chosen));
    ASSERT_TRUE(db->Migrate(all, &error)) << error;
    EXPECT_EQ(SessionStore(*db).LoadStartup().mode, StartupMode::kNewTab);
  }
}

// MEM-009 (schema v11): "Never sleep this tab" goes through the model (strip changes and updates) into the
// snapshot and back; the tabs of a v9 database come back without it.
TEST(SessionTabs, KeepAwakeIsSavedAndRestored) {
  SessionModel m;
  m.TabCreated(Tab(1, 1, "https://a.test/", false, 0, true));
  m.TabCreated(Tab(1, 2, "https://b.test/", true));
  TabState b = Tab(1, 2, "https://b.test/", true);
  b.keep_awake = true;
  EXPECT_TRUE(m.StripChanged(1, {Tab(1, 1, "https://a.test/", false, 0, true), b}, {}));
  EXPECT_FALSE(m.TabUpdated(b));  // No change.
  const SessionData s = m.Snapshot();
  ASSERT_EQ(s.windows.size(), 1u);
  ASSERT_EQ(s.windows[0].tabs.size(), 2u);
  EXPECT_FALSE(s.windows[0].tabs[0].keep_awake);
  EXPECT_TRUE(s.windows[0].tabs[1].keep_awake);

  std::string error;
  auto db = Database::Open(":memory:", &error);
  ASSERT_TRUE(db) << error;
  const auto& all = SessionStore::Migrations();
  const std::vector<veyra::db::Migration> v9(all.begin(), all.begin() + 9);
  ASSERT_EQ(v9.back().version, 9);
  ASSERT_TRUE(db->Migrate(v9, &error)) << error;
  ASSERT_TRUE(db->Execute(
      "INSERT INTO runs(id, started_at, clean_exit) VALUES (1, 100, 1);"
      "INSERT INTO snapshots(id, run_id, saved_at) VALUES (1, 1, 150);"
      "INSERT INTO snapshot_windows(snapshot_id, position, active_index) VALUES (1, 0, 0);"
      "INSERT INTO snapshot_tabs(snapshot_id, window_position, position, url, title) "
      "VALUES (1, 0, 0, 'https://old.test/', 'Old');",
      &error))
      << error;
  ASSERT_TRUE(db->Migrate(all, &error)) << error;
  SessionStore store(*db);
  const int64_t run = store.BeginRun(200, nullptr);
  auto old = store.LoadLatestSnapshot(run);
  ASSERT_TRUE(old);
  EXPECT_FALSE(old->data.windows[0].tabs[0].keep_awake);
  ASSERT_TRUE(store.Save(run, s, {}, 300));
  auto loaded = store.LoadLatestSnapshot(0);
  ASSERT_TRUE(loaded);
  ASSERT_EQ(loaded->data.windows[0].tabs.size(), 2u);
  EXPECT_FALSE(loaded->data.windows[0].tabs[0].keep_awake);
  EXPECT_TRUE(loaded->data.windows[0].tabs[1].keep_awake);

  // Turned off again: saved off.
  b.keep_awake = false;
  EXPECT_TRUE(m.TabUpdated(b));
  EXPECT_FALSE(m.Snapshot().windows[0].tabs[1].keep_awake);
}
