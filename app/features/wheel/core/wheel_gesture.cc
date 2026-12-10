#include "app/features/wheel/core/wheel_gesture.h"

#include <algorithm>
#include <cmath>

namespace veyra::wheel {
namespace {

constexpr double kPi = 3.14159265358979323846;

// Signed smallest difference a - b in degrees, in (-180, 180].
double AngleDiff(double a, double b) {
  double d = std::fmod(a - b, 360.0);
  if (d <= -180) d += 360;
  if (d > 180) d -= 360;
  return d;
}

}  // namespace

Metrics MetricsFor(bool compact) {
  Metrics m;
  m.outer_radius = compact ? 116 : 146;
  m.inner_radius = compact ? 38 : 47;
  m.dead_zone = compact ? 20 : 24;
  m.cancel_radius = m.outer_radius * 3;
  m.margin = 40;
  m.surface = static_cast<int>(std::ceil(2 * (m.outer_radius + m.margin)));
  return m;
}

double DirectionDegrees(double dx, double dy) {
  // atan2 with 0 = up (negative y), clockwise.
  double deg = std::atan2(dx, -dy) * 180.0 / kPi;
  if (deg < 0) deg += 360;
  if (deg >= 360) deg -= 360;
  return deg;
}

double WedgeCenterDegrees(int index, int count) {
  if (count <= 0) return 0;
  return 360.0 * index / count;
}

int WedgeAt(double dx, double dy, int count, double dead_zone, double cancel_radius) {
  if (count < 1 || count > 8) return -1;
  const double r = std::hypot(dx, dy);
  if (!(r >= dead_zone) || (cancel_radius > 0 && r > cancel_radius)) return -1;
  const double span = 360.0 / count;
  // Wedge i covers [center - span/2, center + span/2).
  const double shifted = std::fmod(DirectionDegrees(dx, dy) + span / 2, 360.0);
  const int index = static_cast<int>(shifted / span);
  return std::clamp(index, 0, count - 1);
}

void ClampCenter(double* x, double* y, double radius, double left, double top, double width, double height) {
  if (width < 2 * radius) {
    *x = left + width / 2;
  } else {
    *x = std::clamp(*x, left + radius, left + width - radius);
  }
  if (height < 2 * radius) {
    *y = top + height / 2;
  } else {
    *y = std::clamp(*y, top + radius, top + height - radius);
  }
}

int Selector::Update(double dx, double dy) {
  const int raw = WedgeAt(dx, dy, count_, dead_zone_, cancel_radius_);
  if (raw < 0 || current_ < 0 || raw == current_ || count_ < 2) {
    current_ = raw;
    return current_;
  }
  // Keep the current wedge while the pointer is within |hysteresis_| degrees past its edge.
  const double span = 360.0 / count_;
  const double off = std::abs(AngleDiff(DirectionDegrees(dx, dy), WedgeCenterDegrees(current_, count_)));
  if (off > span / 2 + hysteresis_) current_ = raw;
  return current_;
}

HoldGesture::Result HoldGesture::Down(int64_t t_ms, double x, double y, bool other_button_down) {
  if (other_button_down) {
    state_ = State::kIdle;
    return Result::kNormal;
  }
  state_ = State::kPressed;
  t0_ = t_ms;
  x_ = x;
  y_ = y;
  return Result::kNone;
}

HoldGesture::Result HoldGesture::Move(int64_t t_ms, double x, double y) {
  if (state_ != State::kPressed) return Result::kNone;
  if (std::hypot(x - x_, y - y_) > config_.tolerance) {
    state_ = State::kIdle;
    return Result::kNormal;
  }
  return Tick(t_ms);
}

HoldGesture::Result HoldGesture::Up(int64_t /*t_ms*/) {
  if (state_ == State::kPressed) {
    // A release before the wheel opened is a click, also one that comes a moment after the hold time but
    // before the Tick saw it: the wheel never flashes up for a click.
    state_ = State::kIdle;
    return Result::kNormal;
  }
  state_ = State::kIdle;
  return Result::kNone;
}

HoldGesture::Result HoldGesture::Tick(int64_t t_ms) {
  if (state_ != State::kPressed) return Result::kNone;
  if (t_ms - t0_ >= config_.hold_ms) {
    state_ = State::kHeld;
    return Result::kHold;
  }
  return Result::kNone;
}

int64_t HoldGesture::RemainingMs(int64_t t_ms) const {
  if (state_ != State::kPressed) return 0;
  return std::max<int64_t>(0, config_.hold_ms - (t_ms - t0_));
}

}  // namespace veyra::wheel
