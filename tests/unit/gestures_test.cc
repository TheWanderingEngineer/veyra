// Covers: OSM-002 (two-finger swipe between pages): direction lock, the page's answer, history, the arrow's progress
// and when letting go navigates.

#include <cmath>

#include "app/features/gestures/core/swipe_model.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::gestures {
namespace {

using State = SwipeTracker::State;
using Result = SwipeTracker::Result;

// Moves the fingers |total| points horizontally in |steps| events, 8 ms apart, from |t|.
int64_t Slide(SwipeTracker& s, double total, int steps, int64_t t, double dy = 0) {
  for (int i = 0; i < steps; ++i) s.Move(total / steps, dy / steps, t += 8);
  return t;
}

TEST(Gestures, SwipeBackWhenThePageCannotScroll) {
  SwipeTracker s;
  s.Start(/*can_go_back=*/true, /*can_go_forward=*/false);
  EXPECT_EQ(s.state(), State::kWaiting);
  // The first events go to the page while the direction and the page's answer are unknown.
  EXPECT_FALSE(s.Move(6, 0, 8));
  EXPECT_FALSE(s.needs_answer());  // direction not known yet: the page is not asked
  EXPECT_FALSE(s.Move(8, 1, 16));  // locked: right = Back, still waiting for the page
  EXPECT_EQ(s.state(), State::kWaiting);
  EXPECT_TRUE(s.needs_answer());
  s.SetPageAnswer({});
  EXPECT_EQ(s.state(), State::kSwiping);
  EXPECT_TRUE(s.back());
  EXPECT_TRUE(s.Move(48, 0, 124));  // swallowed from now on (slowly: no flick)
  EXPECT_NEAR(s.progress(), -0.2, 1e-9);
  EXPECT_FALSE(s.committed_if_released());
  Slide(s, 72, 6, 124);
  EXPECT_NEAR(s.progress(), -0.5, 1e-9);
  EXPECT_TRUE(s.committed_if_released());
  EXPECT_EQ(s.End(false), Result::kBack);
  EXPECT_EQ(s.state(), State::kIdle);
}

TEST(Gestures, ForwardAndAnswerBeforeLock) {
  SwipeTracker s;
  s.Start(false, true);
  s.SetPageAnswer({.can_scroll_left = true});  // can scroll left, not right: forward is free
  Slide(s, -20, 2, 0);
  EXPECT_EQ(s.state(), State::kSwiping);
  EXPECT_FALSE(s.back());
  Slide(s, -200, 10, 100);
  EXPECT_GT(s.progress(), 0.8);
  EXPECT_EQ(s.End(false), Result::kForward);
}

TEST(Gestures, PageThatScrollsKeepsTheGesture) {
  SwipeTracker s;
  s.Start(true, true);
  s.SetPageAnswer({.can_scroll_left = true});
  Slide(s, 30, 3, 0);  // fingers right: the page can show more on the left: it scrolls
  EXPECT_EQ(s.state(), State::kIgnored);
  EXPECT_FALSE(s.Move(200, 0, 100));
  EXPECT_EQ(s.End(false), Result::kNone);
  // A wheel listener (maps, carousels): the page gets every movement.
  s.Start(true, true);
  s.SetPageAnswer({.takes_wheel = true});
  Slide(s, 30, 3, 0);
  EXPECT_EQ(s.state(), State::kIgnored);
}

TEST(Gestures, VerticalNoHistoryAndLateAnswer) {
  SwipeTracker s;
  s.Start(true, true);
  s.SetPageAnswer({});
  Slide(s, 5, 2, 0, 20);  // mostly vertical
  EXPECT_EQ(s.state(), State::kIgnored);
  s.Start(false, false);
  EXPECT_EQ(s.state(), State::kIgnored);  // nowhere to go
  s.Start(false, true);
  s.SetPageAnswer({});
  Slide(s, 30, 3, 0);  // right = Back, but there is no back history
  EXPECT_EQ(s.state(), State::kIgnored);
  // The page never answers: nothing happens.
  s.Start(true, true);
  Slide(s, 200, 10, 0);
  EXPECT_EQ(s.state(), State::kWaiting);
  EXPECT_EQ(s.End(false), Result::kNone);
}

TEST(Gestures, FlickReturnAndCancel) {
  SwipeTracker s;
  s.Start(true, false);
  s.SetPageAnswer({});
  Slide(s, 16, 2, 0);
  // A quick flick: 50 points in 3 events of 8 ms (> 1.2 pt/ms) past the flick fraction.
  Slide(s, 54, 3, 16);
  EXPECT_LT(std::abs(s.progress()), SwipeTracker::kCommitFraction);
  EXPECT_TRUE(s.committed_if_released());
  EXPECT_EQ(s.End(false), Result::kBack);
  // Moving back toward the start: the arrow goes back, nothing happens.
  s.Start(true, false);
  s.SetPageAnswer({});
  Slide(s, 16, 2, 0);
  Slide(s, 150, 10, 16);
  Slide(s, -150, 30, 200);
  EXPECT_NEAR(s.progress(), 0.0, 1e-9);
  EXPECT_EQ(s.End(false), Result::kNone);
  // The system cancelled the gesture.
  s.Start(true, false);
  s.SetPageAnswer({});
  Slide(s, 200, 10, 0);
  EXPECT_EQ(s.End(true), Result::kNone);
}

}  // namespace
}  // namespace veyra::gestures
