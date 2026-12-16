// Covers: SES-001 (model + debounce), STR-001 (recently closed)

#include "app/features/session/core/session_model.h"

#include "tests/gtest/include/gtest/gtest.h"

using veyra::session::ClosedKind;
using veyra::session::SaveDebouncer;
using veyra::session::SavedTab;
using veyra::session::SessionData;
using veyra::session::SessionModel;
using veyra::session::TabState;

namespace {

TabState Tab(int window, int id, int index, const std::string& url,
             bool active = false, const std::string& title = "t") {
  TabState t;
  t.window_id = window;
  t.tab_id = id;
  t.index = index;
  t.url = url;
  t.title = title;
  t.active = active;
  return t;
}

std::vector<std::string> Urls(const SessionData& data, size_t window) {
  std::vector<std::string> out;
  for (const SavedTab& t : data.windows.at(window).tabs) out.push_back(t.url);
  return out;
}

// Window 1: a, b (active), c. Window 2: d.
void OpenTwoWindows(SessionModel& m) {
  m.TabCreated(Tab(1, 1, 0, "https://a.test/", true));
  m.TabCreated(Tab(1, 2, 1, "https://b.test/", true));
  m.TabActivated(Tab(1, 2, 1, "https://b.test/", true));
  m.TabCreated(Tab(1, 3, 2, "https://c.test/"));
  m.TabCreated(Tab(2, 4, 0, "https://d.test/", true));
}

}  // namespace

TEST(SessionModel, BuildsWindowsAndTabsFromEvents) {
  SessionModel m;
  OpenTwoWindows(m);
  const SessionData s = m.Snapshot();
  ASSERT_EQ(s.windows.size(), 2u);
  EXPECT_EQ(Urls(s, 0), (std::vector<std::string>{"https://a.test/",
                                                  "https://b.test/",
                                                  "https://c.test/"}));
  EXPECT_EQ(s.windows[0].active_index, 1);
  EXPECT_EQ(Urls(s, 1), (std::vector<std::string>{"https://d.test/"}));
  EXPECT_EQ(s.TabCount(), 4);
}

TEST(SessionModel, InsertsAtIndexAndTracksNavigationAndTitles) {
  SessionModel m;
  m.TabCreated(Tab(1, 1, 0, "https://a.test/", true));
  m.TabCreated(Tab(1, 2, 0, "https://first.test/"));
  EXPECT_TRUE(m.TabUpdated(Tab(1, 1, 1, "https://a.test/next", false, "Next")));
  EXPECT_FALSE(m.TabUpdated(Tab(1, 1, 1, "https://a.test/next", false, "Next")));
  EXPECT_FALSE(m.TabUpdated(Tab(9, 1, 0, "https://x.test/")));  // Unknown window.
  const SessionData s = m.Snapshot();
  EXPECT_EQ(Urls(s, 0), (std::vector<std::string>{"https://first.test/",
                                                  "https://a.test/next"}));
  EXPECT_EQ(s.windows[0].tabs[1].title, "Next");
  EXPECT_EQ(s.windows[0].active_index, 1);
  EXPECT_TRUE(m.TabActivated(Tab(1, 2, 0, "https://first.test/", true)));
  EXPECT_FALSE(m.TabActivated(Tab(1, 2, 0, "https://first.test/", true)));
  EXPECT_EQ(m.Snapshot().windows[0].active_index, 0);
}

TEST(SessionModel, SkipsSidebarAndUnrestorableUrls) {
  SessionModel m;
  m.TabCreated(Tab(1, 1, 0, "veyra://ui/"));
  m.TabCreated(Tab(1, 2, 1, "javascript:alert(1)"));
  m.TabCreated(Tab(1, 3, 2, "veyra://newtab/", true));
  m.TabCreated(Tab(1, 4, 3, "https://a.test/"));
  const SessionData s = m.Snapshot();
  EXPECT_EQ(Urls(s, 0), (std::vector<std::string>{"veyra://newtab/",
                                                  "https://a.test/"}));
  EXPECT_EQ(s.windows[0].active_index, 0);
}

