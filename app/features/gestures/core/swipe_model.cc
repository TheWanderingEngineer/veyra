#include "app/features/gestures/core/swipe_model.h"

#include <algorithm>
#include <cmath>

namespace veyra::gestures {

void SwipeTracker::Start(bool can_go_back, bool can_go_forward) {
  *this = SwipeTracker();
  can_back_ = can_go_back;
  can_forward_ = can_go_forward;
  state_ = can_back_ || can_forward_ ? State::kWaiting : State::kIgnored;
}

void SwipeTracker::SetPageAnswer(const PageAnswer& answer) {
  if (answered_) return;
  answered_ = true;
  answer_ = answer;
  if (state_ == State::kWaiting) Decide();
}

void SwipeTracker::Decide() {
  if (!locked_ || !answered_ || state_ != State::kWaiting) return;
  // Content moving toward its left edge goes Back (the page slides right, as in Safari); the other way Forward.
  const bool page_uses = answer_.takes_wheel || (back_ ? answer_.can_scroll_left : answer_.can_scroll_right);
  const bool history = back_ ? can_back_ : can_forward_;
  if (page_uses || !history) {
    state_ = State::kIgnored;
    return;
  }
  state_ = State::kSwiping;
  swipe_x_ = 0;
}

bool SwipeTracker::Move(double dx, double dy, int64_t now_ms) {
  if (state_ == State::kIdle || state_ == State::kIgnored) return false;
  if (last_ms_ && now_ms > last_ms_) {
    const double v = dx / static_cast<double>(now_ms - last_ms_);
    speed_ = speed_ * 0.5 + v * 0.5;
  }
  last_ms_ = now_ms;
  if (state_ == State::kSwiping) {
    swipe_x_ += dx;
    return true;
  }
  // Waiting: the page gets the event; decide the direction once the fingers have moved enough.
  sum_x_ += dx;
  sum_y_ += dy;
  if (!locked_ && std::hypot(sum_x_, sum_y_) >= kLockDistance) {
    if (std::abs(sum_x_) <= kHorizontalRatio * std::abs(sum_y_)) {
      state_ = State::kIgnored;  // a vertical (or diagonal) scroll
      return false;
    }
    locked_ = true;
    back_ = sum_x_ > 0;
    Decide();
  }
  return false;
}

double SwipeTracker::progress() const {
  if (state_ != State::kSwiping) return 0;
  // Only the swipe's own direction counts; moving back past the start shows nothing.
  const double along = back_ ? swipe_x_ : -swipe_x_;
  const double p = std::clamp(along / kFullDistance, 0.0, 1.0);
  return back_ ? -p : p;
}

bool SwipeTracker::committed_if_released() const {
  if (state_ != State::kSwiping) return false;
  const double p = std::abs(progress());
  const double v = back_ ? speed_ : -speed_;  // toward the swipe's direction
  return p >= kCommitFraction || (p >= kFlickFraction && v >= kFlickSpeed);
}

SwipeTracker::Result SwipeTracker::End(bool cancelled) {
  Result r = Result::kNone;
  if (!cancelled && committed_if_released()) r = back_ ? Result::kBack : Result::kForward;
  state_ = State::kIdle;
  return r;
}

}  // namespace veyra::gestures
