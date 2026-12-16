// Covers: WS-001 (split view: pane and divider geometry, the drop zones of a
// tab dragged over the page, the link preview card, and the pair invariants
// kept across strip changes and the session).

#include <memory>
#include <string>
#include <vector>

#include "app/core/tabs/split_pairs.h"
#include "app/core/tabs/tab_strip_model.h"
#include "app/core/window_layout.h"
#include "app/features/session/core/session_model.h"
#include "app/features/session/core/session_store.h"
#include "app/features/session/core/session_types.h"
#include "app/services/db/database.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace w = veyra::window;
using veyra::tabs::SplitPair;
using veyra::tabs::SplitPairs;
using veyra::tabs::TabGroup;
using veyra::tabs::TabStripModel;

namespace {

TabStripModel Strip(std::initializer_list<int> ids) {
  TabStripModel strip;
  for (int id : ids) strip.Insert(id, -1);
  return strip;
}

std::vector<int> Order(const TabStripModel& strip) {
  std::vector<int> out;
  for (const auto& e : strip.tabs()) out.push_back(e.id);
  return out;
}

}  // namespace

// ------------------------------------------------------------- geometry

TEST(SplitLayout, HalvesWithGapAndRings) {
  const w::Rect area{0, 0, 1208, 800};
  const w::SplitGeometry g = w::LayoutSplit(area, 500, false, 1.0f);
  EXPECT_EQ(g.divider.width, w::kSplitGapDip);
  EXPECT_EQ(g.first_slot.width + g.divider.width + g.second_slot.width, area.width);
  EXPECT_EQ(g.first_slot.width, 600);
  EXPECT_EQ(g.second_slot.x, 608);
  EXPECT_EQ(g.second_slot.right(), area.right());
  // The page sits inside its ring.
  EXPECT_EQ(g.first, (w::Rect{2, 2, 596, 796}));
  EXPECT_EQ(g.second, (w::Rect{610, 2, 596, 796}));
}

TEST(SplitLayout, ScalesToPixels) {
  const w::Rect area{10, 20, 2416, 1600};
  const w::SplitGeometry g = w::LayoutSplit(area, 500, false, 2.0f);
  EXPECT_EQ(g.divider.width, 16);
  EXPECT_EQ(g.first.x, 14);  // 2 DIP ring at 200 %.
  EXPECT_EQ(g.first_slot.width + g.divider.width + g.second_slot.width, area.width);
}

TEST(SplitLayout, VerticalSplitsHeight) {
  const w::Rect area{0, 0, 1000, 808};
  const w::SplitGeometry g = w::LayoutSplit(area, 300, true, 1.0f);
  EXPECT_EQ(g.first_slot.height, 240);
  EXPECT_EQ(g.divider, (w::Rect{0, 240, 1000, 8}));
  EXPECT_EQ(g.second_slot, (w::Rect{0, 248, 1000, 560}));
}

TEST(SplitLayout, RatioKeepsMinimumPaneWidth) {
  // 1208 px: room 1200, a pane needs 320 + 2 * 2 = 324 -> 270..730 permille.
  EXPECT_EQ(w::ClampSplitRatio(50, 1208, false, 1.0f), 270);
  EXPECT_EQ(w::ClampSplitRatio(990, 1208, false, 1.0f), 730);
  EXPECT_EQ(w::ClampSplitRatio(600, 1208, false, 1.0f), 600);
  // Wide areas stop at 10 % / 90 %.
  EXPECT_EQ(w::ClampSplitRatio(0, 8000, false, 1.0f), w::kSplitRatioMin);
  EXPECT_EQ(w::ClampSplitRatio(1000, 8000, false, 1.0f), w::kSplitRatioMax);
  // Too small for two minimum panes: halves.
  EXPECT_EQ(w::ClampSplitRatio(200, 600, false, 1.0f), 500);
  EXPECT_EQ(w::ClampSplitRatio(200, 0, false, 1.0f), 500);
  // Top / bottom uses the lower minimum height.
  EXPECT_EQ(w::ClampSplitRatio(50, 808, true, 1.0f), 255);
}

