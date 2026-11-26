// Covers: TAB-001 (reorder, insert positions), TAB-006 (close selections),
// PIN-001 (pinned first, never closed by "close others"), GRP-001, GRP-002,
// GRP-003 (groups contiguous, moves in/out, whole-group moves), GRP-005,
// VT-003

#include "app/core/tabs/tab_strip_model.h"

#include <map>
#include <string>
#include <vector>

#include "tests/gtest/include/gtest/gtest.h"

using veyra::tabs::TabGroup;
using veyra::tabs::TabStripModel;

namespace {

// Ids in list order.
std::vector<int> Order(const TabStripModel& m) {
  std::vector<int> out;
  for (const auto& t : m.tabs()) out.push_back(t.id);
  return out;
}

// "1 2p 3g7": id, p = pinned, g<n> = group n.
std::string Describe(const TabStripModel& m) {
  std::string out;
  for (const auto& t : m.tabs()) {
    if (!out.empty()) out += ' ';
    out += std::to_string(t.id);
    if (t.pinned) out += 'p';
    if (t.group) out += "g" + std::to_string(t.group);
  }
  return out;
}

TabStripModel Plain(int n) {
  TabStripModel m;
  for (int i = 1; i <= n; ++i) m.Insert(i, -1);
  return m;
}

TabGroup Group(int id, const std::string& title = "G",
               const std::string& color = "blue") {
  TabGroup g;
  g.id = id;
  g.title = title;
  g.color = color;
  return g;
}

}  // namespace

TEST(TabStripModelTest, InsertAppendsAndClamps) {
  TabStripModel m;
  EXPECT_EQ(m.Insert(1, -1), 0);
  EXPECT_EQ(m.Insert(2, 99), 1);
  EXPECT_EQ(m.Insert(3, 0), 0);
  EXPECT_EQ(m.Insert(3, 0), -1);  // Duplicate id.
  EXPECT_EQ(Order(m), (std::vector<int>{3, 1, 2}));
  EXPECT_TRUE(m.Valid());
}

TEST(TabStripModelTest, PinnedTabsStayFirst) {
  TabStripModel m = Plain(4);
  EXPECT_TRUE(m.SetPinned(3, true));
  EXPECT_TRUE(m.SetPinned(4, true));
  EXPECT_EQ(Describe(m), "3p 4p 1 2");
  EXPECT_EQ(m.pinned_count(), 2);
  EXPECT_FALSE(m.SetPinned(4, true));  // No change.
  // A new unpinned tab never lands among pinned tabs.
  EXPECT_EQ(m.Insert(5, 0), 2);
  // A new pinned tab never lands after them.
  EXPECT_EQ(m.Insert(6, 99, /*pinned=*/true), 2);
  EXPECT_EQ(Describe(m), "3p 4p 6p 5 1 2");
  // Unpin: first position after the pinned tabs.
  EXPECT_TRUE(m.SetPinned(3, false));
  EXPECT_EQ(Describe(m), "4p 6p 3 5 1 2");
  EXPECT_TRUE(m.Valid());
}

TEST(TabStripModelTest, PinningLeavesGroup) {
  TabStripModel m = Plain(3);
  ASSERT_TRUE(m.CreateGroup(Group(7), {2, 3}));
  EXPECT_TRUE(m.SetPinned(3, true));
  EXPECT_EQ(Describe(m), "3p 1 2g7");
  EXPECT_TRUE(m.SetPinned(2, true));
  EXPECT_EQ(Describe(m), "3p 2p 1");
  EXPECT_EQ(m.FindGroup(7), nullptr);  // Emptied group is deleted.
  EXPECT_TRUE(m.Valid());
}