TEST(SessionModel, ClosingATabRemovesItAndRecordsIt) {
  SessionModel m;
  OpenTwoWindows(m);
  // b closes: the window activated c first.
  m.TabActivated(Tab(1, 3, 2, "https://c.test/", true));
  EXPECT_TRUE(m.TabClosed(Tab(1, 2, 1, "https://b.test/", false, "B"),
                          /*window_closing=*/false, 1000));
  const SessionData s = m.Snapshot();
  EXPECT_EQ(Urls(s, 0), (std::vector<std::string>{"https://a.test/",
                                                  "https://c.test/"}));
  EXPECT_EQ(s.windows[0].active_index, 1);
  ASSERT_EQ(m.closed().size(), 1u);
  const auto& item = m.closed().front();
  EXPECT_EQ(item.kind, ClosedKind::kTab);
  EXPECT_EQ(item.window_id, 1);
  EXPECT_EQ(item.index, 1);
  EXPECT_EQ(item.closed_at_ms, 1000);
  EXPECT_EQ(item.primary().url, "https://b.test/");
  EXPECT_EQ(item.primary().title, "B");
}

TEST(SessionModel, NewTabPagesAreNotRecordedAsClosed) {
  SessionModel m;
  m.TabCreated(Tab(1, 1, 0, "https://a.test/", true));
  m.TabCreated(Tab(1, 2, 1, "veyra://newtab/"));
  const uint64_t version = m.closed_version();
  EXPECT_TRUE(m.TabClosed(Tab(1, 2, 1, "veyra://newtab/"), false, 1));
  EXPECT_TRUE(m.closed().empty());
  EXPECT_EQ(m.closed_version(), version);
}

TEST(SessionModel, QuittingKeepsTheLastWindow) {
  SessionModel m;
  m.TabCreated(Tab(1, 1, 0, "https://a.test/", true));
  m.TabCreated(Tab(1, 2, 1, "https://b.test/"));
  const SessionData before = m.Snapshot();
  // The window closes: its tabs report window_closing=true, then the window.
  EXPECT_FALSE(m.TabClosed(Tab(1, 2, 1, "https://b.test/"), true, 5));
  EXPECT_FALSE(m.TabClosed(Tab(1, 1, 0, "https://a.test/", true), true, 5));
  EXPECT_FALSE(m.WindowClosed(1, /*last_window=*/true, 5));
  EXPECT_EQ(m.Snapshot(), before);
  EXPECT_TRUE(m.closed().empty());
  EXPECT_TRUE(m.quitting());
}

// TAB-001: the tabs are closed one by one and the last one closes the window,
// before the earlier tabs' browsers are gone. Those are single closes (listed
// as closed tabs, out of the session) in whatever order the platform reports
// them; only the last tab stays with the window, restored at the next start.
TEST(SessionModel, TabsClosedBeforeTheLastOneLeaveTheSessionInAnyOrder) {
  SessionModel m;
  m.TabCreated(Tab(1, 1, 0, "https://a.test/", true));
  m.TabCreated(Tab(1, 2, 1, "https://b.test/"));
  m.TabCreated(Tab(1, 3, 2, "https://c.test/"));
  EXPECT_TRUE(m.TabClosed(Tab(1, 1, 0, "https://a.test/", false, "A"), false, 5));
  EXPECT_FALSE(m.TabClosed(Tab(1, 3, 1, "https://c.test/", true), true, 5));  // With the window.
  EXPECT_TRUE(m.TabClosed(Tab(1, 2, 0, "https://b.test/", false, "B"), false, 5));  // After it.
  EXPECT_FALSE(m.WindowClosed(1, /*last_window=*/true, 5));
  const SessionData s = m.Snapshot();
  ASSERT_EQ(s.windows.size(), 1u);
  EXPECT_EQ(Urls(s, 0), (std::vector<std::string>{"https://c.test/"}));
  ASSERT_EQ(m.closed().size(), 2u);
  EXPECT_EQ(m.closed()[0].primary().title, "B");
  EXPECT_EQ(m.closed()[1].primary().title, "A");
}

