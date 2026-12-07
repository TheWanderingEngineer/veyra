// The tab undo stack and layout restore (app/core/tabs/tab_undo.h): undoing
// an action gives the strip back as it was, whatever happened since.
// Covers: TAB-016

#include "app/core/tabs/tab_undo.h"

#include <string>
#include <vector>

#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::tabs {
namespace {

TabGroup Group(int id, std::string title = "G", std::string color = "blue") {
  TabGroup g;
  g.id = id;
  g.title = std::move(title);
  g.color = std::move(color);
  return g;
}

// "1 2p [7: 3 4] 5": ids, p = pinned, [group: ...].
std::string Describe(const TabStripModel& m) {
  std::string out;
  int group = 0;
  for (const TabEntry& e : m.tabs()) {
    if (group && e.group != group) out += "]";
    if (!out.empty()) out += " ";
    if (e.group && e.group != group) out += "[" + std::to_string(e.group) + ": ";
    group = e.group;
    out += std::to_string(e.id) + (e.pinned ? "p" : "");
  }
  if (group) out += "]";
  return out;
}

// 1p 2p 3 [10: 4 5 6] 7 8
TabStripModel Sample() {
  TabStripModel m;
  for (int id = 1; id <= 8; ++id) m.Insert(id, -1, id <= 2);
  m.CreateGroup(Group(10, "Work", "red"), {4, 5, 6});
  return m;
}

int SameId(int id) { return id; }

TEST(TabUndo, SampleLooksRight) {
  EXPECT_EQ(Describe(Sample()), "1p 2p 3 [10: 4 5 6] 7 8");
}

TEST(TabUndo, UndoMoveRestoresOrder) {
  const TabStripModel before = Sample();
  TabStripModel now = before;
  ASSERT_TRUE(now.Move(8, 2, 0));
  ASSERT_TRUE(now.Move(3, 7, 0));
  const TabStripModel back = RestoreLayout(before, now, SameId);
  EXPECT_EQ(Describe(back), Describe(before));
  EXPECT_TRUE(back.Valid());
}

TEST(TabUndo, UndoMoveOutOfAndIntoGroup) {
  const TabStripModel before = Sample();
  TabStripModel now = before;
  ASSERT_TRUE(now.Move(5, 7, 0));   // Out of the group, to the end.
  ASSERT_TRUE(now.Move(7, 3, 10));  // Into the group.
  EXPECT_EQ(Describe(RestoreLayout(before, now, SameId)), Describe(before));
}

TEST(TabUndo, UndoPinAndUnpin) {
  const TabStripModel before = Sample();
  TabStripModel now = before;
  ASSERT_TRUE(now.SetPinned(5, true));   // Leaves its group.
  ASSERT_TRUE(now.SetPinned(1, false));
  const TabStripModel back = RestoreLayout(before, now, SameId);
  EXPECT_EQ(Describe(back), "1p 2p 3 [10: 4 5 6] 7 8");
}

TEST(TabUndo, UndoGroupCreate) {
  const TabStripModel before = Sample();
  TabStripModel now = before;
  ASSERT_TRUE(now.CreateGroup(Group(11), {8, 3}));
  const TabStripModel back = RestoreLayout(before, now, SameId);
  EXPECT_EQ(Describe(back), Describe(before));
  EXPECT_EQ(back.FindGroup(11), nullptr);  // The new group is gone.
}

TEST(TabUndo, UndoUngroupBringsTheGroupBackWithItsLook) {
  const TabStripModel before = Sample();
  TabStripModel now = before;
  ASSERT_TRUE(now.Ungroup(10));
  ASSERT_EQ(now.FindGroup(10), nullptr);
  const TabStripModel back = RestoreLayout(before, now, SameId);
  EXPECT_EQ(Describe(back), Describe(before));
  ASSERT_NE(back.FindGroup(10), nullptr);
  EXPECT_EQ(back.FindGroup(10)->title, "Work");
  EXPECT_EQ(back.FindGroup(10)->color, "red");
}

TEST(TabUndo, RecreatedGroupGetsTheIdTheCallerChooses) {
  TabStripModel before = Sample();
  before.SetGroupMirrorId(10, "mirror-1");
  TabStripModel now = before;
  ASSERT_TRUE(now.Ungroup(10));
  const TabStripModel back = RestoreLayout(before, now, [](int) { return 42; });
  EXPECT_EQ(Describe(back), "1p 2p 3 [42: 4 5 6] 7 8");
  EXPECT_EQ(back.FindGroup(42)->mirror_id, "");  // A normal group now.
}

TEST(TabUndo, ExistingGroupKeepsItsCurrentLook) {
  const TabStripModel before = Sample();
  TabStripModel now = before;
  ASSERT_TRUE(now.Move(6, 7, 0));
  ASSERT_TRUE(now.UpdateGroup(10, std::string("Renamed"), std::string("green"), true));
  const TabStripModel back = RestoreLayout(before, now, SameId);
  EXPECT_EQ(Describe(back), Describe(before));
  EXPECT_EQ(back.FindGroup(10)->title, "Renamed");
  EXPECT_EQ(back.FindGroup(10)->color, "green");
  EXPECT_TRUE(back.FindGroup(10)->collapsed);
}

TEST(TabUndo, UndoCloseWithReopenedTabs) {
  const TabStripModel before = Sample();
  TabStripModel now = before;
  // "Delete group": 4, 5, 6 close (the group goes with them).
  for (int id : {4, 5, 6}) now.Remove(id);
  ASSERT_EQ(now.FindGroup(10), nullptr);
  // The window reopens them as 104, 105, 106 (anywhere) and remaps.
  TabStripModel remapped = before;
  for (int id : {4, 5, 6}) {
    now.Insert(id + 100, -1);
    remapped = RemapTabId(remapped, id, id + 100);
  }
  const TabStripModel back = RestoreLayout(remapped, now, SameId);
  EXPECT_EQ(Describe(back), "1p 2p 3 [10: 104 105 106] 7 8");
  EXPECT_EQ(back.FindGroup(10)->title, "Work");
}

TEST(TabUndo, TabsOpenedSinceStayWhereTheyAre) {
  const TabStripModel before = Sample();
  TabStripModel now = before;
  ASSERT_TRUE(now.Move(3, 7, 0));  // The action: 3 to the end.
  now.Insert(20, now.IndexOf(7) + 1);  // Opened since, after 7.
  now.Insert(21, -1);                  // And one at the end.
  const TabStripModel back = RestoreLayout(before, now, SameId);
  EXPECT_EQ(Describe(back), "1p 2p 3 [10: 4 5 6] 7 20 8 21");
  EXPECT_TRUE(back.Valid());
}

TEST(TabUndo, TabOpenedSinceInAGroupStaysInIt) {
  const TabStripModel before = Sample();
  TabStripModel now = before;
  ASSERT_TRUE(now.Move(8, 2, 0));
  now.Insert(30, now.IndexOf(5) + 1, false, 10);  // New tab in the group.
  const TabStripModel back = RestoreLayout(before, now, SameId);
  EXPECT_EQ(Describe(back), "1p 2p 3 [10: 4 5 30 6] 7 8");
}

TEST(TabUndo, TabsClosedSinceStayClosed) {
  const TabStripModel before = Sample();
  TabStripModel now = before;
  ASSERT_TRUE(now.Move(8, 2, 0));
  now.Remove(7);  // Closed later, by another action.
  EXPECT_EQ(Describe(RestoreLayout(before, now, SameId)), "1p 2p 3 [10: 4 5 6] 8");
}

TEST(TabUndo, AlwaysValid) {
  // Every combination of a few actions and an undo keeps the invariants.
  for (int a = 1; a <= 8; ++a) {
    for (int to = 0; to <= 8; ++to) {
      const TabStripModel before = Sample();
      TabStripModel now = before;
      now.Move(a, to, (a + to) % 3 == 0 ? 10 : 0);
      now.SetPinned((a % 8) + 1, a % 2 == 0);
      now.CreateGroup(Group(12), {a, (to % 8) + 1});
      const TabStripModel back = RestoreLayout(before, now, [](int id) { return id + 1000; });
      EXPECT_TRUE(back.Valid()) << a << " " << to;
      EXPECT_EQ(back.count(), now.count());
    }
  }
}

TEST(TabUndo, RemapIds) {
  const TabStripModel m = Sample();
  EXPECT_EQ(Describe(RemapTabId(m, 5, 50)), "1p 2p 3 [10: 4 50 6] 7 8");
  EXPECT_EQ(Describe(RemapTabId(m, 99, 50)), Describe(m));  // Unknown.
  EXPECT_EQ(Describe(RemapTabId(m, 5, 4)), Describe(m));    // Taken.
  EXPECT_EQ(Describe(RemapGroupId(m, 10, 11)), "1p 2p 3 [11: 4 5 6] 7 8");
  EXPECT_EQ(RemapGroupId(m, 10, 11).FindGroup(11)->title, "Work");
}

TEST(TabUndo, StackKeepsTheLast30) {
  UndoStack stack;
  for (int i = 0; i < 40; ++i) {
    UndoEntry e;
    e.kind = UndoKind::kMove;
    e.count = i;
    stack.Push(e);
  }
  EXPECT_EQ(stack.size(), kMaxUndo);
  EXPECT_EQ(stack.top()->count, 39);
  int64_t last_seq = 1 << 30;
  for (int i = 39; i >= 10; --i) {
    std::optional<UndoEntry> e = stack.Pop();
    ASSERT_TRUE(e);
    EXPECT_EQ(e->count, i);  // Last in, first out.
    EXPECT_LT(e->seq, last_seq);
    last_seq = e->seq;
  }
  EXPECT_TRUE(stack.empty());
  EXPECT_FALSE(stack.Pop());
}

TEST(TabUndo, StackRemapsReopenedTabsInOlderEntries) {
  UndoStack stack;
  UndoEntry older;
  older.kind = UndoKind::kMove;
  older.before = Sample();
  stack.Push(older);
  UndoEntry close;
  close.kind = UndoKind::kClose;
  close.before = Sample();
  close.closed.push_back({.id = 5, .url = "https://a.test/"});
  stack.Push(close);
  // Undo the close: tab 5 comes back as 55.
  std::optional<UndoEntry> top = stack.Pop();
  ASSERT_TRUE(top);
  stack.RemapTab(5, 55);
  EXPECT_TRUE(stack.top()->before.Contains(55));
  EXPECT_FALSE(stack.top()->before.Contains(5));
}

TEST(TabUndo, ForgetWindowDropsMovesIntoIt) {
  UndoStack stack;
  UndoEntry move;
  move.kind = UndoKind::kMoveToWindow;
  move.moved_window_id = 7;
  stack.Push(move);
  UndoEntry close;
  close.kind = UndoKind::kClose;
  stack.Push(close);
  stack.ForgetWindow(7);
  ASSERT_EQ(stack.size(), 1u);
  EXPECT_EQ(stack.top()->kind, UndoKind::kClose);
}

TEST(TabUndo, Texts) {
  EXPECT_EQ(UndoToastText(UndoKind::kClose, 1), "Tab closed");
  EXPECT_EQ(UndoToastText(UndoKind::kClose, 3), "Closed 3 tabs");
  EXPECT_EQ(UndoMenuLabel(UndoKind::kClose, 1), "Undo close tab");
  EXPECT_EQ(UndoMenuLabel(UndoKind::kClose, 4), "Undo close 4 tabs");
  EXPECT_EQ(UndoMenuLabel(UndoKind::kCloseGroup, 4), "Undo delete group");
  EXPECT_EQ(UndoToastText(UndoKind::kMoveToWindow, 2), "Moved 2 tabs to new window");
  for (UndoKind k : {UndoKind::kClose, UndoKind::kCloseGroup, UndoKind::kMove, UndoKind::kPin, UndoKind::kUnpin,
                     UndoKind::kGroup, UndoKind::kUngroup, UndoKind::kAddToGroup, UndoKind::kRemoveFromGroup,
                     UndoKind::kMoveToWindow}) {
    EXPECT_FALSE(UndoToastText(k, 2).empty());
    EXPECT_EQ(UndoMenuLabel(k, 2).rfind("Undo ", 0), 0u);
  }
}

TEST(TabUndo, CommandKinds) {
  EXPECT_EQ(UndoKindForCommand("tabs.close"), UndoKind::kClose);
  EXPECT_EQ(UndoKindForCommand("tabs.closeMany"), UndoKind::kClose);
  EXPECT_EQ(UndoKindForCommand("groups.close"), UndoKind::kCloseGroup);
  EXPECT_EQ(UndoKindForCommand("tabs.pin", true), UndoKind::kPin);
  EXPECT_EQ(UndoKindForCommand("tabs.pin", false), UndoKind::kUnpin);
  EXPECT_EQ(UndoKindForCommand("tab.moveUp"), UndoKind::kMove);
  EXPECT_EQ(UndoKindForCommand("groups.moveToNewWindow"), UndoKind::kMoveToWindow);
  EXPECT_FALSE(UndoKindForCommand("tabs.activate"));
  EXPECT_FALSE(UndoKindForCommand("tabs.rename"));
  EXPECT_FALSE(UndoKindForCommand("groups.update"));
  EXPECT_FALSE(UndoKindForCommand("tab.undo"));
}

}  // namespace
}  // namespace veyra::tabs