TEST(TabStripModelTest, MoveWithinPinnedAndUnpinnedAreas) {
  TabStripModel m = Plain(5);
  m.SetPinned(1, true);
  m.SetPinned(2, true);
  // Pinned tabs cannot leave the pinned area by moving.
  EXPECT_TRUE(m.Move(1, 4, 0));
  EXPECT_EQ(Describe(m), "2p 1p 3 4 5");
  // Unpinned tabs cannot enter it.
  EXPECT_TRUE(m.Move(5, 0, 0));
  EXPECT_EQ(Describe(m), "2p 1p 5 3 4");
  EXPECT_TRUE(m.Move(5, 99, 0));
  EXPECT_EQ(Describe(m), "2p 1p 3 4 5");
  EXPECT_FALSE(m.Move(5, 4, 0));  // Already there.
  EXPECT_FALSE(m.Move(42, 0, 0));
  EXPECT_TRUE(m.Valid());
}

TEST(TabStripModelTest, CreateGroupMakesTabsContiguousAtFirst) {
  TabStripModel m = Plain(5);
  ASSERT_TRUE(m.CreateGroup(Group(7, "Work", "red"), {4, 2}));
  EXPECT_EQ(Describe(m), "1 2g7 4g7 3 5");
  const TabGroup* g = m.FindGroup(7);
  ASSERT_NE(g, nullptr);
  EXPECT_EQ(g->title, "Work");
  EXPECT_EQ(g->color, "red");
  EXPECT_FALSE(m.CreateGroup(Group(7), {1}));    // Id in use.
  EXPECT_FALSE(m.CreateGroup(Group(8), {}));     // No tabs.
  EXPECT_FALSE(m.CreateGroup(Group(8), {1, 99}));  // Unknown tab.
  EXPECT_FALSE(m.CreateGroup(Group(0), {1}));    // Invalid id.
  EXPECT_TRUE(m.Valid());
}

TEST(TabStripModelTest, CreateGroupUnpinsAndTakesTabsFromOtherGroups) {
  TabStripModel m = Plain(5);
  m.SetPinned(5, true);
  ASSERT_TRUE(m.CreateGroup(Group(7), {2, 3}));
  ASSERT_TRUE(m.CreateGroup(Group(8), {5, 3}));
  EXPECT_EQ(Describe(m), "5g8 3g8 1 2g7 4");
  EXPECT_EQ(m.pinned_count(), 0);
  EXPECT_TRUE(m.Valid());
}

TEST(TabStripModelTest, CreateGroupNeverSplitsAnotherGroup) {
  TabStripModel m = Plain(5);
  ASSERT_TRUE(m.CreateGroup(Group(7), {2, 3, 4}));
  // Tab 3 leaves group 7; the new group cannot sit between 2 and 4.
  ASSERT_TRUE(m.CreateGroup(Group(8), {3}));
  EXPECT_EQ(Describe(m), "1 2g7 4g7 3g8 5");
  EXPECT_TRUE(m.Valid());
}

TEST(TabStripModelTest, InsertRespectsGroups) {
  TabStripModel m = Plain(4);
  ASSERT_TRUE(m.CreateGroup(Group(7), {2, 3}));
  // Ungrouped insert between two group tabs goes after the group.
  EXPECT_EQ(m.Insert(5, 2), 3);
  EXPECT_EQ(Describe(m), "1 2g7 3g7 5 4");
  // Grouped insert lands inside or next to the group.
  EXPECT_EQ(m.Insert(6, 99, false, 7), 3);
  EXPECT_EQ(m.Insert(8, 0, false, 7), 1);
  EXPECT_EQ(Describe(m), "1 8g7 2g7 3g7 6g7 5 4");
  // Unknown group: plain tab.
  EXPECT_EQ(m.Insert(9, -1, false, 99), 7);
  EXPECT_EQ(m.Find(9)->group, 0);
  EXPECT_TRUE(m.Valid());
}

TEST(TabStripModelTest, IndexBelow) {
  TabStripModel m = Plain(4);
  m.SetPinned(4, true);
  ASSERT_TRUE(m.CreateGroup(Group(7), {2, 3}));
  int group = -1;
  EXPECT_EQ(m.IndexBelow(2, &group), 3);
  EXPECT_EQ(group, 7);
  EXPECT_EQ(m.IndexBelow(4, &group), 1);  // Pinned: first after the pinned.
  EXPECT_EQ(group, 0);
  EXPECT_EQ(m.IndexBelow(99, &group), -1);
}