TEST(SplitLayout, PanesNeverNarrowerThanMinimumWhenThereIsRoom) {
  for (int width = 660; width <= 3000; width += 37) {
    for (int ratio : {0, 100, 333, 500, 777, 1000}) {
      const w::SplitGeometry g = w::LayoutSplit(w::Rect{0, 0, width, 700}, ratio, false, 1.0f);
      EXPECT_GE(g.first.width, w::kSplitMinPaneDip) << width << " " << ratio;
      EXPECT_GE(g.second.width, w::kSplitMinPaneDip) << width << " " << ratio;
      EXPECT_EQ(g.second_slot.right(), width);
    }
  }
}

TEST(SplitLayout, DividerDragMapsBackToRatio) {
  const w::Rect area{100, 0, 1208, 800};
  // The divider's middle at the pointer (relative to the area): 600 + 4 is the default.
  EXPECT_EQ(w::SplitRatioAt(604, area, false, 1.0f), 500);
  EXPECT_EQ(w::SplitRatioAt(484, area, false, 1.0f), 400);
  // Clamped like any ratio; positions outside the area too.
  EXPECT_EQ(w::SplitRatioAt(-50, area, false, 1.0f), 270);
  EXPECT_EQ(w::SplitRatioAt(5000, area, false, 1.0f), 730);
  // Round trip: the divider lands where it was dragged (within a pixel).
  for (int pos = 400; pos <= 800; pos += 13) {
    const int ratio = w::SplitRatioAt(pos, area, false, 1.0f);
    const w::SplitGeometry g = w::LayoutSplit(area, ratio, false, 1.0f);
    EXPECT_NEAR(g.divider.x - area.x + g.divider.width / 2, pos, 1) << pos;
  }
}

TEST(SplitLayout, DropZonesAreTheOuterParts) {
  const w::Rect area{264, 32, 1000, 700};
  EXPECT_EQ(w::SplitDropZoneAt(270, 300, area), w::SplitZone::kLeft);
  EXPECT_EQ(w::SplitDropZoneAt(264 + 349, 300, area), w::SplitZone::kLeft);
  EXPECT_EQ(w::SplitDropZoneAt(264 + 350, 300, area), w::SplitZone::kNone);
  EXPECT_EQ(w::SplitDropZoneAt(264 + 500, 300, area), w::SplitZone::kNone);
  EXPECT_EQ(w::SplitDropZoneAt(264 + 650, 300, area), w::SplitZone::kRight);
  EXPECT_EQ(w::SplitDropZoneAt(1263, 300, area), w::SplitZone::kRight);
  // Outside the page area (over the sidebar, the title strip): nothing.
  EXPECT_EQ(w::SplitDropZoneAt(100, 300, area), w::SplitZone::kNone);
  EXPECT_EQ(w::SplitDropZoneAt(900, 10, area), w::SplitZone::kNone);
  EXPECT_EQ(w::SplitDropZoneAt(1264, 300, area), w::SplitZone::kNone);
}

TEST(PreviewLayout, ThreeQuartersCentered) {
  const w::PreviewGeometry g = w::LayoutPreview(1200, 800);
  EXPECT_EQ(g.card.width, 900);
  EXPECT_EQ(g.card.height, 688);
  EXPECT_EQ(g.card.x, 150);
  EXPECT_EQ(g.card.y, 56);
  EXPECT_EQ(g.page.y, g.card.y + w::kPreviewHeaderDip);
  EXPECT_EQ(g.page.x, g.card.x + 1);
  EXPECT_EQ(g.page.right(), g.card.right() - 1);
  EXPECT_EQ(g.page.bottom(), g.card.bottom() - 1);
}

