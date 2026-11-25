// Covers: WIN-002 (caption hit testing), WIN-003 (maximize button is the Snap
// Layouts anchor), WIN-004 (placement parsing, cascade, off-screen
// correction), VT-002 (tab panel width rules), OSW-001 (theme colors)

#include "app/core/window_layout.h"

#include "tests/gtest/include/gtest/gtest.h"

using veyra::window::CascadeBounds;
using veyra::window::DefaultBounds;
using veyra::window::DragRegion;
using veyra::window::FitOnScreen;
using veyra::window::FrameGeometry;
using veyra::window::FrameHit;
using veyra::window::HitTestFrame;
using veyra::window::Intersect;
using veyra::window::ParseHexColor;
using veyra::window::ParsePlacement;
using veyra::window::Placement;
using veyra::window::Rect;
using veyra::window::SerializePlacement;
using veyra::window::ShowState;
using veyra::window::TopResizeHit;

namespace {

// A 1200 x 800 window at (100, 50): sidebar 264 wide, strip 32 high over the
// page with three 46 px caption buttons at the right.
FrameGeometry Geometry() {
  FrameGeometry g;
  g.client = {100, 50, 1200, 800};
  g.sidebar = {100, 50, 264, 800};
  g.strip = {364, 50, 936, 32};
  g.close = {1254, 50, 46, 32};
  g.maximize = {1208, 50, 46, 32};
  g.minimize = {1162, 50, 46, 32};
  // The nav row's spacer (drag) with a button region carved out of it.
  g.sidebar_regions = {{{100, 0, 120, 36}, true}, {{150, 0, 30, 36}, false}};
  return g;
}

TEST(WindowLayoutTest, CaptionButtonsWinOverTheStrip) {
  const FrameGeometry g = Geometry();
  EXPECT_EQ(HitTestFrame(g, 1277, 66), FrameHit::kClose);
  EXPECT_EQ(HitTestFrame(g, 1231, 66), FrameHit::kMaximize);
  EXPECT_EQ(HitTestFrame(g, 1185, 66), FrameHit::kMinimize);
  EXPECT_EQ(HitTestFrame(g, 1299, 50), FrameHit::kClose);  // Top-right pixel.
  EXPECT_EQ(HitTestFrame(g, 700, 60), FrameHit::kCaption);
  EXPECT_EQ(HitTestFrame(g, 700, 82), FrameHit::kClient);  // Below the strip: page.
  EXPECT_TRUE(veyra::window::IsCaptionButton(FrameHit::kMaximize));
  EXPECT_FALSE(veyra::window::IsCaptionButton(FrameHit::kCaption));
}

TEST(WindowLayoutTest, SidebarDragRegionsAreRelativeAndOrdered) {
  const FrameGeometry g = Geometry();
  EXPECT_EQ(HitTestFrame(g, 100 + 110, 50 + 10), FrameHit::kCaption);
  // The later no-drag region wins where they overlap.
  EXPECT_EQ(HitTestFrame(g, 100 + 160, 50 + 10), FrameHit::kClient);
  EXPECT_EQ(HitTestFrame(g, 100 + 230, 50 + 10), FrameHit::kClient);
  EXPECT_EQ(HitTestFrame(g, 100 + 110, 50 + 40), FrameHit::kClient);
  EXPECT_TRUE(veyra::window::InDragRegions({{{0, 0, 10, 10}, true}}, 5, 5));
  EXPECT_FALSE(veyra::window::InDragRegions({}, 5, 5));
}

TEST(WindowLayoutTest, OutsideTheClientAreaIsNowhere) {
  const FrameGeometry g = Geometry();
  EXPECT_EQ(HitTestFrame(g, 99, 60), FrameHit::kNowhere);
  EXPECT_EQ(HitTestFrame(g, 1300, 60), FrameHit::kNowhere);
}

TEST(WindowLayoutTest, NoButtonsWherePlatformDrawsThem) {
  FrameGeometry g = Geometry();
  g.close = g.maximize = g.minimize = Rect{};  // macOS: traffic lights.
  EXPECT_EQ(HitTestFrame(g, 1277, 66), FrameHit::kCaption);
}

TEST(WindowLayoutTest, TopResizeBand) {
  EXPECT_EQ(TopResizeHit(500, 0, 1200, 8, 16, false), FrameHit::kTop);
  EXPECT_EQ(TopResizeHit(500, 7, 1200, 8, 16, false), FrameHit::kTop);
  EXPECT_EQ(TopResizeHit(500, 8, 1200, 8, 16, false), FrameHit::kClient);
  EXPECT_EQ(TopResizeHit(3, 2, 1200, 8, 16, false), FrameHit::kTopLeft);
  EXPECT_EQ(TopResizeHit(1195, 2, 1200, 8, 16, false), FrameHit::kTopRight);
  // Maximized or full screen windows cannot be resized from the edge.
  EXPECT_EQ(TopResizeHit(500, 0, 1200, 8, 16, true), FrameHit::kClient);
  EXPECT_EQ(TopResizeHit(-1, 0, 1200, 8, 16, false), FrameHit::kClient);
}

TEST(WindowLayoutTest, SidebarWidthRules) {
  EXPECT_TRUE(veyra::window::IsValidSidebarWidth(200));
  EXPECT_TRUE(veyra::window::IsValidSidebarWidth(480));
  EXPECT_FALSE(veyra::window::IsValidSidebarWidth(199));
  EXPECT_FALSE(veyra::window::IsValidSidebarWidth(481));
  EXPECT_EQ(veyra::window::ClampSidebarWidth(10), 200);
  EXPECT_EQ(veyra::window::ClampSidebarWidth(1'000'000'000'000), 480);
  EXPECT_EQ(veyra::window::ClampSidebarWidth(300), 300);
  EXPECT_LT(veyra::window::kRailWidth, veyra::window::kSidebarMinWidth);
}

TEST(WindowLayoutTest, MacTitleDoubleClickFollowsTheSystemSetting) {
  using veyra::window::ParseTitleDoubleClick;
  using veyra::window::TitleDoubleClick;
  EXPECT_EQ(ParseTitleDoubleClick("Maximize", false), TitleDoubleClick::kZoom);
  EXPECT_EQ(ParseTitleDoubleClick("Fill", false), TitleDoubleClick::kZoom);
  EXPECT_EQ(ParseTitleDoubleClick("Minimize", false), TitleDoubleClick::kMinimize);
  EXPECT_EQ(ParseTitleDoubleClick("None", false), TitleDoubleClick::kNone);
  // Unset: the older boolean decides; unknown values zoom like AppKit.
  EXPECT_EQ(ParseTitleDoubleClick("", false), TitleDoubleClick::kZoom);
  EXPECT_EQ(ParseTitleDoubleClick("", true), TitleDoubleClick::kMinimize);
  EXPECT_EQ(ParseTitleDoubleClick("Maximize", true), TitleDoubleClick::kZoom);
  EXPECT_EQ(ParseTitleDoubleClick("Something new", false), TitleDoubleClick::kZoom);
  EXPECT_EQ(ParseTitleDoubleClick("minimize", false), TitleDoubleClick::kZoom);  // Exact values only.
}

TEST(WindowLayoutTest, RoomForOsWindowButtons) {
  using veyra::window::kRailWidth;
  using veyra::window::SidebarButtonsInset;
  using veyra::window::StripLeadForButtons;
  // macOS traffic lights (72 DIP); none on Windows (0).
  EXPECT_EQ(SidebarButtonsInset(72, false), 72);
  EXPECT_EQ(SidebarButtonsInset(72, true), 0);  // Hidden in full screen.
  EXPECT_EQ(SidebarButtonsInset(0, false), 0);
  EXPECT_EQ(SidebarButtonsInset(-5, false), 0);
  // The strip only makes room next to the narrow rail.
  EXPECT_EQ(StripLeadForButtons(72, kRailWidth, false), 72 - kRailWidth);
  EXPECT_EQ(StripLeadForButtons(72, 264, false), 0);
  EXPECT_EQ(StripLeadForButtons(72, kRailWidth, true), 0);
  EXPECT_EQ(StripLeadForButtons(0, kRailWidth, false), 0);
  EXPECT_EQ(StripLeadForButtons(72, 0, false), 72);  // Sidebar hidden (Ctrl+Shift+E).
}

TEST(WindowLayoutTest, PlacementRoundTrip) {
  const Placement p{{-1910, 12, 1400, 900}, ShowState::kMaximized};
  EXPECT_EQ(SerializePlacement(p), "-1910,12,1400,900,1");
  const auto back = ParsePlacement(SerializePlacement(p));
  ASSERT_TRUE(back);
  EXPECT_EQ(*back, p);
}

TEST(WindowLayoutTest, PlacementParsingRejectsJunk) {
  for (const char* bad : {"", "1,2,3,4", "1,2,3,4,5", "1,2,0,4,0", "1,2,3,-4,0", "a,b,c,d,e",
                          "1,2,3,4,0,", " 1,2,3,4,0", "1,2,3,4,0x", "1,2,999999999,4,0",
                          "99999999999,2,3,4,0", "1;2;3;4;0"}) {
    EXPECT_FALSE(ParsePlacement(bad)) << bad;
  }
  EXPECT_TRUE(ParsePlacement("0,0,800,600,2"));
}

TEST(WindowLayoutTest, DefaultBoundsAreCentered) {
  EXPECT_EQ(DefaultBounds({0, 0, 1920, 1040}), (Rect{300, 90, 1320, 860}));
  // Small screens: 20 px margins.
  EXPECT_EQ(DefaultBounds({0, 0, 1280, 680}), (Rect{20, 20, 1240, 640}));
}

TEST(WindowLayoutTest, CascadeMovesDownRightThenWraps) {
  const Rect wa{0, 0, 1920, 1040};
  EXPECT_EQ(CascadeBounds({100, 100, 1000, 700}, wa), (Rect{132, 132, 1000, 700}));
  // Would leave the work area: back to its top-left corner.
  EXPECT_EQ(CascadeBounds({900, 330, 1000, 700}, wa), (Rect{16, 16, 1000, 700}));
}

TEST(WindowLayoutTest, VisibleBoundsStayAsTheyAre) {
  const std::vector<Rect> areas = {{0, 0, 1920, 1040}};
  const Rect inside{100, 100, 1000, 700};
  EXPECT_EQ(FitOnScreen(inside, areas), inside);
  // Partly (less than half) off the right edge: kept (users park windows).
  const Rect parked{1200, 100, 1000, 700};
  EXPECT_EQ(FitOnScreen(parked, areas), parked);
}

TEST(WindowLayoutTest, OffScreenWindowComesBack) {
  const std::vector<Rect> areas = {{0, 0, 1920, 1040}};
  // On a monitor that no longer exists (far right): fully onto the primary.
  const Rect gone{4000, 200, 1000, 700};
  const Rect fixed = FitOnScreen(gone, areas);
  EXPECT_EQ(Intersect(fixed, areas[0]), fixed);
  EXPECT_EQ(fixed.width, 1000);
  EXPECT_EQ(fixed.height, 700);
  // Title strip above the screen: moved down to the work area's top.
  EXPECT_EQ(FitOnScreen({100, -300, 1000, 700}, areas).y, 0);
  // Below the bottom edge: the strip stays reachable.
  EXPECT_LE(FitOnScreen({100, 1030, 1000, 700}, areas).y, 1040 - 32);
  // Only a sliver visible on the left: at least kMinVisible stays on screen.
  const Rect left = FitOnScreen({-990, 100, 1000, 700}, areas);
  EXPECT_GE(Intersect(left, areas[0]).width, veyra::window::kMinVisible);
}

TEST(WindowLayoutTest, OffScreenPicksTheNearestMonitor) {
  // Primary at the origin, a second monitor to the left (negative x).
  const std::vector<Rect> areas = {{0, 0, 1920, 1040}, {-2560, -200, 2560, 1400}};
  const Rect fixed = FitOnScreen({-6000, 100, 800, 600}, areas);
  EXPECT_EQ(Intersect(fixed, areas[1]), fixed);
  // Overlapping the second monitor most: stays there.
  const Rect on_second{-1500, 0, 1000, 700};
  EXPECT_EQ(FitOnScreen(on_second, areas), on_second);
}

TEST(WindowLayoutTest, SizeIsClampedToWorkAreaAndMinimum) {
  const std::vector<Rect> areas = {{0, 0, 1366, 728}};
  const Rect huge = FitOnScreen({0, 0, 3000, 2000}, areas);
  EXPECT_EQ(huge.width, 1366);
  EXPECT_EQ(huge.height, 728);
  const Rect tiny = FitOnScreen({10, 10, 50, 40}, areas);
  EXPECT_EQ(tiny.width, veyra::window::kMinWindowWidth);
  EXPECT_EQ(tiny.height, veyra::window::kMinWindowHeight);
}

TEST(WindowLayoutTest, HexColors) {
  EXPECT_EQ(ParseHexColor("#13121a"), 0xFF13121Au);
  EXPECT_EQ(ParseHexColor("#F7F7FA"), 0xFFF7F7FAu);
  for (const char* bad : {"", "13121a", "#13121", "#13121aa", "#zz121a", "rgb(1,2,3)"}) {
    EXPECT_FALSE(ParseHexColor(bad)) << bad;
  }
  EXPECT_EQ(veyra::window::WithAlpha(0xFF112233u, 0x40), 0x40112233u);
}

TEST(WindowLayoutTest, CaptionGlyphSizes) {
  EXPECT_EQ(veyra::window::CaptionGlyphPixels(1.0f), 10);
  EXPECT_EQ(veyra::window::CaptionGlyphPixels(1.25f), 13);  // 12.5 rounds up.
  EXPECT_EQ(veyra::window::CaptionGlyphPixels(1.5f), 15);
  EXPECT_EQ(veyra::window::CaptionGlyphStroke(1.0f), 1);
  EXPECT_EQ(veyra::window::CaptionGlyphStroke(1.75f), 1);
  EXPECT_EQ(veyra::window::CaptionGlyphStroke(2.0f), 2);
}

TEST(WindowLayoutTest, CaptionGlyphPixelsArePremultipliedAndShaped) {
  using veyra::window::CaptionGlyph;
  using veyra::window::DrawCaptionGlyph;
  const uint32_t white = 0xFFFFFFFFu;
  // Minimize: one full row in the middle, nothing else.
  const auto min = DrawCaptionGlyph(CaptionGlyph::kMinimize, 10, 1, white);
  ASSERT_EQ(min.size(), 100u);
  for (int y = 0; y < 10; ++y) {
    for (int x = 0; x < 10; ++x) EXPECT_EQ(min[y * 10 + x], y == 5 ? white : 0u) << x << "," << y;
  }
  // Maximize: the outline is opaque, the inside empty.
  const auto max = DrawCaptionGlyph(CaptionGlyph::kMaximize, 10, 1, white);
  EXPECT_EQ(max[0], white);
  EXPECT_EQ(max[9 * 10 + 9], white);
  EXPECT_EQ(max[5 * 10 + 5], 0u);
  // Restore: two windows; the back one shows only above / right of the front.
  const auto restore = DrawCaptionGlyph(CaptionGlyph::kRestore, 10, 1, white);
  EXPECT_EQ(restore[9 * 10 + 0], white);  // Front window's bottom-left corner.
  EXPECT_EQ(restore[0 * 10 + 9], white);  // Back window's top-right corner.
  EXPECT_EQ(restore[0 * 10 + 0], 0u);     // Top-left stays empty.
  // Close: symmetric diagonals, the center covered, edges' middles empty.
  const auto close = DrawCaptionGlyph(CaptionGlyph::kClose, 10, 1, white);
  EXPECT_GT(close[4 * 10 + 4] >> 24, 0u);
  EXPECT_EQ(close[0 * 10 + 5], 0u);
  for (int y = 0; y < 10; ++y) {
    for (int x = 0; x < 10; ++x) EXPECT_EQ(close[y * 10 + x], close[y * 10 + (9 - x)]);
  }
  // Premultiplied: a half-transparent color keeps rgb <= alpha.
  const auto half = DrawCaptionGlyph(CaptionGlyph::kMaximize, 10, 1, 0x80FF0000u);
  EXPECT_EQ(half[0], 0x80800000u);
}

}  // namespace