// TAB-001 / PIN-002: a window closes because its last unpinned tab closed;
// it is not the profile's last window, so it goes to recently closed, but its
// pinned tabs stay in the session (carried after the other window's pinned
// tabs) and come back at the next start.
TEST(SessionModel, PinnedTabsOutliveAWindowClosedByItsLastUnpinnedTab) {
  SessionModel m;
  auto pinned = [](TabState t) { t.pinned = true; return t; };
  m.TabCreated(Tab(1, 1, 0, "https://p1.test/", true));
  m.TabCreated(Tab(1, 2, 1, "https://a.test/"));
  m.StripChanged(1, {pinned(Tab(1, 1, 0, "https://p1.test/")), Tab(1, 2, 1, "https://a.test/", true)}, {});
  m.TabCreated(Tab(2, 3, 0, "https://p2.test/"));
  m.TabCreated(Tab(2, 4, 1, "https://b.test/", true, "B"));
  m.StripChanged(2, {pinned(Tab(2, 3, 0, "https://p2.test/")), Tab(2, 4, 1, "https://b.test/", true, "B")}, {});
  m.KeepPinnedTabs(2);
  m.TabClosed(Tab(2, 3, 0, "https://p2.test/"), true, 9);
  m.TabClosed(Tab(2, 4, 1, "https://b.test/"), true, 9);
  EXPECT_TRUE(m.WindowClosed(2, /*last_window=*/false, 9));
  SessionData s = m.Snapshot();
  ASSERT_EQ(s.windows.size(), 1u);
  EXPECT_EQ(Urls(s, 0), (std::vector<std::string>{"https://p1.test/", "https://p2.test/",
                                                  "https://a.test/"}));
  EXPECT_TRUE(s.windows[0].tabs[1].pinned);
  // Recently closed keeps the rest of the window, not the pinned tab.
  ASSERT_EQ(m.closed().size(), 1u);
  EXPECT_EQ(m.closed().front().kind, ClosedKind::kWindow);
  ASSERT_EQ(m.closed().front().window.tabs.size(), 1u);
  EXPECT_EQ(m.closed().front().window.tabs[0].url, "https://b.test/");
  // The real window 1 does not list the carried tab: it stays where it is.
  m.StripChanged(1, {pinned(Tab(1, 1, 0, "https://p1.test/")), Tab(1, 2, 1, "https://a.test/", true)}, {});
  EXPECT_EQ(Urls(m.Snapshot(), 0), (std::vector<std::string>{"https://p1.test/", "https://p2.test/",
                                                             "https://a.test/"}));
  // Without another window to carry them, the whole window stays.
  SessionModel one;
  one.TabCreated(Tab(5, 7, 0, "https://p.test/"));
  one.TabCreated(Tab(5, 8, 1, "https://c.test/", true));
  one.StripChanged(5, {pinned(Tab(5, 7, 0, "https://p.test/")), Tab(5, 8, 1, "https://c.test/", true)}, {});
  one.KeepPinnedTabs(5);
  one.TabClosed(Tab(5, 8, 1, "https://c.test/"), true, 1);
  EXPECT_FALSE(one.WindowClosed(5, /*last_window=*/false, 1));
  EXPECT_EQ(one.Snapshot().TabCount(), 2);
  EXPECT_TRUE(one.closed().empty());
}