TEST(PreviewLayout, SmallAreasKeepTheMargin) {
  const w::PreviewGeometry g = w::LayoutPreview(400, 300);
  EXPECT_EQ(g.card.width, 400 - 2 * w::kPreviewMarginDip);
  EXPECT_EQ(g.card.height, 300 - 2 * w::kPreviewMarginDip);
  EXPECT_EQ(g.card.x, w::kPreviewMarginDip);
  const w::PreviewGeometry tiny = w::LayoutPreview(10, 10);
  EXPECT_EQ(tiny.card.width, 0);
  EXPECT_GE(tiny.page.width, 0);
  EXPECT_GE(tiny.page.height, 0);
}

// ---------------------------------------------------------------- pairs

TEST(SplitPairs, AddFindRemove) {
  SplitPairs pairs;
  EXPECT_FALSE(pairs.Add(1, 1));
  EXPECT_FALSE(pairs.Add(0, 2));
  EXPECT_TRUE(pairs.Add(1, 2, 400, true));
  ASSERT_NE(pairs.Find(2), nullptr);
  EXPECT_EQ(*pairs.Find(1), (SplitPair{1, 2, 400, true}));
  EXPECT_EQ(pairs.PartnerOf(1), 2);
  EXPECT_EQ(pairs.PartnerOf(2), 1);
  EXPECT_EQ(pairs.PartnerOf(3), 0);
  // A tab joins one pair at a time: the old pair ends.
  EXPECT_TRUE(pairs.Add(3, 2));
  EXPECT_EQ(pairs.PartnerOf(1), 0);
  EXPECT_EQ(pairs.PartnerOf(2), 3);
  EXPECT_EQ(pairs.pairs().size(), 1u);
  EXPECT_TRUE(pairs.Remove(3));
  EXPECT_FALSE(pairs.Remove(3));
  EXPECT_TRUE(pairs.empty());
}

TEST(SplitPairs, SwapKeepsPaneSizes) {
  SplitPairs pairs;
  pairs.Add(1, 2, 300);
  EXPECT_TRUE(pairs.Swap(2));
  EXPECT_EQ(*pairs.Find(1), (SplitPair{2, 1, 700, false}));
  EXPECT_TRUE(pairs.SetRatio(1, 450));
  EXPECT_FALSE(pairs.SetRatio(1, 450));
  EXPECT_TRUE(pairs.SetVertical(2, true));
  EXPECT_FALSE(pairs.SetVertical(2, true));
  EXPECT_FALSE(pairs.Swap(9));
}

TEST(SplitPairs, NormalizePutsSecondBelowFirst) {
  TabStripModel strip = Strip({1, 2, 3, 4});
  SplitPairs pairs;
  pairs.Add(1, 4);
  EXPECT_TRUE(pairs.Normalize(strip, 0));
  EXPECT_EQ(Order(strip), (std::vector<int>{1, 4, 2, 3}));
  EXPECT_FALSE(pairs.Normalize(strip, 0));  // Stable.
  // The pair's first tab dragged to the end: the second follows below it.
  strip.Move(1, 3, 0);
  EXPECT_TRUE(pairs.Normalize(strip, 1));
  EXPECT_EQ(Order(strip), (std::vector<int>{2, 3, 1, 4}));
  // The second tab dragged to the top: the first follows, above it.
  strip.Move(4, 0, 0);
  EXPECT_TRUE(pairs.Normalize(strip, 4));
  EXPECT_EQ(Order(strip), (std::vector<int>{1, 4, 2, 3}));
  EXPECT_EQ(pairs.Find(1)->first, 1);
}

TEST(SplitPairs, DraggingOneRowAboveTheOtherSwapsPanes) {
  TabStripModel strip = Strip({1, 2, 3});
  SplitPairs pairs;
  pairs.Add(1, 2, 300);
  strip.Move(2, 0, 0);  // 2, 1, 3
  EXPECT_TRUE(pairs.Normalize(strip, 2));
  EXPECT_EQ(Order(strip), (std::vector<int>{2, 1, 3}));
  EXPECT_EQ(*pairs.Find(1), (SplitPair{2, 1, 700, false}));
}

