// Covers: UI-060 (Quick Wheel on the Mac trackpad: two fingers resting for the hold time open the wheel; a scroll
// that begins first, a lift, a press, a key, a third finger or a running flick never open it; the fingers' movement
// moves the selection (clamped), the lift runs it, and the scroll / momentum of a taken gesture is swallowed; what is
// under the fingers is read from the page with a bounded, validated hit test)

#include <cmath>
#include <limits>
#include <string>

#include "app/features/wheel/core/finger_hold.h"
#include "app/features/wheel/core/wheel_hit_test.h"
#include "app/features/wheel/core/wheel_gesture.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::wheel {
namespace {

using P = ScrollPhase;
using M = MomentumPhase;
using S = FingerHold::State;

// Two fingers down at |t| with the window agreeing (hold |hold| ms).
FingerHold::Out Down(FingerHold& f, int64_t t, int hold = 250) {
  FingerHold::Out o = f.Scroll(t, P::kMayBegin, M::kNone, 0, 0);
  if (o.arm) f.Arm(t, hold);
  return o;
}

TEST(WheelFingers, TwoStillFingersOpenAfterTheHoldTime) {
  FingerHold f;
  FingerHold::Out o = Down(f, 1000);
  EXPECT_TRUE(o.arm);
  EXPECT_TRUE(o.pass);  // The "may begin" itself always reaches the page (it stops a flick there).
  EXPECT_EQ(f.state(), S::kArming);
  EXPECT_EQ(f.RemainingMs(1100), 150);
  EXPECT_FALSE(f.Tick(1249).open);
  o = f.Tick(1250);
  EXPECT_TRUE(o.open);
  EXPECT_EQ(f.state(), S::kHeld);
  EXPECT_FALSE(f.Tick(1300).open);  // Once.
  EXPECT_FALSE(f.Opened(true).dismissed);
  EXPECT_EQ(f.state(), S::kOpen);
}

TEST(WheelFingers, TheWindowCanRefuse) {
  FingerHold f;
  Down(f, 0, /*hold=*/0);  // Not over a page, the setting off...
  EXPECT_EQ(f.state(), S::kIgnored);
  EXPECT_FALSE(f.Tick(5000).open);
  EXPECT_TRUE(f.Scroll(5000, P::kCancelled, M::kNone, 0, 0).pass);
  EXPECT_EQ(f.state(), S::kIdle);
  // Refused at the hold time (a text field, too few actions): the contact is left alone.
  Down(f, 6000);
  EXPECT_TRUE(f.Tick(6300).open);
  f.Opened(false);
  EXPECT_EQ(f.state(), S::kIgnored);
  FingerHold::Out o = f.Scroll(6400, P::kBegan, M::kNone, 0, 12);
  EXPECT_TRUE(o.pass);
  EXPECT_FALSE(o.moved);
}

TEST(WheelFingers, AScrollThatBeginsFirstIsLeftAlone) {
  FingerHold f;
  Down(f, 0);
  FingerHold::Out o = f.Scroll(80, P::kBegan, M::kNone, 0, 6);
  EXPECT_TRUE(o.pass);
  EXPECT_EQ(f.state(), S::kIgnored);
  for (int i = 1; i < 20; ++i) EXPECT_TRUE(f.Scroll(80 + i * 16, P::kChanged, M::kNone, 0, 8).pass);
  EXPECT_FALSE(f.Tick(1000).open);
  EXPECT_TRUE(f.Scroll(500, P::kEnded, M::kNone, 0, 0).pass);
  // Its momentum passes too.
  EXPECT_TRUE(f.Scroll(510, P::kNone, M::kBegan, 0, 20).pass);
  EXPECT_TRUE(f.Scroll(526, P::kNone, M::kChanged, 0, 15).pass);
}

TEST(WheelFingers, ATinyDriftIsStillAHoldButMoreIsAScroll) {
  FingerHold f;
  Down(f, 0);
  EXPECT_TRUE(f.Scroll(50, P::kChanged, M::kNone, 0.5, 0.5).pass);
  EXPECT_EQ(f.state(), S::kArming);
  f.Scroll(60, P::kChanged, M::kNone, 1, 0);
  EXPECT_EQ(f.state(), S::kIgnored);
}

TEST(WheelFingers, ALiftBeforeTheHoldTimeIsNothing) {
  FingerHold f;
  Down(f, 0);
  EXPECT_TRUE(f.Scroll(120, P::kCancelled, M::kNone, 0, 0).pass);  // E.g. a two-finger tap.
  EXPECT_EQ(f.state(), S::kIdle);
  EXPECT_FALSE(f.Tick(400).open);
}

TEST(WheelFingers, APressAKeyOrAThirdFingerCancel) {
  {
    FingerHold f;
    Down(f, 0);
    EXPECT_TRUE(f.Interrupt().pass);  // A two-finger click (right press), a pinch...: passes.
    EXPECT_FALSE(f.Tick(400).open);
  }
  {
    FingerHold f;
    Down(f, 0);
    f.Touches(2);
    EXPECT_EQ(f.state(), S::kArming);
    f.Touches(3);
    EXPECT_FALSE(f.Tick(400).open);
  }
  {
    FingerHold f;
    Down(f, 0);
    f.Key(100);
    EXPECT_FALSE(f.Tick(400).open);
  }
}

TEST(WheelFingers, RestingFingersWhileTypingNeverArm) {
  FingerHold f;
  f.Key(1000);
  EXPECT_FALSE(Down(f, 1300).arm);
  EXPECT_FALSE(f.Tick(2000).open);
  f.Scroll(2000, P::kCancelled, M::kNone, 0, 0);
  EXPECT_TRUE(Down(f, 2100).arm);  // 1.1 s after the last key.
}

TEST(WheelFingers, FingersThatStopAFlickNeverArm) {
  FingerHold f;
  f.Scroll(0, P::kNone, M::kBegan, 0, 30);
  f.Scroll(16, P::kNone, M::kChanged, 0, 20);
  EXPECT_FALSE(Down(f, 40).arm);
  EXPECT_FALSE(f.Tick(600).open);
  f.Scroll(700, P::kCancelled, M::kNone, 0, 0);
  // Momentum ended long ago: arms again.
  f.Scroll(800, P::kNone, M::kEnded, 0, 0);
  EXPECT_FALSE(Down(f, 850).arm);  // Still within the quiet time of the last momentum event.
  f.Scroll(900, P::kCancelled, M::kNone, 0, 0);
  EXPECT_TRUE(Down(f, 1200).arm);
}

TEST(WheelFingers, MovingTheFingersMovesTheSelectionAndIsSwallowed) {
  FingerConfig c;
  c.reach = 100;
  FingerHold f(c);
  Down(f, 0);
  f.Tick(250);
  f.Opened(true);
  FingerHold::Out o = f.Scroll(300, P::kBegan, M::kNone, 0, -10);
  EXPECT_FALSE(o.pass);
  EXPECT_TRUE(o.moved);
  o = f.Scroll(316, P::kChanged, M::kNone, 0, -30);
  EXPECT_FALSE(o.pass);
  EXPECT_NEAR(f.dx(), 0, 1e-9);
  EXPECT_NEAR(f.dy(), -40, 1e-9);
  // Up: the top wedge of 8 (same selector as the mouse path).
  Selector sel(8, MetricsFor(false).dead_zone, 0);
  EXPECT_EQ(sel.Update(f.dx(), f.dy()), 0);
  // Far to the right: clamped to the reach, so the direction turns at once.
  f.Scroll(332, P::kChanged, M::kNone, 400, 40);
  EXPECT_NEAR(std::hypot(f.dx(), f.dy()), 100, 1e-6);
  EXPECT_EQ(sel.Update(f.dx(), f.dy()), 2);
  f.Scroll(348, P::kChanged, M::kNone, -250, 0);
  EXPECT_EQ(sel.Update(f.dx(), f.dy()), 6);  // Left.
  // A zero delta changes nothing.
  EXPECT_FALSE(f.Scroll(360, P::kChanged, M::kNone, 0, 0).moved);
}

TEST(WheelFingers, TheGainScalesTheMovement) {
  FingerConfig c;
  c.gain = 2;
  c.reach = 0;
  FingerHold f(c);
  Down(f, 0);
  f.Tick(300);
  f.Opened(true);
  f.Scroll(310, P::kChanged, M::kNone, 15, 5);
  EXPECT_NEAR(f.dx(), 30, 1e-9);
  EXPECT_NEAR(f.dy(), 10, 1e-9);
}

TEST(WheelFingers, LiftingRunsAndTheMomentumIsSwallowed) {
  FingerHold f;
  Down(f, 0);
  f.Tick(250);
  f.Opened(true);
  f.Scroll(300, P::kBegan, M::kNone, 50, 0);
  FingerHold::Out o = f.Scroll(400, P::kEnded, M::kNone, 0, 0);
  EXPECT_TRUE(o.lifted);
  EXPECT_TRUE(o.pass);  // The end closes the page's scroll sequence.
  EXPECT_EQ(f.state(), S::kDraining);
  EXPECT_FALSE(f.Scroll(410, P::kNone, M::kBegan, 30, 0).pass);
  EXPECT_FALSE(f.Scroll(426, P::kNone, M::kChanged, 20, 0).pass);
  EXPECT_FALSE(f.Scroll(600, P::kNone, M::kEnded, 0, 0).pass);
  EXPECT_EQ(f.state(), S::kIdle);
  // The next scroll is the page's again.
  Down(f, 3000, 0);
  EXPECT_TRUE(f.Scroll(3050, P::kBegan, M::kNone, 0, 9).pass);
}

TEST(WheelFingers, LiftingWithoutMovingAlsoRuns) {
  FingerHold f;
  Down(f, 0);
  f.Tick(250);
  f.Opened(true);
  FingerHold::Out o = f.Scroll(700, P::kCancelled, M::kNone, 0, 0);
  EXPECT_TRUE(o.lifted);
  EXPECT_NEAR(f.dx(), 0, 1e-9);  // At the centre: the caller cancels (dead zone).
  // No momentum follows: the drain ends by time.
  f.Tick(700 + 5000);
  EXPECT_EQ(f.state(), S::kIdle);
}

TEST(WheelFingers, AnAbortedOpenIsReported) {
  FingerHold f;
  Down(f, 0);
  EXPECT_TRUE(f.Tick(250).open);
  // The fingers start moving while the window looks up the page: no ring.
  FingerHold::Out o = f.Scroll(260, P::kBegan, M::kNone, 0, 5);
  EXPECT_TRUE(o.abort);
  EXPECT_TRUE(o.pass);
  EXPECT_TRUE(f.Opened(true).dismissed);  // Too late: the ring that opened closes.
  // Lifted while waiting.
  FingerHold g;
  Down(g, 0);
  g.Tick(250);
  EXPECT_TRUE(g.Scroll(255, P::kCancelled, M::kNone, 0, 0).abort);
}

TEST(WheelFingers, APressWhileOpenDismissesAndTheRestOfTheContactIsSwallowed) {
  FingerHold f;
  Down(f, 0);
  f.Tick(250);
  f.Opened(true);
  FingerHold::Out o = f.Interrupt();
  EXPECT_TRUE(o.dismissed);
  EXPECT_FALSE(o.pass);
  EXPECT_FALSE(f.Scroll(300, P::kChanged, M::kNone, 0, 10).pass);  // Fingers still down: no page scroll.
  EXPECT_TRUE(f.Scroll(350, P::kEnded, M::kNone, 0, 0).pass);
  EXPECT_FALSE(f.Scroll(360, P::kNone, M::kBegan, 0, 10).pass);
  // A third finger closes the open ring too.
  FingerHold g;
  Down(g, 0);
  g.Tick(250);
  g.Opened(true);
  EXPECT_TRUE(g.Touches(3).dismissed);
}

TEST(WheelFingers, ALostEndNeverBlocksScrollingForLong) {
  FingerHold f;
  Down(f, 0);
  f.Tick(250);
  f.Opened(true);
  f.Scroll(300, P::kChanged, M::kNone, 0, 10);
  f.Closed();  // Focus lost; the fingers' end never reaches Veyra.
  EXPECT_FALSE(f.Scroll(2800, P::kChanged, M::kNone, 0, 10).pass);  // Still that touch.
  EXPECT_TRUE(f.Scroll(6000, P::kBegan, M::kNone, 0, 10).pass);     // Silent for 3 s: a new scroll, the page's.
  EXPECT_EQ(f.state(), S::kIgnored);
}

TEST(WheelFingers, ClosedElsewhereSwallowsTheRest) {
  FingerHold f;
  Down(f, 0);
  f.Tick(250);
  f.Opened(true);
  f.Closed();  // Esc, focus lost.
  EXPECT_EQ(f.state(), S::kDraining);
  EXPECT_FALSE(f.Scroll(300, P::kChanged, M::kNone, 0, 10).pass);
  f.Scroll(400, P::kCancelled, M::kNone, 0, 0);
  EXPECT_TRUE(Down(f, 3000).arm);  // A new contact starts afresh.
}

TEST(WheelFingers, AMouseWheelNeverMovesTheRing) {
  FingerHold f;
  EXPECT_TRUE(f.Scroll(0, P::kNone, M::kNone, 0, 40).pass);
  Down(f, 100);
  f.Tick(400);
  f.Opened(true);
  FingerHold::Out o = f.Scroll(450, P::kNone, M::kNone, 0, 40);
  EXPECT_FALSE(o.pass);
  EXPECT_FALSE(o.moved);
}

TEST(WheelFingers, ANewContactWithoutAnEndRestarts) {
  FingerHold f;
  Down(f, 0);
  f.Tick(250);
  // The end of the old contact was lost; a new "may begin" aborts the pending open and starts over.
  FingerHold::Out o = f.Scroll(2000, P::kMayBegin, M::kNone, 0, 0);
  EXPECT_TRUE(o.abort);
  EXPECT_TRUE(o.arm);
  f.Arm(2000, 250);
  EXPECT_EQ(f.state(), S::kArming);
  f.Reset();
  EXPECT_EQ(f.state(), S::kIdle);
}

TEST(WheelHitTest, ScriptHasThePoint) {
  const std::string js = HitTestScript(120.5, 33);
  EXPECT_NE(js.find("const X = 120.50, Y = 33.00"), std::string::npos);
  EXPECT_NE(js.find("elementFromPoint(X, Y)"), std::string::npos);
  EXPECT_NE(js.find("JSON.stringify(r)"), std::string::npos);
  // Never a NaN / Infinity in the script.
  EXPECT_NE(HitTestScript(std::nan(""), std::numeric_limits<double>::infinity()).find("const X = 0.00, Y = 0.00"), std::string::npos);
}

TEST(WheelHitTest, RepliesAreValidated) {
  HitTest h;
  ASSERT_TRUE(ParseHitTest(R"({"link":"https://a.test/x","text":"A link","media":"image","src":"https://a.test/i.png","pixels":true})", &h));
  EXPECT_EQ(h.link, "https://a.test/x");
  EXPECT_EQ(h.link_text, "A link");
  EXPECT_TRUE(h.image);
  EXPECT_FALSE(h.video);
  EXPECT_TRUE(h.image_pixels);
  EXPECT_EQ(h.src, "https://a.test/i.png");
  EXPECT_FALSE(h.editable);
  ASSERT_TRUE(ParseHitTest(R"({"media":"video","src":"blob:x","error":true,"pixels":true})", &h));
  EXPECT_TRUE(h.video);
  EXPECT_TRUE(h.media_error);
  EXPECT_FALSE(h.image_pixels);
  ASSERT_TRUE(ParseHitTest(R"({"editable":true,"selection":"words"})", &h));
  EXPECT_TRUE(h.editable);
  EXPECT_EQ(h.selection, "words");
  ASSERT_TRUE(ParseHitTest("{}", &h));
  EXPECT_TRUE(h.link.empty() && !h.image && !h.video && h.selection.empty());
  // Wrong types are ignored; anything but an object is refused.
  ASSERT_TRUE(ParseHitTest(R"({"link":5,"editable":"yes","media":["image"]})", &h));
  EXPECT_TRUE(h.link.empty());
  EXPECT_FALSE(h.editable);
  EXPECT_FALSE(h.image);
  EXPECT_FALSE(ParseHitTest("[]", &h));
  EXPECT_FALSE(ParseHitTest("not json", &h));
  EXPECT_FALSE(ParseHitTest("", &h));
  // Bounded: an oversized address is dropped, an oversized reply refused.
  ASSERT_TRUE(ParseHitTest("{\"link\":\"" + std::string(9000, 'a') + "\"}", &h));
  EXPECT_TRUE(h.link.empty());
  EXPECT_FALSE(ParseHitTest("{\"selection\":\"" + std::string(100000, 'a') + "\"}", &h));
}

}  // namespace
}  // namespace veyra::wheel