TEST(SessionModel, ClosingOneOfSeveralWindowsMovesItToRecentlyClosed) {
  SessionModel m;
  OpenTwoWindows(m);
  m.TabClosed(Tab(1, 1, 0, "https://a.test/"), true, 7);
  m.TabClosed(Tab(1, 3, 1, "https://c.test/"), true, 7);
  // Still in the session until the window is gone.
  EXPECT_EQ(m.Snapshot().windows.size(), 2u);
  m.TabClosed(Tab(1, 2, 0, "https://b.test/", true), true, 7);
  EXPECT_TRUE(m.WindowClosed(1, /*last_window=*/false, 7));
  const SessionData s = m.Snapshot();
  ASSERT_EQ(s.windows.size(), 1u);
  EXPECT_EQ(Urls(s, 0), (std::vector<std::string>{"https://d.test/"}));
  ASSERT_EQ(m.closed().size(), 1u);
  const auto& item = m.closed().front();
  EXPECT_EQ(item.kind, ClosedKind::kWindow);
  EXPECT_EQ(item.closed_at_ms, 7);
  ASSERT_EQ(item.window.tabs.size(), 3u);
  EXPECT_EQ(item.window.tabs[0].url, "https://a.test/");
  EXPECT_EQ(item.window.active_index, 1);
  EXPECT_EQ(item.primary().url, "https://b.test/");
  // Then the last window closes: it stays (the app quits).
  EXPECT_FALSE(m.WindowClosed(2, true, 8));
  EXPECT_EQ(m.Snapshot().windows.size(), 1u);
}

TEST(SessionModel, AWindowOfNewTabPagesIsNotRecordedAsClosed) {
  SessionModel m;
  m.TabCreated(Tab(1, 1, 0, "https://a.test/", true));
  m.TabCreated(Tab(2, 2, 0, "veyra://newtab/", true));
  m.TabClosed(Tab(2, 2, 0, "veyra://newtab/"), true, 1);
  EXPECT_TRUE(m.WindowClosed(2, false, 1));
  EXPECT_TRUE(m.closed().empty());
  EXPECT_EQ(m.Snapshot().windows.size(), 1u);
}

TEST(SessionModel, SetQuittingKeepsEveryWindowThatCloses) {
  SessionModel m;
  OpenTwoWindows(m);
  m.SetQuitting();
  m.TabClosed(Tab(1, 1, 0, "https://a.test/"), true, 1);
  EXPECT_FALSE(m.WindowClosed(1, false, 1));
  EXPECT_FALSE(m.WindowClosed(2, true, 1));
  EXPECT_EQ(m.Snapshot().windows.size(), 2u);
  EXPECT_EQ(m.Snapshot().TabCount(), 4);
  EXPECT_TRUE(m.closed().empty());
}

TEST(SessionModel, RecentlyClosedIsCappedNewestFirstAndTakeable) {
  SessionModel m;
  m.TabCreated(Tab(1, 1000, 0, "https://keep.test/", true));
  for (int i = 1; i <= 30; ++i) {
    m.TabCreated(Tab(1, i, 1, "https://t" + std::to_string(i) + ".test/"));
    m.TabClosed(Tab(1, i, 1, ""), false, i);
  }
  ASSERT_EQ(m.closed().size(), veyra::session::kMaxClosedItems);
  EXPECT_EQ(m.closed().front().primary().url, "https://t30.test/");
  EXPECT_EQ(m.closed().back().primary().url, "https://t6.test/");

  const int64_t id = m.closed()[2].id;  // t28
  auto taken = m.TakeClosed(id);
  ASSERT_TRUE(taken);
  EXPECT_EQ(taken->primary().url, "https://t28.test/");
  EXPECT_FALSE(m.TakeClosed(id));
  auto latest = m.TakeLatestClosed();
  ASSERT_TRUE(latest);
  EXPECT_EQ(latest->primary().url, "https://t30.test/");
  EXPECT_EQ(m.closed().size(), veyra::session::kMaxClosedItems - 2);
}