TEST(SplitPairs, GroupsMoveTogether) {
  TabStripModel strip = Strip({1, 2, 3, 4});
  TabGroup g;
  g.id = 7;
  ASSERT_TRUE(strip.CreateGroup(g, {1, 2}));
  SplitPairs pairs;
  pairs.Add(1, 2);
  EXPECT_FALSE(pairs.Normalize(strip, 0));
  // The second tab leaves the group (dragged out below it): it goes back.
  strip.Move(2, 3, 0);
  EXPECT_TRUE(pairs.Normalize(strip, 0));
  EXPECT_EQ(Order(strip)[0], 1);
  EXPECT_EQ(Order(strip)[1], 2);
  EXPECT_EQ(strip.Find(2)->group, 7);
}

TEST(SplitPairs, PinnedOrClosedTabsEndThePair) {
  TabStripModel strip = Strip({1, 2, 3, 4});
  SplitPairs pairs;
  pairs.Add(1, 2);
  pairs.Add(3, 4);
  strip.SetPinned(2, true);
  strip.Remove(4);
  std::vector<int> ended;
  EXPECT_TRUE(pairs.Normalize(strip, 0, &ended));
  EXPECT_TRUE(pairs.empty());
  EXPECT_EQ(ended, (std::vector<int>{1, 2, 3, 4}));
}

TEST(SplitPairs, NormalizeKeepsEveryInvariantAcrossRandomMoves) {
  TabStripModel strip = Strip({1, 2, 3, 4, 5, 6, 7, 8});
  SplitPairs pairs;
  pairs.Add(2, 5);
  pairs.Add(7, 1);
  pairs.Add(3, 8);
  pairs.Normalize(strip, 0);
  unsigned seed = 12345;
  for (int step = 0; step < 400; ++step) {
    seed = seed * 1103515245u + 12345u;
    const int id = 1 + static_cast<int>((seed >> 8) % 8);
    const int to = static_cast<int>((seed >> 16) % 8);
    strip.Move(id, to, 0);
    pairs.Normalize(strip, id);
    for (const SplitPair& p : pairs.pairs()) {
      ASSERT_EQ(strip.IndexOf(p.second), strip.IndexOf(p.first) + 1) << "step " << step;
    }
    // Each tab is in one pair at most.
    std::vector<int> seen;
    for (const SplitPair& p : pairs.pairs()) {
      for (int t : {p.first, p.second}) {
        ASSERT_EQ(std::count(seen.begin(), seen.end(), t), 0);
        seen.push_back(t);
      }
    }
  }
  EXPECT_EQ(pairs.pairs().size(), 3u);  // Moves alone never end a pair.
}

TEST(SplitPairs, SessionRoundTrip) {
  TabStripModel strip = Strip({10, 11, 12, 13, 14});
  SplitPairs pairs;
  pairs.Add(13, 14, 620, true);
  pairs.Add(10, 11, 350);
  pairs.Normalize(strip, 0);
  EXPECT_EQ(pairs.SavedNumber(strip, 10), 1);
  EXPECT_EQ(pairs.SavedNumber(strip, 11), 1);
  EXPECT_EQ(pairs.SavedNumber(strip, 12), 0);
  EXPECT_EQ(pairs.SavedNumber(strip, 13), 2);
  // What the session saves per tab, read back with new tab ids.
  std::vector<SplitPairs::SavedTab> saved;
  int new_id = 100;
  for (const auto& e : strip.tabs()) {
    const SplitPair* p = pairs.Find(e.id);
    saved.push_back({new_id++, pairs.SavedNumber(strip, e.id), p ? p->ratio : 500, p && p->vertical});
  }
  SplitPairs restored;
  restored.Restore(saved);
  ASSERT_EQ(restored.pairs().size(), 2u);
  EXPECT_EQ(*restored.Find(100), (SplitPair{100, 101, 350, false}));
  EXPECT_EQ(*restored.Find(104), (SplitPair{103, 104, 620, true}));
  EXPECT_EQ(restored.PartnerOf(102), 0);
}