TEST(TabStripModelTest, DragIntoAndOutOfGroup) {
  TabStripModel m = Plain(5);
  ASSERT_TRUE(m.CreateGroup(Group(7), {2, 3}));
  // Into the group between 2 and 3.
  EXPECT_TRUE(m.Move(5, 2, 7));
  EXPECT_EQ(Describe(m), "1 2g7 5g7 3g7 4");
  // Out of the group, to the end.
  EXPECT_TRUE(m.Move(2, 99, 0));
  EXPECT_EQ(Describe(m), "1 5g7 3g7 4 2");
  // Asking for a position inside the group without the group: after it.
  EXPECT_TRUE(m.Move(1, 1, 0));
  EXPECT_EQ(Describe(m), "5g7 3g7 1 4 2");
  // Group position clamps to the group's range (+1).
  EXPECT_TRUE(m.Move(2, 0, 7));
  EXPECT_EQ(Describe(m), "2g7 5g7 3g7 1 4");
  // Moving the last tab out deletes the group.
  EXPECT_TRUE(m.Move(2, 99, 0));
  EXPECT_TRUE(m.Move(5, 99, 0));
  EXPECT_TRUE(m.Move(3, 99, 0));
  EXPECT_EQ(m.FindGroup(7), nullptr);
  EXPECT_TRUE(m.Valid());
}

TEST(TabStripModelTest, AddToAndRemoveFromGroup) {
  TabStripModel m = Plain(6);
  ASSERT_TRUE(m.CreateGroup(Group(7), {2, 3, 4}));
  m.SetPinned(6, true);
  EXPECT_TRUE(m.AddToGroup(7, {6, 1}));
  EXPECT_EQ(Describe(m), "2g7 3g7 4g7 6g7 1g7 5");
  EXPECT_FALSE(m.AddToGroup(99, {5}));
  // Removed tabs go right after the group, keeping their order.
  EXPECT_TRUE(m.RemoveFromGroup({3, 2}));
  EXPECT_EQ(Describe(m), "4g7 6g7 1g7 2 3 5");
  EXPECT_FALSE(m.RemoveFromGroup({5}));
  EXPECT_TRUE(m.Valid());
}

TEST(TabStripModelTest, UngroupKeepsPositions) {
  TabStripModel m = Plain(4);
  ASSERT_TRUE(m.CreateGroup(Group(7), {3, 2}));
  EXPECT_TRUE(m.Ungroup(7));
  EXPECT_EQ(Describe(m), "1 2 3 4");
  EXPECT_EQ(m.FindGroup(7), nullptr);
  EXPECT_FALSE(m.Ungroup(7));
}

TEST(TabStripModelTest, UpdateGroupValidates) {
  TabStripModel m = Plain(2);
  ASSERT_TRUE(m.CreateGroup(Group(7), {1}));
  EXPECT_TRUE(m.UpdateGroup(7, std::string("  Read\nlater  "), std::nullopt, true));
  EXPECT_EQ(m.FindGroup(7)->title, "Readlater");
  EXPECT_TRUE(m.FindGroup(7)->collapsed);
  EXPECT_TRUE(m.IsHidden(1));
  EXPECT_FALSE(m.IsHidden(2));
  EXPECT_FALSE(m.UpdateGroup(7, std::nullopt, std::string("mauve"), std::nullopt));
  EXPECT_EQ(m.FindGroup(7)->color, "blue");  // Unchanged.
  EXPECT_TRUE(m.UpdateGroup(7, std::nullopt, std::string("orange"), false));
  EXPECT_EQ(m.FindGroup(7)->color, "orange");
  EXPECT_TRUE(m.UpdateGroup(7, std::nullopt, std::string("#7c5cff"), std::nullopt));
  EXPECT_EQ(m.FindGroup(7)->color, "#7c5cff");  // A custom color.
  EXPECT_FALSE(m.UpdateGroup(8, std::nullopt, std::nullopt, true));
}

