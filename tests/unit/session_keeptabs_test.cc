// Covers: SES-012 (tabs are only ever removed by the user: runs that crashed or were killed before their first write
// never replace the session to restore; schema v10), SES-007 (after a crash loop the tabs come back asleep:
// AsleepWindow, the notice's page name).

#include <filesystem>

#include "app/features/session/core/session_store.h"
#include "app/features/session/core/session_types.h"
#include "tests/gtest/include/gtest/gtest.h"

using veyra::db::Database;
using veyra::session::AsleepWindow;
using veyra::session::PageNameForNotice;
using veyra::session::SavedTab;
using veyra::session::SavedWindow;
using veyra::session::SessionData;
using veyra::session::SessionStore;

namespace {

std::unique_ptr<Database> OpenMigrated() {
  std::string error;
  auto db = Database::Open(":memory:", &error);
  EXPECT_TRUE(db) << error;
  EXPECT_TRUE(db->Migrate(SessionStore::Migrations(), &error)) << error;
  return db;
}

SessionData Session(std::initializer_list<std::string> urls, int active = 0) {
  SessionData s;
  SavedWindow w;
  for (const auto& u : urls) w.tabs.push_back({u, "Title " + u});
  w.active_index = active;
  s.windows.push_back(std::move(w));
  return s;
}

SavedTab Tab(const std::string& url, const std::string& title = "", bool pinned = false) {
  SavedTab t;
  t.url = url;
  t.title = title;
  t.pinned = pinned;
  return t;
}

}  // namespace

// Five quick runs in a row, each killed (or crashed) before writing anything: the session before them is still
// the one to restore, pinned workspace tab included.
TEST(SessionKeepTabs, RunsThatNeverWroteKeepTheRestoreSource) {
  auto db = OpenMigrated();
  SessionStore store(*db);
  const int64_t run1 = store.BeginRun(1, nullptr);
  SessionData s = Session({"veyra://kanban/?id=0123456789abcdef", "https://a.test/"}, 1);
  s.windows[0].tabs[0].pinned = true;
  ASSERT_TRUE(store.Save(run1, s, {}, 10));
  ASSERT_TRUE(store.MarkCleanExit(run1, 11));
  for (int i = 0; i < 5; ++i) store.BeginRun(20 + i, nullptr);
  const int64_t now = store.BeginRun(100, nullptr);
  auto latest = store.LoadLatestSnapshot(now);
  ASSERT_TRUE(latest);
  EXPECT_EQ(latest->run_id, run1);
  EXPECT_TRUE(store.IsRestoreSource(latest->run_id, now));
  ASSERT_EQ(latest->data.windows[0].tabs.size(), 2u);
  EXPECT_TRUE(latest->data.windows[0].tabs[0].pinned);
  // The current run's own writes do not count against it.
  ASSERT_TRUE(store.Save(now, Session({"https://a.test/"}), {}, 110));
  EXPECT_TRUE(store.IsRestoreSource(run1, now));
}

// A later run that wrote its session replaced it, also when that session was empty (the user closed every tab).
TEST(SessionKeepTabs, ARunThatWroteReplacesTheRestoreSource) {
  auto db = OpenMigrated();
  SessionStore store(*db);
  const int64_t run1 = store.BeginRun(1, nullptr);
  ASSERT_TRUE(store.Save(run1, Session({"https://a.test/"}), {}, 10));
  const int64_t run2 = store.BeginRun(20, nullptr);
  ASSERT_TRUE(store.Save(run2, Session({"veyra://newtab/"}), {}, 30));  // Nothing worth restoring.
  ASSERT_TRUE(store.MarkCleanExit(run2, 31));
  const int64_t run3 = store.BeginRun(40, nullptr);
  auto latest = store.LoadLatestSnapshot(run3);
  ASSERT_TRUE(latest);
  EXPECT_EQ(latest->run_id, run1);                             // Still offered on the new tab page...
  EXPECT_FALSE(store.IsRestoreSource(latest->run_id, run3));  // ...but not restored by itself.
  ASSERT_TRUE(store.Save(run3, Session({"https://c.test/"}), {}, 50));
  const int64_t run4 = store.BeginRun(60, nullptr);
  latest = store.LoadLatestSnapshot(run4);
  ASSERT_TRUE(latest);
  EXPECT_EQ(latest->run_id, run3);
  EXPECT_TRUE(store.IsRestoreSource(run3, run4));
}

// A crash loop: every start restores and crashes a few seconds later. Each run wrote the same tabs, so the newest
// snapshot always holds all of them.
TEST(SessionKeepTabs, StartupCrashesAfterTheFirstWriteKeepEveryTab) {
  auto db = OpenMigrated();
  SessionStore store(*db);
  const SessionData s = Session({"https://a.test/", "https://b.test/", "https://c.test/"}, 2);
  const int64_t run1 = store.BeginRun(1, nullptr);
  ASSERT_TRUE(store.Save(run1, s, {}, 10));
  ASSERT_TRUE(store.MarkCleanExit(run1, 11));
  veyra::session::PreviousRun prev;
  for (int i = 0; i < 4; ++i) {
    const int64_t run = store.BeginRun(100 + i * 10, &prev);
    auto latest = store.LoadLatestSnapshot(run);
    ASSERT_TRUE(latest);
    ASSERT_TRUE(store.IsRestoreSource(latest->run_id, run));
    EXPECT_EQ(latest->data, s);
    ASSERT_TRUE(store.Save(run, latest->data, {}, 105 + i * 10));  // Restored, then crashed (no clean exit).
  }
  EXPECT_GE(prev.startup_crashes, veyra::session::kStartupCrashLimit);
}

