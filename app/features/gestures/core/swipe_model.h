// Two-finger swipe between pages (OSM-002, docs/bridge/gestures.md): the CEF- and AppKit-free part. Follows one
// trackpad scroll gesture (fingers down .. up) and decides whether it is a page swipe (Back / Forward), how far the
// arrow has come and whether letting go commits. The AppKit side (gestures_mac.mm) feeds it the scroll events and
// the page's answer to "can you scroll horizontally here?", draws the arrow and runs nav.back / nav.forward.
// Unit tested in tests/unit/gestures_test.cc.
//
// A gesture becomes a swipe only when:
//  - the movement is clearly horizontal (locked after kLockDistance points: |dx| > kHorizontalRatio * |dy|);
//  - there is history that way (Back when the content moves toward its left edge, i.e. fingers moving right with
//    "natural scrolling", as in Safari and Chrome; Forward the other way);
//  - the page said it cannot use the movement (nothing under the fingers scrolls that way, no wheel listener that
//    could take it): until it has answered, events go to the page as usual and nothing is drawn.
// The arrow follows the fingers; letting go past kCommitFraction of kFullDistance (or a fast flick past
// kFlickFraction) navigates, otherwise the arrow slides back.

#pragma once

#include <cstdint>

namespace veyra::gestures {

enum class Phase { kMayBegin, kBegan, kChanged, kEnded, kCancelled };

// What the page under the fingers can do with horizontal scrolling (the page probe's answer).
struct PageAnswer {
  bool can_scroll_left = false;   // content can move to show what is left (the Back direction)
  bool can_scroll_right = false;  // ... what is right (the Forward direction)
  bool takes_wheel = false;       // a non-passive wheel listener on the path: the page may use any movement
};

class SwipeTracker {
 public:
  static constexpr double kLockDistance = 12;     // points of movement before the direction is decided
  static constexpr double kHorizontalRatio = 1.6;
  static constexpr double kFullDistance = 240;    // points for a full arrow
  static constexpr double kCommitFraction = 0.4;
  static constexpr double kFlickFraction = 0.15;
  static constexpr double kFlickSpeed = 1.2;      // points per ms at the end of the gesture

  enum class State {
    kIdle,
    kWaiting,   // fingers moving, direction or the page's answer not known yet: events go to the page
    kSwiping,   // the arrow shows and follows the fingers: events are swallowed
    kIgnored,   // vertical, no history that way, or the page uses it: events go to the page until fingers lift
  };
  enum class Result { kNone, kBack, kForward };

  // A new gesture (fingers touched, or the first event of a gesture seen without MayBegin).
  void Start(bool can_go_back, bool can_go_forward);
  // The page's answer (may come before or after the direction is known; only the first counts).
  void SetPageAnswer(const PageAnswer& answer);
  // One event: |dx|, |dy| the scroll in points as AppKit reports it (scrollingDeltaX > 0: the content moves toward
  // its left edge, which is Back; with "natural scrolling" that is the fingers moving right), |now_ms| its time.
  // Returns true if the event is the swipe's (swallow it), false to pass it to the page.
  bool Move(double dx, double dy, int64_t now_ms);
  // Fingers lifted (|cancelled|: the system cancelled the gesture). The navigation to run, if any.
  Result End(bool cancelled);

  State state() const { return state_; }
  // -1..1: how far the arrow is (negative: Back, positive: Forward), for drawing.
  double progress() const;
  bool committed_if_released() const;
  bool back() const { return back_; }  // the swipe's direction (valid while swiping)
  // The direction is a possible swipe and the page has not answered: time to ask it (once per gesture).
  bool needs_answer() const { return state_ == State::kWaiting && locked_ && !answered_; }

 private:
  void Decide();

  State state_ = State::kIdle;
  bool can_back_ = false;
  bool can_forward_ = false;
  bool answered_ = false;
  PageAnswer answer_;
  bool locked_ = false;  // direction decided
  bool back_ = false;
  double sum_x_ = 0;
  double sum_y_ = 0;
  double swipe_x_ = 0;  // fingers' horizontal travel since the swipe began
  double speed_ = 0;    // points per ms, smoothed
  int64_t last_ms_ = 0;
};

}  // namespace veyra::gestures