TEST(TabStripModelTest, GroupColorsAndTitles) {
  EXPECT_GE(veyra::tabs::kGroupColors.size(), 9u);
  for (auto c : veyra::tabs::kGroupColors) EXPECT_TRUE(veyra::tabs::IsValidGroupColor(c));
  EXPECT_FALSE(veyra::tabs::IsValidGroupColor(""));
  EXPECT_FALSE(veyra::tabs::IsValidGroupColor("Blue"));
  // Custom colors: "#rrggbb", lowercase hex only.
  EXPECT_TRUE(veyra::tabs::IsValidGroupColor("#3a7bd5"));
  EXPECT_TRUE(veyra::tabs::IsCustomGroupColor("#000000"));
  EXPECT_FALSE(veyra::tabs::IsCustomGroupColor("blue"));
  EXPECT_FALSE(veyra::tabs::IsValidGroupColor("#3A7BD5"));
  EXPECT_FALSE(veyra::tabs::IsValidGroupColor("#3a7bd"));
  EXPECT_FALSE(veyra::tabs::IsValidGroupColor("#3a7bd5ff"));
  EXPECT_FALSE(veyra::tabs::IsValidGroupColor("#3a7bzz"));
  EXPECT_FALSE(veyra::tabs::IsValidGroupColor("3a7bd5"));
  EXPECT_EQ(veyra::tabs::SanitizeGroupTitle("   "), "");
  const std::string long_title(200, 'x');
  EXPECT_EQ(veyra::tabs::SanitizeGroupTitle(long_title).size(), veyra::tabs::kMaxGroupTitleBytes);
  // Never cuts a UTF-8 sequence ("é" is two bytes).
  std::string accents;
  for (int i = 0; i < 100; ++i) accents += "\xC3\xA9";
  const std::string cut = veyra::tabs::SanitizeGroupTitle(accents);
  EXPECT_LE(cut.size(), veyra::tabs::kMaxGroupTitleBytes);
  EXPECT_EQ(cut.size() % 2, 0u);
}

TEST(TabStripModelTest, MoveGroupAsBlock) {
  TabStripModel m = Plain(6);
  m.SetPinned(6, true);
  ASSERT_TRUE(m.CreateGroup(Group(7), {2, 3}));
  // List without the group: 6p 1 4 5. To the end:
  EXPECT_TRUE(m.MoveGroup(7, 99));
  EXPECT_EQ(Describe(m), "6p 1 4 5 2g7 3g7");
  // Never before pinned tabs.
  EXPECT_TRUE(m.MoveGroup(7, 0));
  EXPECT_EQ(Describe(m), "6p 2g7 3g7 1 4 5");
  // Into the middle of another group snaps to its nearest edge.
  ASSERT_TRUE(m.CreateGroup(Group(8), {1, 4, 5}));
  // Without group 7: 6p 1g8 4g8 5g8. Index 3 is between 4 and 5: closer to the end.
  EXPECT_TRUE(m.MoveGroup(7, 3));
  EXPECT_EQ(Describe(m), "6p 1g8 4g8 5g8 2g7 3g7");
  // Index 2 is between 1 and 4: closer to the start.
  EXPECT_TRUE(m.MoveGroup(7, 2));
  EXPECT_EQ(Describe(m), "6p 2g7 3g7 1g8 4g8 5g8");
  EXPECT_FALSE(m.MoveGroup(99, 0));
  EXPECT_TRUE(m.Valid());
}

