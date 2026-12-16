// Covers: WS-002 / TAB-013 (session schema v12): the space each tab is in and when it was last used go through the
// model (created, strip changes, activation) into the snapshot and back; recently closed tabs keep their space; a
// v11 database migrates with every tab in the profile's first space ('') and no last-used time; unknown space ids
// read back as ''.

#include <string>
#include <vector>

#include "app/features/session/core/session_model.h"
#include "app/features/session/core/session_store.h"
#include "tests/gtest/include/gtest/gtest.h"

using veyra::db::Database;
using veyra::session::ClosedItem;
using veyra::session::ClosedKind;
using veyra::session::SessionData;
using veyra::session::SessionModel;
using veyra::session::SessionStore;
using veyra::session::TabState;

namespace {

const std::string kWork(32, 'a');

TabState Tab(int id, const std::string& url, const std::string& space, int64_t used, bool active = false) {
  TabState t;
  t.window_id = 1;
  t.tab_id = id;
  t.index = id - 1;
  t.url = url;
  t.title = "T " + url;
  t.space = space;
  t.last_used_ms = used;
  t.active = active;
  return t;
}

TEST(SessionSpaces, ModelKeepsSpaceAndLastUsed) {
  SessionModel m;
  m.TabCreated(Tab(1, "https://a.test/", "default", 100, true));
  m.TabCreated(Tab(2, "https://b.test/", kWork, 200));
  SessionData s = m.Snapshot();
  ASSERT_EQ(s.windows[0].tabs.size(), 2u);
  EXPECT_EQ(s.windows[0].tabs[0].space, "default");
  EXPECT_EQ(s.windows[0].tabs[1].space, kWork);
  EXPECT_EQ(s.windows[0].tabs[1].last_used_ms, 200);

  // Moving a tab to another space is a strip change.
  EXPECT_TRUE(m.StripChanged(1, {Tab(1, "https://a.test/", kWork, 100, true), Tab(2, "https://b.test/", kWork, 200)},
                             {}));
  EXPECT_EQ(m.Snapshot().windows[0].tabs[0].space, kWork);

  // Activation: both the tab shown and the one left were used then.
  EXPECT_TRUE(m.TabActivated(Tab(2, "https://b.test/", kWork, 5000, true)));
  s = m.Snapshot();
  EXPECT_EQ(s.windows[0].tabs[0].last_used_ms, 5000);
  EXPECT_EQ(s.windows[0].tabs[1].last_used_ms, 5000);
  // A strip change never moves the time back.
  m.StripChanged(1, {Tab(1, "https://a.test/", kWork, 10), Tab(2, "https://b.test/", kWork, 10, true)}, {});
  EXPECT_EQ(m.Snapshot().windows[0].tabs[0].last_used_ms, 5000);

  // A closed tab remembers its space.
  m.TabClosed(Tab(1, "https://a.test/", kWork, 0), false, 9000);
  ASSERT_EQ(m.closed().size(), 1u);
  EXPECT_EQ(m.closed().front().primary().space, kWork);
}

TEST(SessionSpaces, MigratesFromV11AndRoundTrips) {
  std::string error;
  auto db = Database::Open(":memory:", &error);
  ASSERT_TRUE(db) << error;
  const auto& all = SessionStore::Migrations();
  const std::vector<veyra::db::Migration> v11(all.begin(), all.begin() + 11);
  ASSERT_EQ(v11.back().version, 11);
  ASSERT_TRUE(db->Migrate(v11, &error)) << error;
  ASSERT_TRUE(db->Execute(
      "INSERT INTO runs(id, started_at, clean_exit) VALUES (1, 100, 1);"
      "INSERT INTO snapshots(id, run_id, saved_at) VALUES (1, 1, 150);"
      "INSERT INTO snapshot_windows(snapshot_id, position, active_index) VALUES (1, 0, 0);"
      "INSERT INTO snapshot_tabs(snapshot_id, window_position, position, url, title, keep_awake) "
      "VALUES (1, 0, 0, 'https://old.test/', 'Old', 1);"
      "INSERT INTO closed_items(position, kind, closed_at, window_id, tab_index, active_index) "
      "VALUES (0, 0, 140, 3, 2, 0);"
      "INSERT INTO closed_tabs(item_position, position, url, title) VALUES (0, 0, 'https://c.test/', 'C');",
      &error))
      << error;
  ASSERT_TRUE(db->Migrate(all, &error)) << error;
  EXPECT_GE(db->SchemaVersion(), 12);
  SessionStore store(*db);
  const int64_t run = store.BeginRun(200, nullptr);
  auto old = store.LoadLatestSnapshot(run);
  ASSERT_TRUE(old);
  EXPECT_EQ(old->data.windows[0].tabs[0].space, "");
  EXPECT_EQ(old->data.windows[0].tabs[0].last_used_ms, 0);
  EXPECT_TRUE(old->data.windows[0].tabs[0].keep_awake);
  std::vector<ClosedItem> closed = store.LoadClosed();
  ASSERT_EQ(closed.size(), 1u);
  EXPECT_EQ(closed[0].primary().space, "");

  SessionModel m;
  m.TabCreated(Tab(1, "https://a.test/", "default", 111, true));
  m.TabCreated(Tab(2, "https://b.test/", kWork, 222));
  m.TabClosed(Tab(2, "https://b.test/", kWork, 0), false, 300);
  m.TabCreated(Tab(3, "https://c.test/", kWork, 333));
  ASSERT_TRUE(store.Save(run, m.Snapshot(), m.ClosedList(), 400));
  auto loaded = store.LoadLatestSnapshot(0);
  ASSERT_TRUE(loaded);
  EXPECT_EQ(loaded->data, m.Snapshot());
  EXPECT_EQ(loaded->data.windows[0].tabs[1].space, kWork);
  EXPECT_EQ(loaded->data.windows[0].tabs[1].last_used_ms, 333);
  closed = store.LoadClosed();
  ASSERT_EQ(closed.size(), 1u);
  EXPECT_EQ(closed[0].primary().space, kWork);
  EXPECT_EQ(closed[0].primary().last_used_ms, 0);  // Not kept for closed tabs.

  // A garbled space id reads back as the first space ('').
  ASSERT_TRUE(db->Execute("UPDATE snapshot_tabs SET space_id = 'NOT-AN-ID';", &error)) << error;
  loaded = store.LoadLatestSnapshot(0);
  ASSERT_TRUE(loaded);
  for (const auto& t : loaded->data.windows[0].tabs) EXPECT_EQ(t.space, "");
}

}  // namespace