// WS-002 spaces: a pair whose tabs both wait in another space's strip stays (the kept test), a pair split across
// two spaces ends, and pair numbers count across every strip of the window (unique per window).
TEST(SplitPairs, PairsInOtherSpacesWait) {
  TabStripModel shown = Strip({1, 2, 3});
  TabStripModel parked = Strip({10, 11, 12});
  SplitPairs pairs;
  pairs.Add(1, 2, 400);
  pairs.Add(10, 11, 600);
  pairs.Add(3, 12, 500);  // Split across the two spaces.
  auto kept = [&](const SplitPair& p) { return parked.Find(p.first) && parked.Find(p.second); };
  std::vector<int> ended;
  pairs.Normalize(shown, 0, &ended, kept);
  ASSERT_EQ(pairs.pairs().size(), 2u);
  EXPECT_EQ(pairs.PartnerOf(10), 11);
  EXPECT_EQ(pairs.PartnerOf(3), 0);
  EXPECT_EQ(ended.size(), 2u);
  const std::vector<const TabStripModel*> strips{&shown, &parked};
  EXPECT_EQ(pairs.SavedNumber(strips, 1), 1);
  EXPECT_EQ(pairs.SavedNumber(strips, 11), 2);
  // Without the other strip the parked pair has no number; each strip alone would number both pairs 1.
  EXPECT_EQ(pairs.SavedNumber(shown, 10), 0);
  EXPECT_EQ(pairs.SavedNumber(parked, 10), 1);
}

TEST(SplitPairs, RestoreIgnoresBrokenNumbers) {
  SplitPairs pairs;
  pairs.Restore({{1, 1, 500, false}, {2, 2, 500, false}, {3, 2, 500, false}, {4, 2, 500, false},
                 {5, 0, 500, false}, {6, 3, 400, false}, {7, 3, 600, true}});
  ASSERT_EQ(pairs.pairs().size(), 1u);
  EXPECT_EQ(*pairs.Find(6), (SplitPair{6, 7, 400, false}));
}

// -------------------------------------------------------------- session

namespace {

std::unique_ptr<veyra::db::Database> OpenSessionDb() {
  std::string error;
  auto db = veyra::db::Database::Open(":memory:", &error);
  EXPECT_TRUE(db) << error;
  EXPECT_TRUE(db->Migrate(veyra::session::SessionStore::Migrations(), &error)) << error;
  return db;
}

}  // namespace

// Schema v13: the pair number, ratio and orientation of each tab survive a
// save and a load; tabs outside a pair stay outside.
TEST(SplitSession, SnapshotRoundTrip) {
  using veyra::session::SavedTab;
  using veyra::session::SavedWindow;
  using veyra::session::SessionData;
  auto db = OpenSessionDb();
  EXPECT_GE(db->SchemaVersion(), 13);
  veyra::session::SessionStore store(*db);
  const int64_t run = store.BeginRun(1, nullptr);
  SessionData s;
  SavedWindow win;
  for (int i = 0; i < 5; ++i) win.tabs.push_back({"https://t" + std::to_string(i) + ".test/", "T"});
  win.tabs[1].split = 1;
  win.tabs[1].split_ratio = 350;
  win.tabs[2].split = 1;
  win.tabs[2].split_ratio = 350;
  win.tabs[3].split = 2;
  win.tabs[3].split_ratio = 600;
  win.tabs[3].split_vertical = true;
  win.tabs[4].split = 2;
  win.tabs[4].split_ratio = 600;
  win.tabs[4].split_vertical = true;
  s.windows.push_back(win);
  ASSERT_TRUE(store.Save(run, s, {}, 10));
  const int64_t next = store.BeginRun(20, nullptr);
  auto loaded = store.LoadLatestSnapshot(next);
  ASSERT_TRUE(loaded);
  const auto& tabs = loaded->data.windows.at(0).tabs;
  ASSERT_EQ(tabs.size(), 5u);
  EXPECT_EQ(tabs[0].split, 0);
  EXPECT_EQ(tabs[1].split, 1);
  EXPECT_EQ(tabs[2].split, 1);
  EXPECT_EQ(tabs[2].split_ratio, 350);
  EXPECT_FALSE(tabs[2].split_vertical);
  EXPECT_EQ(tabs[3].split, 2);
  EXPECT_EQ(tabs[4].split_ratio, 600);
  EXPECT_TRUE(tabs[4].split_vertical);
}

