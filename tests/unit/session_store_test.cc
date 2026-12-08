// Covers: SES-001, SES-002 (transactional snapshots, last 3 kept), SES-003
// (unclean exit detection), STR-001 (startup setting)

#include "app/features/session/core/session_store.h"

#include <filesystem>

#include "app/features/session/core/session_model.h"
#include "tests/gtest/include/gtest/gtest.h"

using veyra::db::Database;
using veyra::session::ClosedItem;
using veyra::session::ClosedKind;
using veyra::session::PreviousRun;
using veyra::session::SavedWindow;
using veyra::session::SessionData;
using veyra::session::SessionStore;
using veyra::session::StartupMode;
using veyra::session::StartupSettings;

namespace {

std::unique_ptr<Database> OpenMigrated(const std::string& path = ":memory:") {
  std::string error;
  auto db = Database::Open(path, &error);
  EXPECT_TRUE(db) << error;
  EXPECT_TRUE(db->Migrate(SessionStore::Migrations(), &error)) << error;
  return db;
}

SessionData Session(std::initializer_list<std::vector<std::string>> windows,
                    int active = 0) {
  SessionData s;
  for (const auto& urls : windows) {
    SavedWindow w;
    for (const auto& u : urls) w.tabs.push_back({u, "Title " + u});
    w.active_index = active;
    s.windows.push_back(std::move(w));
  }
  return s;
}

ClosedItem ClosedTab(const std::string& url, int64_t at) {
  ClosedItem c;
  c.kind = ClosedKind::kTab;
  c.closed_at_ms = at;
  c.window_id = 3;
  c.index = 2;
  c.window.tabs.push_back({url, "T"});
  return c;
}

struct TempFile {
  TempFile() {
    path = (std::filesystem::temp_directory_path() /
            ("veyra_session_test_" + std::to_string(::testing::UnitTest::GetInstance()
                                                        ->random_seed()) +
             "_" + ::testing::UnitTest::GetInstance()->current_test_info()->name() +
             ".db"))
               .string();
    Remove();
  }
  ~TempFile() { Remove(); }
  void Remove() {
    std::error_code ec;
    for (const char* suffix : {"", "-wal", "-shm"}) {
      std::filesystem::remove(path + suffix, ec);
    }
  }
  std::string path;
};

}  // namespace

TEST(SessionStore, FirstRunHasNoPreviousRun) {
  auto db = OpenMigrated();
  SessionStore store(*db);
  PreviousRun prev;
  const int64_t run = store.BeginRun(100, &prev);
  EXPECT_GT(run, 0);
  EXPECT_EQ(prev.run_id, 0);
  EXPECT_FALSE(prev.crashed);
  EXPECT_FALSE(store.LoadLatestSnapshot(run));
}

TEST(SessionStore, DetectsUncleanExit) {
  auto db = OpenMigrated();
  SessionStore store(*db);
  PreviousRun prev;
  const int64_t run1 = store.BeginRun(100, &prev);
  ASSERT_TRUE(store.MarkCleanExit(run1, 200));
  const int64_t run2 = store.BeginRun(300, &prev);
  EXPECT_EQ(prev.run_id, run1);
  EXPECT_FALSE(prev.crashed);
  // run2 never reaches MarkCleanExit (crash / kill / power loss).
  const int64_t run3 = store.BeginRun(400, &prev);
  EXPECT_EQ(prev.run_id, run2);
  EXPECT_TRUE(prev.crashed);
  EXPECT_EQ(prev.started_at_ms, 300);
  EXPECT_GT(run3, run2);
}

// Covers: SES-007 (crash-loop protection)
TEST(SessionStore, CountsStartupCrashesInARow) {
  auto db = OpenMigrated();
  SessionStore store(*db);
  PreviousRun prev;
  const int64_t settled = store.BeginRun(1, &prev);
  EXPECT_EQ(prev.startup_crashes, 0);
  // A run that lived past startup and then crashed is not a startup crash.
  ASSERT_TRUE(store.MarkSettled(settled, 2));
  store.BeginRun(10, &prev);  // Crashes before settling...
  EXPECT_EQ(prev.startup_crashes, 0);
  EXPECT_TRUE(prev.crashed);
  store.BeginRun(20, &prev);  // ... twice ...
  EXPECT_EQ(prev.startup_crashes, 1);
  store.BeginRun(30, &prev);
  EXPECT_EQ(prev.startup_crashes, 2);
  const int64_t fourth = store.BeginRun(40, &prev);
  EXPECT_EQ(prev.startup_crashes, 3);
  EXPECT_GE(prev.startup_crashes, veyra::session::kStartupCrashLimit);
  // A clean exit (even an early one) ends the streak.
  ASSERT_TRUE(store.MarkCleanExit(fourth, 41));
  store.BeginRun(50, &prev);
  EXPECT_EQ(prev.startup_crashes, 0);
}

