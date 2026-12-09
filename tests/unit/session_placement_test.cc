// Covers: WIN-004 (window position, size, maximized/full-screen state saved
// with the session and restored; schema v3 migration keeps older sessions)

#include <string>
#include <vector>

#include "app/features/session/core/session_model.h"
#include "app/features/session/core/session_store.h"
#include "tests/gtest/include/gtest/gtest.h"

using veyra::db::Database;
using veyra::session::ClosedKind;
using veyra::session::SavedPlacement;
using veyra::session::SavedWindow;
using veyra::session::SessionData;
using veyra::session::SessionModel;
using veyra::session::SessionStore;
using veyra::session::TabState;

namespace {

TabState Tab(int window, int id, const std::string& url) {
  TabState t;
  t.window_id = window;
  t.tab_id = id;
  t.url = url;
  t.title = url;
  t.active = true;
  return t;
}

std::unique_ptr<Database> OpenMigrated() {
  std::string error;
  auto db = Database::Open(":memory:", &error);
  EXPECT_TRUE(db) << error;
  EXPECT_TRUE(db->Migrate(SessionStore::Migrations(), &error)) << error;
  return db;
}

TEST(SessionPlacement, ModelKeepsPlacementPerWindow) {
  SessionModel model;
  model.TabCreated(Tab(1, 10, "https://a.test/"));
  model.TabCreated(Tab(2, 20, "https://b.test/"));
  EXPECT_TRUE(model.PlacementChanged(1, {100, 120, 1000, 700, 0}));
  EXPECT_TRUE(model.PlacementChanged(2, {-1800, 0, 1200, 800, 1}));
  EXPECT_FALSE(model.PlacementChanged(2, {-1800, 0, 1200, 800, 1}));  // Same.
  const SessionData data = model.Snapshot();
  ASSERT_EQ(data.windows.size(), 2u);
  EXPECT_EQ(data.windows[0].placement, (SavedPlacement{100, 120, 1000, 700, 0}));
  EXPECT_EQ(data.windows[1].placement, (SavedPlacement{-1800, 0, 1200, 800, 1}));
}

TEST(SessionPlacement, PlacementBeforeTabsKeepsWindowOrder) {
  SessionModel model;
  // The window code reports a new window's placement before its first tab.
  model.PlacementChanged(1, {10, 10, 800, 600, 0});
  model.TabCreated(Tab(2, 20, "https://b.test/"));
  model.TabCreated(Tab(1, 10, "https://a.test/"));
  const SessionData data = model.Snapshot();
  ASSERT_EQ(data.windows.size(), 2u);
  EXPECT_EQ(data.windows[0].tabs[0].url, "https://a.test/");
  EXPECT_TRUE(data.windows[0].placement.valid());
  EXPECT_FALSE(data.windows[1].placement.valid());
}

TEST(SessionPlacement, ImplausibleValuesBecomeUnknown) {
  SessionModel model;
  model.TabCreated(Tab(1, 10, "https://a.test/"));
  model.PlacementChanged(1, {0, 0, 0, 600, 0});
  EXPECT_FALSE(model.Snapshot().windows[0].placement.valid());
  model.PlacementChanged(1, {0, 0, 800, 600, 7});
  EXPECT_FALSE(model.Snapshot().windows[0].placement.valid());
  model.PlacementChanged(1, {500000, 0, 800, 600, 0});
  EXPECT_FALSE(model.Snapshot().windows[0].placement.valid());
  model.PlacementChanged(1, {0, 0, 800, 600, 2});
  EXPECT_EQ(model.Snapshot().windows[0].placement.state, 2);
}

TEST(SessionPlacement, ClosedWindowRemembersWhereItWas) {
  SessionModel model;
  model.TabCreated(Tab(1, 10, "https://a.test/"));
  model.TabCreated(Tab(2, 20, "https://b.test/"));
  model.PlacementChanged(2, {300, 200, 900, 650, 0});
  model.TabClosed(Tab(2, 20, "https://b.test/"), /*window_closing=*/true, 1000);
  // Moving while closing changes nothing.
  EXPECT_FALSE(model.PlacementChanged(2, {0, 0, 900, 650, 0}));
  model.WindowClosed(2, /*last_window=*/false, 1000);
  ASSERT_EQ(model.closed().size(), 1u);
  EXPECT_EQ(model.closed().front().kind, ClosedKind::kWindow);
  EXPECT_EQ(model.closed().front().window.placement, (SavedPlacement{300, 200, 900, 650, 0}));
}

TEST(SessionPlacement, StoreRoundTrip) {
  auto db = OpenMigrated();
  SessionStore store(*db);
  const int64_t run = store.BeginRun(100, nullptr);
  SessionData data;
  SavedWindow w;
  w.tabs.push_back({"https://a.test/", "A"});
  w.placement = {-1500, 40, 1100, 760, 1};
  data.windows.push_back(w);
  SavedWindow plain;
  plain.tabs.push_back({"https://b.test/", "B"});
  data.windows.push_back(plain);
  veyra::session::ClosedItem closed;
  closed.kind = ClosedKind::kWindow;
  closed.closed_at_ms = 90;
  closed.window.tabs.push_back({"https://c.test/", "C"});
  closed.window.placement = {5, 6, 700, 500, 2};
  ASSERT_TRUE(store.Save(run, data, {closed}, 150));

  const int64_t next = store.BeginRun(200, nullptr);
  auto loaded = store.LoadLatestSnapshot(next);
  ASSERT_TRUE(loaded);
  ASSERT_EQ(loaded->data.windows.size(), 2u);
  EXPECT_EQ(loaded->data.windows[0].placement, (SavedPlacement{-1500, 40, 1100, 760, 1}));
  EXPECT_FALSE(loaded->data.windows[1].placement.valid());
  const auto closed_items = store.LoadClosed();
  ASSERT_EQ(closed_items.size(), 1u);
  EXPECT_EQ(closed_items[0].window.placement, (SavedPlacement{5, 6, 700, 500, 2}));
}

TEST(SessionPlacement, CorruptRowsAreIgnored) {
  auto db = OpenMigrated();
  ASSERT_TRUE(db->Execute(
      "INSERT INTO runs(id, started_at, clean_exit) VALUES (1, 100, 1);"
      "INSERT INTO snapshots(id, run_id, saved_at) VALUES (1, 1, 150);"
      "INSERT INTO snapshot_windows(snapshot_id, position, active_index, x, y, width, "
      "height, show_state) VALUES (1, 0, 0, 10, 10, 800, 600, 9);"
      "INSERT INTO snapshot_tabs(snapshot_id, window_position, position, url, title) "
      "VALUES (1, 0, 0, 'https://a.test/', 'A');"));
  SessionStore store(*db);
  const int64_t run = store.BeginRun(200, nullptr);
  auto loaded = store.LoadLatestSnapshot(run);
  ASSERT_TRUE(loaded);
  ASSERT_EQ(loaded->data.windows.size(), 1u);
  EXPECT_FALSE(loaded->data.windows[0].placement.valid());
}

// SES-001 (0.2.10, schema v8): the hidden tab panel, the system full screen
// (macOS green button) and muted tabs come back after a restart.
TEST(SessionPlacement, StoreRoundTripsWindowFlagsAndMutedTabs) {
  auto db = OpenMigrated();
  SessionStore store(*db);
  const int64_t run = store.BeginRun(100, nullptr);
  SessionData data;
  SavedWindow w;
  w.tabs.push_back({"https://a.test/", "A"});
  w.tabs.push_back({"https://b.test/", "B"});
  w.tabs[1].muted = true;
  w.placement = {0, 0, 1440, 900, 2, /*sidebar_hidden=*/true, /*system_fullscreen=*/true};
  data.windows.push_back(w);
  SavedWindow hidden_only;  // No bounds known, but the panel was hidden.
  hidden_only.tabs.push_back({"https://c.test/", "C"});
  hidden_only.placement.sidebar_hidden = true;
  data.windows.push_back(hidden_only);
  veyra::session::ClosedItem closed;
  closed.kind = ClosedKind::kWindow;
  closed.closed_at_ms = 90;
  closed.window.tabs.push_back({"https://d.test/", "D"});
  closed.window.tabs[0].muted = true;
  closed.window.placement = {5, 6, 700, 500, 0, true, false};
  veyra::session::ClosedItem closed_tab;
  closed_tab.kind = ClosedKind::kTab;
  closed_tab.closed_at_ms = 95;
  closed_tab.window.tabs.push_back({"https://e.test/", "E"});
  closed_tab.window.tabs[0].muted = true;
  ASSERT_TRUE(store.Save(run, data, {closed_tab, closed}, 150));

  const int64_t next = store.BeginRun(200, nullptr);
  auto loaded = store.LoadLatestSnapshot(next);
  ASSERT_TRUE(loaded);
  ASSERT_EQ(loaded->data.windows.size(), 2u);
  EXPECT_EQ(loaded->data.windows[0].placement, w.placement);
  EXPECT_FALSE(loaded->data.windows[0].tabs[0].muted);
  EXPECT_TRUE(loaded->data.windows[0].tabs[1].muted);
  EXPECT_FALSE(loaded->data.windows[1].placement.valid());
  EXPECT_TRUE(loaded->data.windows[1].placement.sidebar_hidden);
  const auto items = store.LoadClosed();
  ASSERT_EQ(items.size(), 2u);
  for (const auto& item : items) {
    EXPECT_TRUE(item.window.tabs[0].muted) << item.window.tabs[0].url;
    if (item.kind == ClosedKind::kWindow) {
      EXPECT_EQ(item.window.placement, (SavedPlacement{5, 6, 700, 500, 0, true, false}));
    }
  }
}

TEST(SessionPlacement, SystemFullScreenNeedsAFullScreenWindow) {
  SessionModel model;
  model.TabCreated(Tab(1, 10, "https://a.test/"));
  model.PlacementChanged(1, {0, 0, 800, 600, 1, false, true});  // Maximized: not full screen.
  EXPECT_FALSE(model.Snapshot().windows[0].placement.system_fullscreen);
  model.PlacementChanged(1, {0, 0, 800, 600, 2, false, true});
  EXPECT_TRUE(model.Snapshot().windows[0].placement.system_fullscreen);
}

TEST(SessionPlacement, MigrationFromV2KeepsSessionsWithoutPlacement) {
  std::string error;
  auto db = Database::Open(":memory:", &error);
  ASSERT_TRUE(db) << error;
  const auto& all = SessionStore::Migrations();
  const std::vector<veyra::db::Migration> v2(all.begin(), all.begin() + 2);
  ASSERT_EQ(v2.back().version, 2);
  ASSERT_TRUE(db->Migrate(v2, &error)) << error;
  ASSERT_TRUE(db->Execute(
      "INSERT INTO runs(id, started_at, clean_exit) VALUES (1, 100, 1);"
      "INSERT INTO snapshots(id, run_id, saved_at) VALUES (1, 1, 150);"
      "INSERT INTO snapshot_windows VALUES (1, 0, 0);"
      "INSERT INTO snapshot_tabs(snapshot_id, window_position, position, url, title, pinned) "
      "VALUES (1, 0, 0, 'https://a.test/', 'A', 1);"));
  ASSERT_TRUE(db->Migrate(all, &error)) << error;
  EXPECT_EQ(db->SchemaVersion(), all.back().version);
  SessionStore store(*db);
  const int64_t run = store.BeginRun(200, nullptr);
  auto loaded = store.LoadLatestSnapshot(run);
  ASSERT_TRUE(loaded);
  ASSERT_EQ(loaded->data.windows.size(), 1u);
  EXPECT_TRUE(loaded->data.windows[0].tabs[0].pinned);
  EXPECT_FALSE(loaded->data.windows[0].placement.valid());
}

}  // namespace