// The session model keeps the pair fields from the window's strip changes
// and never saves a pinned tab in a pair.
TEST(SplitSession, ModelCarriesPairs) {
  using veyra::session::SessionModel;
  using veyra::session::TabState;
  SessionModel model;
  std::vector<TabState> strip;
  for (int i = 1; i <= 3; ++i) {
    TabState t;
    t.window_id = 1;
    t.tab_id = i;
    t.index = i - 1;
    t.url = "https://t" + std::to_string(i) + ".test/";
    t.title = "T";
    model.TabCreated(t);
    strip.push_back(t);
  }
  strip[0].split = 1;
  strip[0].split_ratio = 420;
  strip[1].split = 1;
  strip[1].split_ratio = 420;
  strip[2].split = 2;  // Broken data: pinned tabs are never in a pair.
  strip[2].pinned = true;
  model.StripChanged(1, strip, {});
  const auto snap = model.Snapshot();
  ASSERT_EQ(snap.windows.size(), 1u);
  const auto& tabs = snap.windows[0].tabs;
  ASSERT_EQ(tabs.size(), 3u);
  // The pinned tab sorts first.
  int paired = 0;
  for (const auto& t : tabs) {
    if (t.pinned) {
      EXPECT_EQ(t.split, 0);
    } else {
      EXPECT_EQ(t.split, 1);
      EXPECT_EQ(t.split_ratio, 420);
      ++paired;
    }
  }
  EXPECT_EQ(paired, 2);
}

namespace {

// Space ids (spaces::IsValidSpaceId: 32 lower-case hex digits).
const std::string kWorkSpace = "0123456789abcdef0123456789abcdef";
const std::string kHomeSpace = "fedcba9876543210fedcba9876543210";

// A session with one window: |space| for every tab, tabs 1 and 2 a pair (ratio 380, top / bottom).
veyra::session::SessionData PairedSession(const std::string& space) {
  veyra::session::SessionData s;
  veyra::session::SavedWindow win;
  for (const char* u : {"https://a.test/", "https://b.test/", "https://c.test/"}) {
    veyra::session::SavedTab t;
    t.url = u;
    t.title = u;
    t.space = space;
    t.last_used_ms = 1234;
    win.tabs.push_back(t);
  }
  for (size_t i : {1u, 2u}) {
    win.tabs[i].split = 1;
    win.tabs[i].split_ratio = 380;
    win.tabs[i].split_vertical = true;
  }
  s.windows.push_back(win);
  return s;
}

void ExpectPaired(const veyra::session::StoredSession& loaded, const std::string& space) {
  ASSERT_EQ(loaded.data.windows.size(), 1u);
  const auto& tabs = loaded.data.windows[0].tabs;
  ASSERT_EQ(tabs.size(), 3u);
  for (const auto& t : tabs) {
    EXPECT_EQ(t.space, space);  // Spaces (v12).
    EXPECT_EQ(t.last_used_ms, 1234);
  }
  EXPECT_EQ(tabs[0].split, 0);  // Split view (v13).
  EXPECT_EQ(tabs[1].split, 1);
  EXPECT_EQ(tabs[2].split, 1);
  EXPECT_EQ(tabs[2].split_ratio, 380);
  EXPECT_TRUE(tabs[2].split_vertical);
}

}  // namespace