// ARC-020: schema v4 (runs.settled_at) keeps existing runs.
TEST(SessionStore, MigrationFromV3KeepsRuns) {
  std::string error;
  auto db = Database::Open(":memory:", &error);
  ASSERT_TRUE(db) << error;
  const auto& all = SessionStore::Migrations();
  const std::vector<veyra::db::Migration> v3(all.begin(), all.begin() + 3);
  ASSERT_EQ(v3.back().version, 3);
  ASSERT_TRUE(db->Migrate(v3, &error)) << error;
  ASSERT_TRUE(db->Execute(
      "INSERT INTO runs(id, started_at, clean_exit) VALUES (1, 100, 1);"
      "INSERT INTO runs(id, started_at, clean_exit) VALUES (2, 200, 0);"));
  ASSERT_TRUE(db->Migrate(all, &error)) << error;
  EXPECT_EQ(db->SchemaVersion(), all.back().version);
  SessionStore store(*db);
  PreviousRun prev;
  EXPECT_GT(store.BeginRun(300, &prev), 2);
  EXPECT_EQ(prev.run_id, 2);
  EXPECT_TRUE(prev.crashed);
  EXPECT_EQ(prev.startup_crashes, 1);  // Unknown settle time: counted.
}

TEST(SessionStore, SavesAndLoadsTheLatestSnapshotOfAnotherRun) {
  auto db = OpenMigrated();
  SessionStore store(*db);
  const int64_t run1 = store.BeginRun(1, nullptr);
  const SessionData s1 =
      Session({{"https://a.test/", "https://b.test/"}, {"https://c.test/"}}, 1);
  // Window 2 has one tab: active index 1 is invalid there; stored as given.
  SessionData expected = s1;
  expected.windows[1].active_index = 0;
  ASSERT_TRUE(store.Save(run1, s1, {}, 1000));
  // Repeated saves replace the run's snapshot.
  ASSERT_TRUE(store.Save(run1, s1, {}, 2000));
  EXPECT_EQ(store.SnapshotCount(), 1);

  const int64_t run2 = store.BeginRun(3000, nullptr);
  auto loaded = store.LoadLatestSnapshot(run2);
  ASSERT_TRUE(loaded);
  EXPECT_EQ(loaded->run_id, run1);
  EXPECT_EQ(loaded->saved_at_ms, 2000);
  EXPECT_EQ(loaded->data, expected);
  EXPECT_EQ(loaded->data.windows[0].tabs[1].title, "Title https://b.test/");
  // The current run's own snapshot is excluded.
  ASSERT_TRUE(store.Save(run2, Session({{"https://z.test/"}}), {}, 4000));
  EXPECT_EQ(store.LoadLatestSnapshot(run2)->run_id, run1);
  EXPECT_EQ(store.LoadLatestSnapshot(0)->run_id, run2);
}

TEST(SessionStore, KeepsOnlyTheLastThreeSnapshots) {
  auto db = OpenMigrated();
  SessionStore store(*db);
  std::vector<int64_t> runs;
  for (int i = 0; i < 5; ++i) {
    const int64_t run = store.BeginRun(i, nullptr);
    runs.push_back(run);
    ASSERT_TRUE(store.Save(
        run, Session({{"https://r" + std::to_string(i) + ".test/"}}), {}, i * 10));
    ASSERT_TRUE(store.MarkCleanExit(run, i * 10 + 1));
  }
  EXPECT_EQ(store.SnapshotCount(), veyra::session::kMaxSnapshots);
  auto count_runs = db->Prepare("SELECT COUNT(*) FROM snapshots WHERE run_id = ?;");
  for (int i = 0; i < 5; ++i) {
    count_runs->Reset();
    ASSERT_TRUE(count_runs->Bind(1, runs[i]).Step());
    EXPECT_EQ(count_runs->ColumnInt(0), i >= 2 ? 1 : 0) << "run " << i;
  }
  // No orphan rows left behind by the pruning.
  auto orphans = db->Prepare(
      "SELECT COUNT(*) FROM snapshot_tabs WHERE snapshot_id NOT IN "
      "(SELECT id FROM snapshots);");
  ASSERT_TRUE(orphans->Step());
  EXPECT_EQ(orphans->ColumnInt(0), 0);
}