TEST(TabStripModelTest, MoveByKeyboardSemantics) {
  TabStripModel m = Plain(5);
  ASSERT_TRUE(m.CreateGroup(Group(7), {2, 3}));
  // 1 2g7 3g7 4 5: tab 1 moving right joins the group at its start.
  EXPECT_TRUE(m.MoveBy(1, +1));
  EXPECT_EQ(Describe(m), "1g7 2g7 3g7 4 5");
  EXPECT_TRUE(m.MoveBy(1, +1));
  EXPECT_TRUE(m.MoveBy(1, +1));
  EXPECT_EQ(Describe(m), "2g7 3g7 1g7 4 5");
  // At the end of the group it leaves it first, staying in place.
  EXPECT_TRUE(m.MoveBy(1, +1));
  EXPECT_EQ(Describe(m), "2g7 3g7 1 4 5");
  EXPECT_TRUE(m.MoveBy(1, +1));
  EXPECT_EQ(Describe(m), "2g7 3g7 4 1 5");
  // Leaving at the start puts it before the group.
  EXPECT_TRUE(m.MoveBy(2, -1));
  EXPECT_EQ(Describe(m), "2 3g7 4 1 5");
  // A collapsed group is jumped over.
  m.UpdateGroup(7, std::nullopt, std::nullopt, true);
  EXPECT_TRUE(m.MoveBy(2, +1));
  EXPECT_EQ(Describe(m), "3g7 2 4 1 5");
  EXPECT_TRUE(m.MoveBy(2, -1));
  EXPECT_EQ(Describe(m), "2 3g7 4 1 5");
  EXPECT_FALSE(m.MoveBy(2, -1));  // Already first.
  EXPECT_FALSE(m.MoveBy(5, +1));  // Already last.
  // The only tab of a group leaving it stays put.
  EXPECT_TRUE(m.MoveBy(3, -1));
  EXPECT_EQ(Describe(m), "2 3 4 1 5");
  EXPECT_EQ(m.FindGroup(7), nullptr);
  // Pinned tabs move within the pinned area only.
  m.SetPinned(5, true);
  m.SetPinned(4, true);
  EXPECT_EQ(Describe(m), "5p 4p 2 3 1");
  EXPECT_FALSE(m.MoveBy(4, +1));
  EXPECT_TRUE(m.MoveBy(4, -1));
  EXPECT_EQ(Describe(m), "4p 5p 2 3 1");
  EXPECT_FALSE(m.MoveBy(2, -1));
  EXPECT_FALSE(m.MoveBy(2, 2));  // Only single steps.
  EXPECT_TRUE(m.Valid());
}

TEST(TabStripModelTest, CloseOthersKeepsPinned) {
  TabStripModel m = Plain(5);
  m.SetPinned(1, true);
  m.SetPinned(2, true);
  ASSERT_TRUE(m.CreateGroup(Group(7), {4}));
  EXPECT_EQ(m.OthersOf(3), (std::vector<int>{4, 5}));
  // Also when called on a pinned tab: other pinned tabs stay.
  EXPECT_EQ(m.OthersOf(1), (std::vector<int>{3, 4, 5}));
  EXPECT_TRUE(m.OthersOf(99).empty());
}

TEST(TabStripModelTest, CloseBelow) {
  TabStripModel m = Plain(5);
  m.SetPinned(1, true);
  EXPECT_EQ(m.Below(3), (std::vector<int>{4, 5}));
  EXPECT_EQ(m.Below(1), (std::vector<int>{2, 3, 4, 5}));
  EXPECT_TRUE(m.Below(5).empty());
}

TEST(TabStripModelTest, CloseDuplicates) {
  TabStripModel m = Plain(7);
  m.SetPinned(6, true);
  std::map<int, std::string> urls = {
      {1, "https://a.test/"},   {2, "https://b.test/"},
      {3, "https://a.test/#x"},  // Same page as 1 (fragment ignored).
      {4, "https://b.test/"},   {5, "https://a.test/"},
      {6, "https://b.test/"},   // Pinned: kept and never closed.
      {7, ""}};
  auto url_of = [&](int id) { return urls[id]; };
  // Keep 5 for a.test (the reference tab), the pinned 6 for b.test.
  EXPECT_EQ(m.Duplicates(5, 0, url_of), (std::vector<int>{1, 2, 3, 4}));
  // Active tab wins when the reference tab has another URL.
  EXPECT_EQ(m.Duplicates(2, 3, url_of), (std::vector<int>{1, 4, 5}));
}