TEST(SessionModel, RemovedClosedItemsLeaveTheListAndCanComeBack) {
  // NTP-004: the new tab page's X button, and its Undo.
  SessionModel m;
  m.TabCreated(Tab(1, 1000, 0, "https://keep.test/", true));
  for (int i = 1; i <= 4; ++i) {
    m.TabCreated(Tab(1, i, 1, "https://t" + std::to_string(i) + ".test/"));
    m.TabClosed(Tab(1, i, 1, ""), false, i * 10);
  }
  // Newest first: t4 t3 t2 t1.
  const int64_t t3 = m.closed()[1].id;
  const uint64_t version = m.closed_version();
  EXPECT_TRUE(m.RemoveClosed(t3));
  EXPECT_GT(m.closed_version(), version);
  ASSERT_EQ(m.closed().size(), 3u);
  EXPECT_EQ(m.closed()[1].primary().url, "https://t2.test/");
  EXPECT_FALSE(m.RemoveClosed(t3));     // Gone already.
  EXPECT_FALSE(m.TakeClosed(t3));       // Cannot be reopened either.
  // Saved without it (the store saves ClosedList()).
  for (const auto& c : m.ClosedList()) EXPECT_NE(c.primary().url, "https://t3.test/");

  // Undo puts it back where it was, same id, even after a newer close.
  m.TabCreated(Tab(1, 5, 1, "https://t5.test/"));
  m.TabClosed(Tab(1, 5, 1, ""), false, 50);
  EXPECT_TRUE(m.UndoRemoveClosed(t3));
  ASSERT_EQ(m.closed().size(), 5u);
  EXPECT_EQ(m.closed()[2].primary().url, "https://t3.test/");
  EXPECT_EQ(m.closed()[2].id, t3);
  EXPECT_FALSE(m.UndoRemoveClosed(t3));  // Only once.
  EXPECT_FALSE(m.UndoRemoveClosed(12345));

  // Everything removed: the list is empty; the latest removals can still
  // come back, the oldest beyond kMaxRemovedKept cannot.
  for (int i = 6; i <= 10; ++i) {
    m.TabCreated(Tab(1, i, 1, "https://t" + std::to_string(i) + ".test/"));
    m.TabClosed(Tab(1, i, 1, ""), false, i * 10);
  }
  std::vector<int64_t> ids;  // Newest first.
  for (const auto& c : m.closed()) ids.push_back(c.id);
  ASSERT_EQ(ids.size(), 10u);
  for (int64_t id : ids) EXPECT_TRUE(m.RemoveClosed(id));
  EXPECT_TRUE(m.closed().empty());
  EXPECT_FALSE(m.UndoRemoveClosed(ids[0]));  // Removed first, dropped since.
  EXPECT_TRUE(m.UndoRemoveClosed(ids.back()));
  EXPECT_EQ(m.closed().size(), 1u);
}

TEST(SessionModel, LoadedClosedItemsGoAfterNewOnesWithFreshIds) {
  SessionModel m;
  m.TabCreated(Tab(1, 1, 0, "https://a.test/", true));
  m.TabCreated(Tab(1, 2, 1, "https://new.test/"));
  m.TabClosed(Tab(1, 2, 1, ""), false, 50);
  veyra::session::ClosedItem old;
  old.id = 1;  // Ignored.
  old.kind = ClosedKind::kTab;
  old.window.tabs.push_back({"https://old.test/", "Old"});
  m.AppendLoadedClosed({old});
  ASSERT_EQ(m.closed().size(), 2u);
  EXPECT_EQ(m.closed()[0].primary().url, "https://new.test/");
  EXPECT_EQ(m.closed()[1].primary().url, "https://old.test/");
  EXPECT_NE(m.closed()[0].id, m.closed()[1].id);
}