TEST(SessionStore, SessionWithNothingToRestoreDropsTheRunsSnapshot) {
  auto db = OpenMigrated();
  SessionStore store(*db);
  const int64_t run1 = store.BeginRun(1, nullptr);
  ASSERT_TRUE(store.Save(run1, Session({{"https://a.test/"}}), {}, 10));
  store.MarkCleanExit(run1, 11);
  const int64_t run2 = store.BeginRun(20, nullptr);
  ASSERT_TRUE(store.Save(run2, Session({{"https://b.test/"}}), {}, 30));
  // The user closed everything but a new tab page: run2's snapshot goes, the
  // older run1 snapshot remains the latest restorable one.
  ASSERT_TRUE(store.Save(run2, Session({{"veyra://newtab/"}}), {}, 40));
  EXPECT_EQ(store.SnapshotCount(), 1);
  auto latest = store.LoadLatestSnapshot(0);
  ASSERT_TRUE(latest);
  EXPECT_EQ(latest->run_id, run1);
}

TEST(SessionStore, FailedSaveKeepsThePreviousSnapshot) {
  auto db = OpenMigrated();
  SessionStore store(*db);
  const int64_t run = store.BeginRun(1, nullptr);
  ASSERT_TRUE(store.Save(run, Session({{"https://a.test/"}}), {}, 10));
  // Break the closed list table so the save fails after the snapshot was
  // replaced inside the transaction.
  ASSERT_TRUE(db->Execute("DROP TABLE closed_tabs;"));
  EXPECT_FALSE(store.Save(run, Session({{"https://b.test/"}}),
                          {ClosedTab("https://x.test/", 5)}, 20));
  auto latest = store.LoadLatestSnapshot(0);
  ASSERT_TRUE(latest);
  EXPECT_EQ(latest->data.windows[0].tabs[0].url, "https://a.test/");
  EXPECT_EQ(latest->saved_at_ms, 10);
}

TEST(SessionStore, RecentlyClosedRoundTrip) {
  auto db = OpenMigrated();
  SessionStore store(*db);
  const int64_t run = store.BeginRun(1, nullptr);
  ClosedItem window;
  window.kind = ClosedKind::kWindow;
  window.closed_at_ms = 9;
  window.window = Session({{"https://w1.test/", "https://w2.test/"}}, 1).windows[0];
  std::vector<ClosedItem> closed = {ClosedTab("https://t.test/", 10), window};
  ASSERT_TRUE(store.Save(run, Session({{"https://a.test/"}}), closed, 10));
  auto loaded = store.LoadClosed();
  ASSERT_EQ(loaded.size(), 2u);
  EXPECT_EQ(loaded[0].kind, ClosedKind::kTab);
  EXPECT_EQ(loaded[0].primary().url, "https://t.test/");
  EXPECT_EQ(loaded[0].window_id, 3);
  EXPECT_EQ(loaded[0].index, 2);
  EXPECT_EQ(loaded[0].closed_at_ms, 10);
  EXPECT_EQ(loaded[1].kind, ClosedKind::kWindow);
  EXPECT_EQ(loaded[1].window, window.window);
  EXPECT_EQ(loaded[1].primary().url, "https://w2.test/");
  // Replaced, not appended.
  ASSERT_TRUE(store.Save(run, Session({{"https://a.test/"}}), {}, 11));
  EXPECT_TRUE(store.LoadClosed().empty());
}

TEST(SessionStore, StartupSettingsDefaultAndRoundTrip) {
  auto db = OpenMigrated();
  SessionStore store(*db);
  EXPECT_EQ(store.LoadStartup(), StartupSettings{});
  StartupSettings s;
  s.mode = StartupMode::kPages;
  s.pages = {"https://a.test/", "veyra://newtab/"};
  ASSERT_TRUE(store.SaveStartup(s));
  EXPECT_EQ(store.LoadStartup(), s);
  // Invalid entries are never stored.
  s.pages.push_back("javascript:alert(1)");
  ASSERT_TRUE(store.SaveStartup(s));
  EXPECT_EQ(store.LoadStartup().pages.size(), 2u);
  s.mode = StartupMode::kRestore;
  ASSERT_TRUE(store.SaveStartup(s));
  EXPECT_EQ(store.LoadStartup().mode, StartupMode::kRestore);
}