// A v11 profile (0.3.x) goes through the Spaces step (v12) and then the split view step (v13): its old tabs come
// back in the first space and in no pair, and a new save keeps both the spaces and the split data.
TEST(SplitSession, MigratesV11ThroughSpacesThenSplit) {
  std::string error;
  auto db = veyra::db::Database::Open(":memory:", &error);
  ASSERT_TRUE(db) << error;
  const auto& all = veyra::session::SessionStore::Migrations();
  std::vector<veyra::db::Migration> v11;
  for (const auto& m : all) {
    if (m.version <= 11) v11.push_back(m);
  }
  ASSERT_TRUE(db->Migrate(v11, &error)) << error;
  ASSERT_EQ(db->SchemaVersion(), 11);
  ASSERT_TRUE(db->Execute(
      "INSERT INTO runs(id, started_at, clean_exit) VALUES (1, 100, 1);"
      "INSERT INTO snapshots(id, run_id, saved_at) VALUES (1, 1, 150);"
      "INSERT INTO snapshot_windows(snapshot_id, position, active_index) VALUES (1, 0, 0);"
      "INSERT INTO snapshot_tabs(snapshot_id, window_position, position, url, title) "
      "VALUES (1, 0, 0, 'https://old.test/', 'Old');",
      &error))
      << error;
  ASSERT_TRUE(db->Migrate(all, &error)) << error;
  EXPECT_EQ(db->SchemaVersion(), 13);
  veyra::session::SessionStore store(*db);
  {
    auto old = store.LoadLatestSnapshot(store.BeginRun(200, nullptr));
    ASSERT_TRUE(old);
    ASSERT_EQ(old->data.windows.at(0).tabs.size(), 1u);
    EXPECT_EQ(old->data.windows[0].tabs[0].url, "https://old.test/");
    EXPECT_EQ(old->data.windows[0].tabs[0].space, "");
    EXPECT_EQ(old->data.windows[0].tabs[0].split, 0);
    EXPECT_EQ(old->data.windows[0].tabs[0].split_ratio, 500);
  }
  ASSERT_TRUE(store.Save(store.BeginRun(300, nullptr), PairedSession(kWorkSpace), {}, 310));
  auto loaded = store.LoadLatestSnapshot(store.BeginRun(400, nullptr));
  ASSERT_TRUE(loaded);
  ExpectPaired(*loaded, kWorkSpace);
}

// A v12 profile (a Spaces build without split view) gets the split view step; its spaces stay.
TEST(SplitSession, MigratesV12ToV13) {
  std::string error;
  auto db = veyra::db::Database::Open(":memory:", &error);
  ASSERT_TRUE(db) << error;
  const auto& all = veyra::session::SessionStore::Migrations();
  std::vector<veyra::db::Migration> v12;
  for (const auto& m : all) {
    if (m.version <= 12) v12.push_back(m);
  }
  ASSERT_TRUE(db->Migrate(v12, &error)) << error;
  ASSERT_EQ(db->SchemaVersion(), 12);
  {
    // Saved by the v12 build: spaces, no pairs (its tabs have none).
    veyra::session::SessionStore store(*db);
    veyra::session::SessionData s = PairedSession(kHomeSpace);
    for (auto& t : s.windows[0].tabs) t.split = 0;
    ASSERT_TRUE(store.Save(store.BeginRun(100, nullptr), s, {}, 110));
  }
  ASSERT_TRUE(db->Migrate(all, &error)) << error;
  EXPECT_EQ(db->SchemaVersion(), 13);
  veyra::session::SessionStore store(*db);
  {
    auto old = store.LoadLatestSnapshot(store.BeginRun(200, nullptr));
    ASSERT_TRUE(old);
    ASSERT_EQ(old->data.windows.at(0).tabs.size(), 3u);
    for (const auto& t : old->data.windows[0].tabs) {
      EXPECT_EQ(t.space, kHomeSpace);
      EXPECT_EQ(t.split, 0);
      EXPECT_EQ(t.split_ratio, 500);
    }
  }
  ASSERT_TRUE(store.Save(store.BeginRun(300, nullptr), PairedSession(kHomeSpace), {}, 310));
  auto loaded = store.LoadLatestSnapshot(store.BeginRun(400, nullptr));
  ASSERT_TRUE(loaded);
  ExpectPaired(*loaded, kHomeSpace);
}
