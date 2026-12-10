// Quick Wheel (UI-060): the gesture and the ring's geometry, CEF-free (unit tested in
// tests/unit/wheel_gesture_test.cc).
//
// Gesture: the right button goes down on a page (never while another button is down: a text drag-selection or
// a drag in progress) -> HoldGesture::Down. Released before the hold time, or moved more than a few DIPs first:
// the normal context menu, exactly as without the wheel (kNormal). Held still for the hold time: kHold, and the
// wheel opens centred on the press point.
//
// Selection while the wheel is open (Selector): the pointer's direction from the centre picks a wedge (wedge 0 at
// the top, clockwise, all the same size); inside the dead zone nothing is picked (releasing there cancels), and
// far outside the ring (beyond the cancel radius) neither. A small angular hysteresis keeps the current wedge
// while the pointer sits on a boundary, so the highlight never flickers between two wedges.

#pragma once

#include <cstdint>

namespace veyra::wheel {

// Sizes in DIPs.
struct Metrics {
  double outer_radius = 0;   // The ring's outer edge.
  double inner_radius = 0;   // The centre disc (the glowing V).
  double dead_zone = 0;      // No wedge picked closer than this to the centre.
  double cancel_radius = 0;  // No wedge picked farther than this.
  double margin = 0;         // Room around the ring for the shadow and the open overshoot.
  int surface = 0;           // The overlay's side: 2 * (outer_radius + margin), rounded up.
};
Metrics MetricsFor(bool compact);

// The wedge at offset (dx, dy) from the centre (DIPs, y down), or -1 (dead zone, beyond the cancel radius, or
// |count| outside 1..8).
int WedgeAt(double dx, double dy, int count, double dead_zone, double cancel_radius);
// The centre angle of wedge |index| in degrees, 0 = up, clockwise.
double WedgeCenterDegrees(int index, int count);
// The direction of (dx, dy) in degrees, 0 = up, clockwise, in [0, 360).
double DirectionDegrees(double dx, double dy);

// Moves a ring centred at (*x, *y) with radius |radius| inside the rectangle (left, top, width, height) when it
// fits; a rectangle smaller than the ring centres it there.
void ClampCenter(double* x, double* y, double radius, double left, double top, double width, double height);

class Selector {
 public:
  Selector() = default;
  Selector(int count, double dead_zone, double cancel_radius, double hysteresis_degrees = 6.0)
      : count_(count), dead_zone_(dead_zone), cancel_radius_(cancel_radius), hysteresis_(hysteresis_degrees) {}
  // The wedge for the pointer at (dx, dy) from the centre; also remembered as current().
  int Update(double dx, double dy);
  int current() const { return current_; }
  int count() const { return count_; }

 private:
  int count_ = 0;
  double dead_zone_ = 0;
  double cancel_radius_ = 0;
  double hysteresis_ = 0;
  int current_ = -1;
};

// Outside HoldGesture: clang refuses a nested struct with member initializers as a default argument of its class.
struct HoldConfig {
  int hold_ms = 250;
  double tolerance = 6;  // DIPs the pointer may move before the hold counts as a drag.
};

class HoldGesture {
 public:
  enum class Result { kNone, kNormal, kHold };
  using Config = HoldConfig;

  explicit HoldGesture(Config config = {}) : config_(config) {}
  void set_config(Config config) { config_ = config; }

  // The right button went down at (x, y) (DIPs, any origin) at |t_ms|. |other_button_down|: the left or middle
  // button is held (a drag-selection, a drag): ignored, kNormal.
  Result Down(int64_t t_ms, double x, double y, bool other_button_down);
  // The pointer moved while pressed: beyond the tolerance it is a right-drag (kNormal, the gesture ends).
  Result Move(int64_t t_ms, double x, double y);
  // The right button came up: before the hold time this is a click (kNormal).
  Result Up(int64_t t_ms);
  // Time passes: kHold once the hold time is reached while still pressed and still (once).
  Result Tick(int64_t t_ms);
  // Forget the press (the page took it, the window lost focus, ...).
  void Reset() { state_ = State::kIdle; }

  bool pressed() const { return state_ == State::kPressed; }
  bool held() const { return state_ == State::kHeld; }
  double x() const { return x_; }
  double y() const { return y_; }
  int64_t down_ms() const { return t0_; }
  // Ms left until the hold time (0 when reached), for scheduling the next Tick.
  int64_t RemainingMs(int64_t t_ms) const;

 private:
  enum class State { kIdle, kPressed, kHeld };
  Config config_;
  State state_ = State::kIdle;
  int64_t t0_ = 0;
  double x_ = 0;
  double y_ = 0;
};

}  // namespace veyra::wheel
