// The tabs pack's CEF-free parts. Covers: TAB-011 (several tabs moved together),
// TAB-012 (duplicate keys and which pages are checked), TAB-006 ("Close tabs above"),
// TAB-008 (when a thumbnail is taken), WIN-007 (focus mode widths)

#include <string>
#include <vector>

#include "app/core/tabs/tab_preview.h"
#include "app/core/tabs/tab_strip_model.h"
#include "app/core/window_layout.h"
#include "tests/gtest/include/gtest/gtest.h"

using veyra::tabs::DuplicateKey;
using veyra::tabs::IsDuplicateCheckUrl;
using veyra::tabs::TabGroup;
using veyra::tabs::TabStripModel;

namespace {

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

TabGroup Group(int id) {
  TabGroup g;
  g.id = id;
  g.title = "G";
  return g;
}

}  // namespace

TEST(TabsPlusTest, DuplicateKeyNormalizes) {
  // Fragment, trailing slash, case of scheme and host, default ports.
  EXPECT_EQ(DuplicateKey("https://a.test/x/#top"), "https://a.test/x");
  EXPECT_EQ(DuplicateKey("HTTPS://A.Test:443/x"), "https://a.test/x");
  EXPECT_EQ(DuplicateKey("https://a.test/"), DuplicateKey("https://a.test"));
  EXPECT_EQ(DuplicateKey("http://a.test:80/"), "http://a.test");
  // A non-default port, the path's case and the query stay.
  EXPECT_EQ(DuplicateKey("https://a.test:8443/X?q=1#f"), "https://a.test:8443/X?q=1");
  EXPECT_NE(DuplicateKey("https://a.test/x?q=1"), DuplicateKey("https://a.test/x?q=2"));
  EXPECT_NE(DuplicateKey("http://a.test/"), DuplicateKey("https://a.test/"));
  EXPECT_NE(DuplicateKey("https://a.test:80/"), DuplicateKey("https://a.test/"));
  // A trailing slash before the query.
  EXPECT_EQ(DuplicateKey("https://a.test/x/?q"), "https://a.test/x?q");
  // User info keeps its case; only the host is lowered.
  EXPECT_EQ(DuplicateKey("https://Me@A.TEST/"), "https://Me@a.test");
  // Files and other strings.
  EXPECT_EQ(DuplicateKey("file:///C:/Docs/a.html#x"), "file:///C:/Docs/a.html");
  EXPECT_EQ(DuplicateKey("about:blank#x"), "about:blank");
  EXPECT_EQ(DuplicateKey(""), "");
}

TEST(TabsPlusTest, DuplicateCheckUrls) {
  EXPECT_TRUE(IsDuplicateCheckUrl("https://a.test/"));
  EXPECT_TRUE(IsDuplicateCheckUrl("HTTP://a.test/"));
  EXPECT_TRUE(IsDuplicateCheckUrl("file:///C:/a.html"));
  EXPECT_FALSE(IsDuplicateCheckUrl("veyra://newtab/"));
  EXPECT_FALSE(IsDuplicateCheckUrl("veyra://settings/"));
  EXPECT_FALSE(IsDuplicateCheckUrl("chrome://extensions/"));
  EXPECT_FALSE(IsDuplicateCheckUrl("about:blank"));
  EXPECT_FALSE(IsDuplicateCheckUrl("data:text/html,x"));
  EXPECT_FALSE(IsDuplicateCheckUrl(""));
}

TEST(TabsPlusTest, CloseDuplicatesIgnoresTrailingSlashAndCase) {
  TabStripModel m = Plain(3);
  auto url_of = [](int id) {
    return std::string(id == 1 ? "https://a.test/x/" : id == 2 ? "https://A.test/x#y" : "https://a.test/z");
  };
  EXPECT_EQ(m.Duplicates(2, 0, url_of), (std::vector<int>{1}));
}

TEST(TabsPlusTest, Above) {
  TabStripModel m = Plain(5);
  m.SetPinned(1, true);
  EXPECT_EQ(m.Above(4), (std::vector<int>{2, 3}));  // Pinned 1 is never included.
  EXPECT_TRUE(m.Above(2).empty());
  EXPECT_TRUE(m.Above(99).empty());
}