// Closing the last tab closes the window (TAB-001): which closes leave none.
TEST(TabStripModelTest, LeavesNoTab) {
  TabStripModel m = Plain(3);
  EXPECT_FALSE(m.LeavesNoTab({}));
  EXPECT_FALSE(m.LeavesNoTab({1, 2}));
  EXPECT_TRUE(m.LeavesNoTab({1, 2, 3}));
  EXPECT_TRUE(m.LeavesNoTab({3, 2, 1, 99}));  // Order and unknown ids do not matter.
  EXPECT_FALSE(m.LeavesNoTab({99}));
  EXPECT_TRUE(m.ClosingClosesWindow({1, 2, 3}));
  EXPECT_FALSE(m.ClosingClosesWindow({1, 2}));
  // Every tab of a group that is the whole window ("Delete group").
  ASSERT_TRUE(m.CreateGroup(Group(7), {1, 2, 3}));
  EXPECT_TRUE(m.LeavesNoTab(m.GroupTabs(7)));
  ASSERT_TRUE(m.Ungroup(7));
  // A single tab: closing it closes the window.
  TabStripModel one = Plain(1);
  EXPECT_TRUE(one.LeavesNoTab({1}));
  EXPECT_TRUE(one.ClosingClosesWindow({1}));
  EXPECT_FALSE(TabStripModel().LeavesNoTab({1}));
  EXPECT_FALSE(TabStripModel().ClosingClosesWindow({1}));
}

// The last unpinned tab closing closes the window when only pinned tabs
// would remain (they outlive it in the session, PIN-002).
TEST(TabStripModelTest, LeavesOnlyPinned) {
  TabStripModel m = Plain(4);
  m.SetPinned(1, true);
  m.SetPinned(2, true);  // 1p 2p 3 4
  EXPECT_FALSE(m.ClosingClosesWindow({3}));      // 4 stays.
  EXPECT_TRUE(m.ClosingClosesWindow({3, 4}));    // Only pinned tabs would remain.
  EXPECT_FALSE(m.LeavesNoTab({3, 4}));
  EXPECT_TRUE(m.LeavesOnlyPinned({4, 3, 99}));
  EXPECT_FALSE(m.ClosingClosesWindow({1}));      // A pinned tab, unpinned tabs exist.
  EXPECT_FALSE(m.ClosingClosesWindow({1, 3}));   // 4 stays.
  // "Close other tabs" on a pinned tab closes every unpinned tab.
  EXPECT_TRUE(m.ClosingClosesWindow(m.OthersOf(1)));
  // ... but not on an unpinned one (it stays).
  EXPECT_FALSE(m.ClosingClosesWindow(m.OthersOf(3)));
  // Every unpinned tab of a group ("Delete group" when the rest is pinned).
  ASSERT_TRUE(m.CreateGroup(Group(7), {3, 4}));
  EXPECT_TRUE(m.ClosingClosesWindow(m.GroupTabs(7)));
  // A window of pinned tabs only: one of them closing does not close it, the
  // last one does.
  TabStripModel pins = Plain(2);
  pins.SetPinned(1, true);
  pins.SetPinned(2, true);
  EXPECT_FALSE(pins.ClosingClosesWindow({1}));
  EXPECT_TRUE(pins.ClosingClosesWindow({1, 2}));
}

TEST(TabStripModelTest, NearestOutsideGroupSkipsHidden) {
  TabStripModel m = Plain(5);
  ASSERT_TRUE(m.CreateGroup(Group(7), {2, 3}));
  ASSERT_TRUE(m.CreateGroup(Group(8), {4}));
  m.UpdateGroup(8, std::nullopt, std::nullopt, true);
  EXPECT_EQ(m.NearestOutsideGroup(7), 5);  // 4 is hidden.
  TabStripModel only = Plain(2);
  ASSERT_TRUE(only.CreateGroup(Group(7), {1, 2}));
  EXPECT_EQ(only.NearestOutsideGroup(7), 0);
}