// SES-001 (0.2.10): a profile that never chose continues where it left off;
// an explicit choice (the new tab page included) is kept.
TEST(SessionStore, RestoreIsTheDefaultButAChoiceIsKept) {
  auto db = OpenMigrated();
  SessionStore store(*db);
  EXPECT_EQ(StartupSettings{}.mode, StartupMode::kRestore);
  EXPECT_EQ(store.LoadStartup().mode, StartupMode::kRestore);
  StartupSettings s;
  s.mode = StartupMode::kNewTab;
  ASSERT_TRUE(store.SaveStartup(s));
  EXPECT_EQ(store.LoadStartup().mode, StartupMode::kNewTab);
  // An unknown stored value (a newer Veyra's mode) falls back to the default.
  ASSERT_TRUE(db->Execute("UPDATE settings SET value = 'later' WHERE key = 'startup_mode';"));
  EXPECT_EQ(store.LoadStartup().mode, StartupMode::kRestore);
}

TEST(SessionStore, SurvivesReopeningTheFile) {
  TempFile file;
  int64_t run1 = 0;
  {
    auto db = OpenMigrated(file.path);
    SessionStore store(*db);
    run1 = store.BeginRun(1, nullptr);
    ASSERT_TRUE(store.Save(run1, Session({{"https://a.test/"}}), {}, 10));
    // No MarkCleanExit: simulates a crash after the last debounced write.
  }
  auto db = OpenMigrated(file.path);
  SessionStore store(*db);
  PreviousRun prev;
  const int64_t run2 = store.BeginRun(20, &prev);
  EXPECT_EQ(prev.run_id, run1);
  EXPECT_TRUE(prev.crashed);
  auto last = store.LoadLatestSnapshot(run2);
  ASSERT_TRUE(last);
  EXPECT_EQ(last->data.windows[0].tabs[0].url, "https://a.test/");
}

// End to end on the core: events -> model -> store -> next run.
TEST(SessionStore, QuitKeepsLastWindowForTheNextRun) {
  using veyra::session::SessionModel;
  using veyra::session::TabState;
  auto db = OpenMigrated();
  SessionStore store(*db);
  const int64_t run1 = store.BeginRun(1, nullptr);
  SessionModel m;
  auto tab = [](int w, int id, int idx, const char* url) {
    TabState t;
    t.window_id = w;
    t.tab_id = id;
    t.index = idx;
    t.url = url;
    t.active = true;
    return t;
  };
  m.TabCreated(tab(1, 1, 0, "https://one.test/"));
  m.TabCreated(tab(2, 2, 0, "https://two.test/"));
  m.TabCreated(tab(2, 3, 1, "https://three.test/"));
  // Window 1 closes on its own, then the app quits by closing window 2.
  m.TabClosed(tab(1, 1, 0, "https://one.test/"), true, 5);
  m.WindowClosed(1, false, 5);
  m.TabClosed(tab(2, 2, 0, "https://two.test/"), true, 6);
  m.TabClosed(tab(2, 3, 1, "https://three.test/"), true, 6);
  m.WindowClosed(2, true, 6);
  ASSERT_TRUE(store.Save(run1, m.Snapshot(), m.ClosedList(), 6));
  ASSERT_TRUE(store.MarkCleanExit(run1, 7));

  PreviousRun prev;
  const int64_t run2 = store.BeginRun(10, &prev);
  EXPECT_FALSE(prev.crashed);
  auto last = store.LoadLatestSnapshot(run2);
  ASSERT_TRUE(last);
  ASSERT_EQ(last->data.windows.size(), 1u);
  ASSERT_EQ(last->data.windows[0].tabs.size(), 2u);
  EXPECT_EQ(last->data.windows[0].tabs[1].url, "https://three.test/");
  EXPECT_EQ(last->data.windows[0].active_index, 1);
  auto closed = store.LoadClosed();
  ASSERT_EQ(closed.size(), 1u);
  EXPECT_EQ(closed[0].kind, ClosedKind::kWindow);
  EXPECT_EQ(closed[0].primary().url, "https://one.test/");
}
