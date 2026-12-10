// Covers: UI-060 (Quick Wheel: angle -> wedge math with the dead zone and cancel radius, hysteresis, clamping the
// ring on screen, the hold gesture's state machine: click, hold, right-drag, drag-selection)

#include <cmath>

#include "app/features/wheel/core/wheel_gesture.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::wheel {
namespace {

constexpr double kPi = 3.14159265358979323846;

TEST(WheelGeometry, Directions) {
  EXPECT_NEAR(DirectionDegrees(0, -10), 0, 1e-9);
  EXPECT_NEAR(DirectionDegrees(10, 0), 90, 1e-9);
  EXPECT_NEAR(DirectionDegrees(0, 10), 180, 1e-9);
  EXPECT_NEAR(DirectionDegrees(-10, 0), 270, 1e-9);
  EXPECT_NEAR(DirectionDegrees(-10, -10), 315, 1e-9);
  EXPECT_NEAR(WedgeCenterDegrees(2, 8), 90, 1e-9);
  EXPECT_NEAR(WedgeCenterDegrees(1, 6), 60, 1e-9);
}

TEST(WheelGeometry, EightWedgesFollowTheCompass) {
  const double dz = 20, cancel = 500;
  EXPECT_EQ(WedgeAt(0, -100, 8, dz, cancel), 0);     // up
  EXPECT_EQ(WedgeAt(70, -70, 8, dz, cancel), 1);     // up-right
  EXPECT_EQ(WedgeAt(100, 0, 8, dz, cancel), 2);      // right
  EXPECT_EQ(WedgeAt(70, 70, 8, dz, cancel), 3);
  EXPECT_EQ(WedgeAt(0, 100, 8, dz, cancel), 4);      // down
  EXPECT_EQ(WedgeAt(-70, 70, 8, dz, cancel), 5);
  EXPECT_EQ(WedgeAt(-100, 0, 8, dz, cancel), 6);     // left
  EXPECT_EQ(WedgeAt(-70, -70, 8, dz, cancel), 7);
  // Just either side of the boundary between wedge 0 and 1 (22.5 degrees).
  EXPECT_EQ(WedgeAt(std::sin(22.0 * kPi / 180) * 100, -std::cos(22.0 * kPi / 180) * 100, 8, dz, cancel), 0);
  EXPECT_EQ(WedgeAt(std::sin(23.0 * kPi / 180) * 100, -std::cos(23.0 * kPi / 180) * 100, 8, dz, cancel), 1);
  // Just left of the top belongs to wedge 0 too (it is centred on the top).
  EXPECT_EQ(WedgeAt(-5, -100, 8, dz, cancel), 0);
}

TEST(WheelGeometry, OtherCounts) {
  EXPECT_EQ(WedgeAt(0, -100, 6, 20, 0), 0);
  EXPECT_EQ(WedgeAt(100, -10, 6, 20, 0), 1);   // 84 degrees: wedge 1 covers 30..90
  EXPECT_EQ(WedgeAt(100, 10, 6, 20, 0), 2);    // 96 degrees
  EXPECT_EQ(WedgeAt(0, 100, 3, 20, 0), 2);     // 180: wedge 2 covers 180..300
  EXPECT_EQ(WedgeAt(1, 100, 2, 20, 0), 1);
  EXPECT_EQ(WedgeAt(0, -100, 1, 20, 0), 0);
  EXPECT_EQ(WedgeAt(0, -100, 0, 20, 0), -1);
  EXPECT_EQ(WedgeAt(0, -100, 9, 20, 0), -1);
}

TEST(WheelGeometry, DeadZoneAndCancel) {
  EXPECT_EQ(WedgeAt(0, 0, 8, 20, 400), -1);
  EXPECT_EQ(WedgeAt(10, -10, 8, 20, 400), -1);
  EXPECT_EQ(WedgeAt(0, -21, 8, 20, 400), 0);
  EXPECT_EQ(WedgeAt(0, -399, 8, 20, 400), 0);   // a flick past the ring still picks
  EXPECT_EQ(WedgeAt(0, -401, 8, 20, 400), -1);  // far away cancels
  EXPECT_EQ(WedgeAt(NAN, 0, 8, 20, 400), -1);
}

TEST(WheelGeometry, Metrics) {
  const Metrics a = MetricsFor(false);
  const Metrics b = MetricsFor(true);
  EXPECT_GT(a.outer_radius, b.outer_radius);
  EXPECT_GT(a.outer_radius, a.inner_radius);
  EXPECT_GE(a.inner_radius, a.dead_zone);
  EXPECT_GE(a.surface, 2 * (a.outer_radius + a.margin));
  EXPECT_LT(a.surface, 2 * (a.outer_radius + a.margin) + 2);
}

TEST(WheelGeometry, ClampCenter) {
  double x = 10, y = 10;
  ClampCenter(&x, &y, 100, 0, 0, 1000, 800);
  EXPECT_EQ(x, 100);
  EXPECT_EQ(y, 100);
  x = 995, y = 795;
  ClampCenter(&x, &y, 100, 0, 0, 1000, 800);
  EXPECT_EQ(x, 900);
  EXPECT_EQ(y, 700);
  x = 500, y = 400;
  ClampCenter(&x, &y, 100, 0, 0, 1000, 800);
  EXPECT_EQ(x, 500);
  EXPECT_EQ(y, 400);
  // Smaller than the ring: centred.
  x = 3, y = 3;
  ClampCenter(&x, &y, 100, 50, 60, 150, 100);
  EXPECT_EQ(x, 125);
  EXPECT_EQ(y, 110);
  // A display left of the primary one (negative coordinates).
  x = -1900, y = 5;
  ClampCenter(&x, &y, 100, -1920, 0, 1920, 1080);
  EXPECT_EQ(x, -1820);
  EXPECT_EQ(y, 100);
}

TEST(WheelSelector, HysteresisKeepsTheCurrentWedge) {
  Selector s(8, 20, 400, 6);
  EXPECT_EQ(s.Update(0, -100), 0);
  // 25 degrees: past the 22.5 boundary, within the 6 degree hysteresis: still 0.
  EXPECT_EQ(s.Update(std::sin(25.0 * kPi / 180) * 100, -std::cos(25.0 * kPi / 180) * 100), 0);
  // 30 degrees: beyond it.
  EXPECT_EQ(s.Update(std::sin(30.0 * kPi / 180) * 100, -std::cos(30.0 * kPi / 180) * 100), 1);
  // Coming back to 20 degrees keeps 1 (within 6 of its edge), 15 goes back to 0.
  EXPECT_EQ(s.Update(std::sin(20.0 * kPi / 180) * 100, -std::cos(20.0 * kPi / 180) * 100), 1);
  EXPECT_EQ(s.Update(std::sin(15.0 * kPi / 180) * 100, -std::cos(15.0 * kPi / 180) * 100), 0);
  // The dead zone clears the selection at once.
  EXPECT_EQ(s.Update(1, 1), -1);
  EXPECT_EQ(s.current(), -1);
  // A jump to the opposite side switches at once.
  EXPECT_EQ(s.Update(0, -100), 0);
  EXPECT_EQ(s.Update(0, 100), 4);
}

TEST(WheelGesture, ClickIsTheNormalMenu) {
  HoldGesture g({.hold_ms = 250, .tolerance = 6});
  EXPECT_EQ(g.Down(1000, 50, 50, false), HoldGesture::Result::kNone);
  EXPECT_TRUE(g.pressed());
  EXPECT_EQ(g.Tick(1100), HoldGesture::Result::kNone);
  EXPECT_EQ(g.RemainingMs(1100), 150);
  EXPECT_EQ(g.Up(1120), HoldGesture::Result::kNormal);
  EXPECT_FALSE(g.pressed());
  EXPECT_EQ(g.Tick(1300), HoldGesture::Result::kNone);
}

TEST(WheelGesture, HoldOpensOnce) {
  HoldGesture g({.hold_ms = 250, .tolerance = 6});
  g.Down(0, 10, 10, false);
  EXPECT_EQ(g.Move(100, 13, 12), HoldGesture::Result::kNone);  // small jitter is fine
  EXPECT_EQ(g.Tick(249), HoldGesture::Result::kNone);
  EXPECT_EQ(g.Tick(250), HoldGesture::Result::kHold);
  EXPECT_TRUE(g.held());
  EXPECT_EQ(g.Tick(400), HoldGesture::Result::kNone);
  EXPECT_EQ(g.x(), 10);
  EXPECT_EQ(g.down_ms(), 0);
  // The release after the wheel opened is the wheel's business, not a click.
  EXPECT_EQ(g.Up(600), HoldGesture::Result::kNone);
}

TEST(WheelGesture, MoveFirstIsADrag) {
  HoldGesture g({.hold_ms = 250, .tolerance = 6});
  g.Down(0, 10, 10, false);
  EXPECT_EQ(g.Move(50, 20, 10), HoldGesture::Result::kNormal);
  EXPECT_EQ(g.Tick(300), HoldGesture::Result::kNone);
  EXPECT_EQ(g.Up(320), HoldGesture::Result::kNone);
}

TEST(WheelGesture, MoveAfterTheHoldTimeOpens) {
  // A move event that arrives after the hold time (the timer was late) opens the wheel if still within tolerance.
  HoldGesture g({.hold_ms = 500, .tolerance = 6});
  g.Down(0, 0, 0, false);
  EXPECT_EQ(g.Move(520, 2, 2), HoldGesture::Result::kHold);
}

TEST(WheelGesture, DragSelectionNeverStarts) {
  HoldGesture g({.hold_ms = 250, .tolerance = 6});
  EXPECT_EQ(g.Down(0, 10, 10, /*other_button_down=*/true), HoldGesture::Result::kNormal);
  EXPECT_FALSE(g.pressed());
  EXPECT_EQ(g.Tick(1000), HoldGesture::Result::kNone);
  g.Down(0, 10, 10, false);
  g.Reset();
  EXPECT_EQ(g.Tick(1000), HoldGesture::Result::kNone);
}

}  // namespace
}  // namespace veyra::wheel