TEST(SaveDebouncer, WritesSoonAfterAQuietChange) {
  SaveDebouncer d(5000, 1000);
  EXPECT_EQ(d.OnChange(10'000), 1000);
  EXPECT_EQ(d.OnChange(10'200), -1);  // Timer already pending.
  EXPECT_TRUE(d.OnTimer(11'000));
  EXPECT_FALSE(d.dirty());
}

TEST(SaveDebouncer, WritesAtMostEveryFiveSecondsWhileChanging) {
  SaveDebouncer d(5000, 1000);
  int64_t now = 0;
  std::vector<int64_t> writes;
  int64_t timer_at = -1;
  // A change every 300 ms for 30 s.
  for (now = 0; now <= 30'000; now += 100) {
    if (timer_at >= 0 && now >= timer_at) {
      timer_at = -1;
      if (d.OnTimer(now)) writes.push_back(now);
    }
    if (now % 300 == 0) {
      const int64_t delay = d.OnChange(now);
      if (delay >= 0) timer_at = now + delay;
    }
  }
  ASSERT_GE(writes.size(), 5u);
  EXPECT_EQ(writes.front(), 1000);
  for (size_t i = 1; i < writes.size(); ++i) {
    EXPECT_GE(writes[i] - writes[i - 1], 5000);
    EXPECT_LE(writes[i] - writes[i - 1], 5100);  // ≤ 5 s of loss.
  }
}

TEST(SaveDebouncer, TimerWithoutChangesDoesNotWrite) {
  SaveDebouncer d(5000, 1000);
  EXPECT_EQ(d.OnChange(0), 1000);
  d.MarkSaved(500);  // e.g. a flush on shutdown.
  EXPECT_FALSE(d.OnTimer(1000));
  // Next change respects the interval from the flush.
  EXPECT_EQ(d.OnChange(2000), 3500);
}

TEST(SessionTypes, UrlRules) {
  using namespace veyra::session;
  EXPECT_TRUE(IsSidebarUrl("veyra://ui/"));
  EXPECT_TRUE(IsSidebarUrl("VEYRA://ui/index.html"));
  EXPECT_FALSE(IsSidebarUrl("veyra://newtab/"));
  EXPECT_TRUE(IsNewTabPageUrl("veyra://newtab/"));
  EXPECT_TRUE(IsRestorableUrl("veyra://history/"));
  EXPECT_FALSE(IsRestorableUrl("veyra://ui/"));
  EXPECT_FALSE(IsRestorableUrl("veyra://unknown/"));
  EXPECT_FALSE(IsRestorableUrl("veyra://welcome/"));  // ONB-001: shown once, never restored.
  EXPECT_FALSE(IsRestorableUrl("JavaScript:void(0)"));
  EXPECT_FALSE(IsRestorableUrl(""));
  EXPECT_FALSE(IsRestorableUrl("data:," + std::string(kMaxSavedUrlLength, 'a')));
  EXPECT_TRUE(IsRestorableUrl("https://example.com/"));
  EXPECT_FALSE(IsMeaningfulUrl("veyra://newtab/"));
  EXPECT_FALSE(IsMeaningfulUrl("about:blank"));
  EXPECT_TRUE(IsMeaningfulUrl("veyra://history/"));

  EXPECT_TRUE(IsValidStartupPage("https://example.com/"));
  EXPECT_TRUE(IsValidStartupPage("HTTP://example.com"));
  EXPECT_TRUE(IsValidStartupPage("veyra://newtab/"));
  EXPECT_FALSE(IsValidStartupPage("veyra://ui/"));
  EXPECT_FALSE(IsValidStartupPage("https://"));
  EXPECT_FALSE(IsValidStartupPage("file:///C:/x"));
  EXPECT_FALSE(IsValidStartupPage("javascript:alert(1)"));
  EXPECT_FALSE(IsValidStartupPage("https://a b.test/"));
  EXPECT_FALSE(IsValidStartupPage("https://a.test/\n"));
  EXPECT_FALSE(IsValidStartupPage("https://" + std::string(kMaxStartupPageLength, 'a')));

  EXPECT_EQ(ParseStartupMode("restore"), StartupMode::kRestore);
  EXPECT_EQ(ParseStartupMode("Restore"), std::nullopt);
  EXPECT_EQ(StartupModeName(StartupMode::kPages), "pages");

  // UTF-8 safe truncation: 'é' is 2 bytes.
  std::string title(kMaxSavedTitleLength - 1, 'a');
  title += "\xC3\xA9xyz";
  const std::string cut = TruncateTitle(title);
  EXPECT_EQ(cut.size(), kMaxSavedTitleLength - 1);
}

// TAB-017: ghost tabs stay in the running session (with their clock) but
// never become recently closed, alone or in a closed window.
TEST(SessionModel, GhostTabsAreSavedButNeverRecentlyClosed) {
  SessionModel m;
  OpenTwoWindows(m);
  TabState ghost = Tab(1, 5, 3, "https://ghost.test/");
  ghost.ghost = true;
  ghost.ghost_minutes = 60;
  ghost.ghost_last_used_ms = 1234;
  m.TabCreated(ghost);
  SessionData s = m.Snapshot();
  ASSERT_EQ(s.windows[0].tabs.size(), 4u);
  EXPECT_TRUE(s.windows[0].tabs[3].ghost);
  EXPECT_EQ(s.windows[0].tabs[3].ghost_minutes, 60);
  EXPECT_EQ(s.windows[0].tabs[3].ghost_last_used_ms, 1234);
  EXPECT_TRUE(m.TabClosed(ghost, false, 5));
  EXPECT_TRUE(m.closed().empty());

  // A closed window is recorded without its ghosts.
  ghost.tab_id = 6;
  ghost.window_id = 2;
  ghost.index = 1;
  m.TabCreated(ghost);
  m.TabClosed(Tab(2, 4, 0, "https://d.test/"), true, 7);
  m.TabClosed(ghost, true, 7);
  EXPECT_TRUE(m.WindowClosed(2, false, 7));
  ASSERT_EQ(m.closed().size(), 1u);
  ASSERT_EQ(m.closed().front().window.tabs.size(), 1u);
  EXPECT_EQ(m.closed().front().window.tabs[0].url, "https://d.test/");
}

// TAB-016: an undo reopened closed tabs; their recently-closed entries go,
// also when the close is reported after the undo.
TEST(SessionModel, ForgetClosedTabsNowAndWhenReportedLater) {
  SessionModel m;
  OpenTwoWindows(m);
  m.TabClosed(Tab(1, 1, 0, "https://a.test/"), false, 100);
  ASSERT_EQ(m.closed().size(), 1u);
  m.ForgetClosedTabs(1, {"https://a.test/", "https://c.test/"}, 200);
  EXPECT_TRUE(m.closed().empty());
  // c's close arrives late: not recorded.
  m.TabClosed(Tab(1, 3, 1, "https://c.test/"), false, 300);
  EXPECT_TRUE(m.closed().empty());
  // A pending forget is for its own window and address, and expires.
  m.ForgetClosedTabs(2, {"https://d.test/"}, 400);
  m.TabCreated(Tab(1, 7, 1, "https://e.test/"));
  m.TabClosed(Tab(1, 7, 1, "https://e.test/"), false, 500);
  EXPECT_EQ(m.closed().size(), 1u);
  m.TabCreated(Tab(2, 8, 1, "https://f.test/"));
  m.TabClosed(Tab(2, 4, 0, "https://d.test/"), false,
              400 + SessionModel::kForgetPendingMs + 1);
  EXPECT_EQ(m.closed().size(), 2u);
}

// TAB-005 / SES-001 (0.2.10): a muted tab is saved muted, and unmuting it
// is a change worth saving.
TEST(SessionModel, MutedTabsAreSavedMuted) {
  SessionModel m;
  m.TabCreated(Tab(1, 1, 0, "https://a.test/", true));
  TabState t = Tab(1, 2, 1, "https://b.test/", false);
  t.muted = true;
  m.TabCreated(t);
  SessionData s = m.Snapshot();
  ASSERT_EQ(s.windows[0].tabs.size(), 2u);
  EXPECT_FALSE(s.windows[0].tabs[0].muted);
  EXPECT_TRUE(s.windows[0].tabs[1].muted);
  t.muted = false;
  EXPECT_TRUE(m.TabUpdated(t));
  EXPECT_FALSE(m.Snapshot().windows[0].tabs[1].muted);
  EXPECT_FALSE(m.TabUpdated(t));  // Nothing changed.
}