// Schema v10: runs from before it count as having written (their snapshots keep working as before).
TEST(SessionKeepTabs, MigrationToV10CountsOldRunsAsWritten) {
  std::string error;
  auto db = Database::Open(":memory:", &error);
  ASSERT_TRUE(db) << error;
  const auto& all = SessionStore::Migrations();
  const std::vector<veyra::db::Migration> v9(all.begin(), all.begin() + 9);
  ASSERT_EQ(v9.back().version, 9);
  ASSERT_TRUE(db->Migrate(v9, &error)) << error;
  ASSERT_TRUE(db->Execute(
      "INSERT INTO runs(id, started_at, clean_exit) VALUES (1, 100, 1);"
      "INSERT INTO snapshots(id, run_id, saved_at) VALUES (1, 1, 100);"
      "INSERT INTO snapshot_windows(snapshot_id, position, active_index) VALUES (1, 0, 0);"
      "INSERT INTO snapshot_tabs(snapshot_id, window_position, position, url, title) "
      "VALUES (1, 0, 0, 'https://a.test/', 'A');"
      "INSERT INTO runs(id, started_at, clean_exit) VALUES (2, 200, 1);"));
  ASSERT_TRUE(db->Migrate(all, &error)) << error;
  SessionStore store(*db);
  const int64_t run3 = store.BeginRun(300, nullptr);
  auto latest = store.LoadLatestSnapshot(run3);
  ASSERT_TRUE(latest);
  EXPECT_EQ(latest->run_id, 1);
  // Run 2 (an old run without a snapshot: the user closed everything) replaced it, as before.
  EXPECT_FALSE(store.IsRestoreSource(1, run3));
  ASSERT_TRUE(db->Execute("DELETE FROM runs WHERE id = 2;"));
  EXPECT_TRUE(store.IsRestoreSource(1, run3));
}

TEST(SessionKeepTabs, AsleepWindowPutsANewTabPageInFront) {
  SavedWindow w;
  w.tabs = {Tab("veyra://kanban/?id=0123456789abcdef", "Board", true), Tab("veyra://newtab/"),
            Tab("https://reddit.com/", "Reddit"), Tab("https://a.test/")};
  w.active_index = 2;
  w.tabs[3].group = 1;
  w.groups.push_back({1, "Work", "blue", false});
  w.placement.width = 800;
  w.placement.height = 600;
  const SavedWindow out = AsleepWindow(w);
  ASSERT_EQ(out.tabs.size(), 4u);  // The old new tab page goes, one new one comes.
  EXPECT_EQ(out.tabs[0].url, "veyra://kanban/?id=0123456789abcdef");
  EXPECT_TRUE(out.tabs[0].pinned);
  EXPECT_EQ(out.tabs[1].url, "https://reddit.com/");
  EXPECT_EQ(out.tabs[2].url, "https://a.test/");
  EXPECT_EQ(out.tabs[2].group, 1);
  EXPECT_EQ(out.groups.size(), 1u);
  EXPECT_EQ(out.tabs[3].url, "veyra://newtab/");
  EXPECT_EQ(out.active_index, 3);
  EXPECT_EQ(out.placement.width, 800);
  // A pinned new tab page stays; a window of new tab pages only has nothing to bring back.
  SavedWindow only_ntp;
  only_ntp.tabs = {Tab("veyra://newtab/"), Tab("veyra://newtab/")};
  EXPECT_TRUE(AsleepWindow(only_ntp).tabs.empty());
}

TEST(SessionKeepTabs, PageNameForNotice) {
  EXPECT_EQ(PageNameForNotice(Tab("https://www.reddit.com/r/all/?x=1", "Reddit")), "reddit.com");
  EXPECT_EQ(PageNameForNotice(Tab("http://user@example.test:8080/a", "")), "example.test:8080");
  EXPECT_EQ(PageNameForNotice(Tab("veyra://kanban/?id=0123456789abcdef", "My board")), "My board");
  SavedTab named = Tab("https://a.test/", "A");
  named.custom_title = "Work mail";
  EXPECT_EQ(PageNameForNotice(named), "Work mail");
  EXPECT_EQ(PageNameForNotice(Tab("file:///x", "")), "file:///x");
  const std::string long_title(100, 'x');
  const std::string name = PageNameForNotice(Tab("veyra://history/", long_title));
  EXPECT_EQ(name, std::string(60, 'x') + "\xE2\x80\xA6");
}