TEST(TabStripModelTest, OrderedGroupsAndRestore) {
  TabStripModel m;
  ASSERT_TRUE(m.AddGroup(Group(9, "B", "green")));
  ASSERT_TRUE(m.AddGroup(Group(8, "A", "pink")));
  EXPECT_FALSE(m.AddGroup(Group(8)));
  m.Insert(1, -1, false, 8);
  m.Insert(2, -1, false, 9);
  m.Insert(3, -1, true);
  EXPECT_EQ(Describe(m), "3p 1g8 2g9");
  const auto groups = m.OrderedGroups();
  ASSERT_EQ(groups.size(), 2u);
  EXPECT_EQ(groups[0].id, 8);
  EXPECT_EQ(groups[1].title, "B");
  EXPECT_TRUE(m.Valid());
  EXPECT_TRUE(m.Remove(1));
  EXPECT_EQ(m.FindGroup(8), nullptr);
  EXPECT_FALSE(m.Remove(1));
}

// Random operations never break the invariants.
TEST(TabStripModelTest, RandomOperationsKeepInvariants) {
  TabStripModel m;
  unsigned seed = 12345;
  auto rnd = [&](int n) {
    seed = seed * 1103515245u + 12345u;
    return static_cast<int>((seed >> 16) % static_cast<unsigned>(n));
  };
  int next_id = 1, next_group = 100;
  for (int step = 0; step < 3000; ++step) {
    const int n = m.count();
    const int id = n ? m.tabs()[static_cast<size_t>(rnd(n))].id : 0;
    switch (rnd(10)) {
      case 0: m.Insert(next_id++, rnd(n + 2) - 1, rnd(4) == 0, rnd(2) ? 100 + rnd(8) : 0); break;
      case 1: if (n > 2) m.Remove(id); break;
      case 2: m.Move(id, rnd(n + 1), rnd(2) ? 100 + rnd(8) : 0); break;
      case 3: m.MoveBy(id, rnd(2) ? 1 : -1); break;
      case 4: m.SetPinned(id, rnd(2) == 0); break;
      case 5: if (n) m.CreateGroup(Group(next_group++), {id, m.tabs()[static_cast<size_t>(rnd(n))].id}); break;
      case 6: m.AddToGroup(100 + rnd(next_group - 99), {id}); break;
      case 7: m.RemoveFromGroup({id}); break;
      case 8: m.MoveGroup(100 + rnd(next_group - 99), rnd(n + 1)); break;
      case 9: m.UpdateGroup(100 + rnd(next_group - 99), std::nullopt, std::nullopt, rnd(2) == 0); break;
    }
    ASSERT_TRUE(m.Valid()) << "step " << step << ": " << Describe(m);
  }
}

// TAB-014: custom tab names.
TEST(TabStripModelTest, SanitizeTabName) {
  using veyra::tabs::SanitizeTabName;
  EXPECT_EQ(SanitizeTabName("  Music  "), "Music");
  EXPECT_EQ(SanitizeTabName(""), "");
  EXPECT_EQ(SanitizeTabName(" \t\n "), "");
  // One line: newlines and tabs become spaces, other controls go.
  EXPECT_EQ(SanitizeTabName("a\nb\tc\x01"
                            "d\x7f"),
            "a b cd");
  // At most kMaxTabNameChars code points, counted after trimming.
  const std::string long_name(150, 'x');
  EXPECT_EQ(SanitizeTabName(long_name).size(), veyra::tabs::kMaxTabNameChars);
  EXPECT_EQ(SanitizeTabName("   " + long_name).size(), veyra::tabs::kMaxTabNameChars);
  // Never cuts a UTF-8 sequence ("\xC3\xA9" is one code point, two bytes).
  std::string accents;
  for (int i = 0; i < 120; ++i) accents += "\xC3\xA9";
  EXPECT_EQ(SanitizeTabName(accents).size(), 2 * veyra::tabs::kMaxTabNameChars);
  // A cut that ends in a space is trimmed again.
  EXPECT_EQ(SanitizeTabName(std::string(99, 'y') + "  z"), std::string(99, 'y'));
  EXPECT_EQ(veyra::tabs::TabDisplayTitle("", "Page"), "Page");
  EXPECT_EQ(veyra::tabs::TabDisplayTitle("Name", "Page"), "Name");
}