TEST(TabsPlusTest, MoveManyKeepsOrderAndJoinsTogether) {
  TabStripModel m = Plain(6);
  // 2 and 5 to the front of the list without them: [2 5] 1 3 4 6.
  EXPECT_TRUE(m.MoveMany({5, 2}, 0, 0));
  EXPECT_EQ(Describe(m), "2 5 1 3 4 6");
  // To the end (index past the end and -1).
  EXPECT_TRUE(m.MoveMany({2, 1}, 99, 0));
  EXPECT_EQ(Describe(m), "5 3 4 6 2 1");
  EXPECT_TRUE(m.MoveMany({5, 6}, -1, 0));
  EXPECT_EQ(Describe(m), "3 4 2 1 5 6");
  // Unknown ids are skipped; nothing known: false.
  EXPECT_FALSE(m.MoveMany({42}, 0, 0));
  EXPECT_TRUE(m.Valid());
}

TEST(TabsPlusTest, MoveManyIntoAndOutOfGroups) {
  TabStripModel m = Plain(6);
  ASSERT_TRUE(m.CreateGroup(Group(7), {2, 3}));
  EXPECT_EQ(Describe(m), "1 2g7 3g7 4 5 6");
  // 5 and 6 join group 7 between its tabs (index 2 of "1 2 3 4").
  EXPECT_TRUE(m.MoveMany({5, 6}, 2, 7));
  EXPECT_EQ(Describe(m), "1 2g7 5g7 6g7 3g7 4");
  // Out of the group, never splitting it: an ungrouped move into the middle goes after the group.
  EXPECT_TRUE(m.MoveMany({1, 4}, 2, 0));
  EXPECT_EQ(Describe(m), "2g7 5g7 6g7 3g7 1 4");
  // Every tab of the group moved within it: the group survives.
  EXPECT_TRUE(m.MoveMany({3, 2, 5, 6}, 1, 7));
  EXPECT_EQ(Describe(m), "1 2g7 5g7 6g7 3g7 4");
  EXPECT_TRUE(m.Valid());
}

TEST(TabsPlusTest, MoveManyPinned) {
  TabStripModel m = Plain(5);
  m.SetPinned(1, true);
  m.SetPinned(2, true);
  // Pinned tabs stay in the pinned area (a group is ignored for them).
  m.SetPinned(4, true);
  EXPECT_EQ(Describe(m), "1p 2p 4p 3 5");
  EXPECT_TRUE(m.MoveMany({4, 2}, 0, 9));
  EXPECT_EQ(Describe(m), "2p 4p 1p 3 5");
  EXPECT_TRUE(m.Valid());
}

TEST(TabsPlusTest, ThumbnailCrop) {
  using veyra::tabs::ThumbnailCrop;
  // A tall page area: the top, 16:10.
  auto r = ThumbnailCrop(1600, 2000);
  EXPECT_EQ(r.width, 1600);
  EXPECT_EQ(r.height, 1000);
  // A wide one: the full height, centered.
  r = ThumbnailCrop(3200, 1000);
  EXPECT_EQ(r.width, 1600);
  EXPECT_EQ(r.height, 1000);
  EXPECT_EQ(r.x, 800);
  EXPECT_EQ(r.y, 0);
  // Too small to be worth it.
  EXPECT_EQ(ThumbnailCrop(40, 30).width, 0);
}

TEST(TabsPlusTest, ThumbnailPolicy) {
  using veyra::tabs::ThumbnailWanted;
  veyra::tabs::ThumbnailState s;
  // Never captured: yes, if the page is shown and done loading.
  EXPECT_TRUE(ThumbnailWanted(s, 10000, veyra::tabs::kThumbnailHintMinAgeMs));
  s.loading = true;
  EXPECT_FALSE(ThumbnailWanted(s, 10000, 0));
  s.loading = false;
  s.visible = false;
  EXPECT_FALSE(ThumbnailWanted(s, 10000, 0));
  s.visible = true;
  // A fresh one is kept (hints are throttled), an older one is replaced.
  s.last_ms = 9000;
  EXPECT_FALSE(ThumbnailWanted(s, 10000, veyra::tabs::kThumbnailHintMinAgeMs));
  EXPECT_TRUE(ThumbnailWanted(s, 9000 + veyra::tabs::kThumbnailHintMinAgeMs, veyra::tabs::kThumbnailHintMinAgeMs));
  // Thumbnails off, private-window rules do not matter here (memory only).
  s.enabled = false;
  EXPECT_FALSE(ThumbnailWanted(s, 99999, 0));
}

TEST(TabsPlusTest, FocusModeEdge) {
  // The focus-mode edge is narrower than the rail and wide enough to hit.
  EXPECT_LT(veyra::window::kFocusEdgeWidth, veyra::window::kRailWidth);
  EXPECT_GE(veyra::window::kFocusEdgeWidth, 4);
}
