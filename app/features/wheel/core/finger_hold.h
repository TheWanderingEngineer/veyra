// Quick Wheel (UI-060), macOS trackpad: two fingers resting on the trackpad (no press) for the hold time open the
// wheel at the pointer; moving them picks a wedge; lifting them runs it. CEF-free, unit tested in
// tests/unit/wheel_finger_test.cc. The platform part (app/features/wheel/wheel_mac.mm) feeds it the scroll and
// gesture events of a local event monitor and does what it says.
//
// The signal is the trackpad's own scroll stream (NSEvent phase / momentumPhase), which every view gets, so nothing
// has to opt in to raw touches:
//   two fingers touch down        -> a scroll event with phase "may begin" (no delta)
//   they start moving (a scroll)  -> phase "began", then "changed" with deltas
//   they lift                     -> "ended" (after a scroll) or "cancelled" (they never moved)
//   after a flick                 -> momentum events (momentumPhase began / changed / ended)
//
// The rule:
//   - "may begin" while no momentum scroll is running (none for kMomentumQuietMs) arms the gesture, if the window
//     agrees (Arm: the pointer is over a page of the key window, the setting is on; the hold time).
//   - Held for the hold time with no scroll begun -> Open (the window then looks up what is under the pointer and
//     opens the ring, or refuses: Opened(false)).
//   - A scroll that begins first, a lift, a button press, a key, a pinch / rotate / swipe, or more than two touches
//     (when touch counts are known) -> the gesture ends silently and every event goes through as without Veyra.
//   - While the ring is open: the scroll deltas of the fingers move a virtual pointer from the ring's centre
//     (clamped to |reach|, so reversing direction is always quick) and are swallowed (the page does not scroll
//     under the ring); the lift ("ended" / "cancelled", passed through so the page's scroll state closes) is the
//     release; the momentum that follows a lift is swallowed too.
// Events that are not taken are never delayed: every call returns at once whether to pass the event on.

#pragma once

#include <cstdint>

namespace veyra::wheel {

enum class ScrollPhase { kNone, kMayBegin, kBegan, kChanged, kStationary, kEnded, kCancelled };
enum class MomentumPhase { kNone, kBegan, kChanged, kEnded };

struct FingerConfig {
  double gain = 1.0;            // Ring offset DIPs per point of finger scroll delta.
  double reach = 120;           // The virtual pointer stays within this distance of the centre (DIPs; 0: no limit).
  double start_slop = 1.5;      // Scroll delta (points) tolerated while arming (a "changed" of almost nothing).
  int momentum_quiet_ms = 150;  // A "may begin" this soon after a momentum event stops a flick: never arms.
  int typing_quiet_ms = 600;    // Nor this soon after a key (fingers resting on the trackpad while typing).
  int drain_ms = 2500;          // Momentum after a taken gesture is swallowed for at most this long.
  int stale_ms = 3000;          // A dismissed contact silent this long (its end lost?): the next scroll is the page's.
};

class FingerHold {
 public:
  enum class State {
    kIdle,      // No contact we know of.
    kArming,    // Two fingers down and still: waiting for the hold time.
    kHeld,      // Hold time reached: Open was reported; waiting for the window (Opened).
    kOpen,      // The ring is open and follows the fingers.
    kDraining,  // Lifted (or dismissed) after a taken gesture: the rest of the contact and its momentum are swallowed.
    kIgnored,   // This contact is not ours (scroll, refused, momentum...): everything passes until it ends.
  };

  // What the caller does after an event.
  struct Out {
    bool pass = true;        // Pass the event on (false: swallow it).
    bool arm = false;        // Ask the window whether to arm here; answer with Arm().
    bool open = false;       // The hold time was reached: open the wheel now (answer with Opened()).
    bool abort = false;      // A pending open (kHeld) must not happen after all.
    bool moved = false;      // The ring's selection offset changed: dx(), dy().
    bool lifted = false;     // The fingers lifted with the ring open: run the selection (or keep it, click mode).
    bool dismissed = false;  // The ring must close without running anything (a press, a key, a third finger).
  };

  explicit FingerHold(FingerConfig config = {}) : config_(config) {}
  void set_config(FingerConfig config) { config_ = config; }

  // A scroll event of the trackpad at |t_ms|. |dx|, |dy|: how far the fingers moved, in points, screen directions
  // (x right, y down), whatever the "natural scrolling" setting (the caller undoes it).
  Out Scroll(int64_t t_ms, ScrollPhase phase, MomentumPhase momentum, double dx, double dy);
  // The window's answer to Out::arm: the hold time (ms), or 0 to leave this contact alone.
  void Arm(int64_t t_ms, int hold_ms);
  // Time passes: Out::open once the hold time is reached while armed.
  Out Tick(int64_t t_ms);
  // The window's answer to Out::open: the ring is open (true) or will not open (false: the contact is left alone).
  Out Opened(bool opened);
  // A mouse button went down, a pinch / rotate / swipe / smart zoom, or the window lost focus.
  Out Interrupt();
  // A key went down: as Interrupt, and no arming for typing_quiet_ms (resting fingers while typing).
  Out Key(int64_t t_ms);
  // The number of touches on the trackpad (only when the platform knows it): more than two ends an arming and
  // closes an open ring.
  Out Touches(int count);
  // The ring was closed from elsewhere (Esc, a click, focus lost): the rest of this contact is swallowed.
  void Closed();
  // Forget everything (the setting went off, the window closed).
  void Reset();

  State state() const { return state_; }
  bool active() const { return state_ == State::kArming || state_ == State::kHeld || state_ == State::kOpen; }
  // Ms left until the hold time (0 once reached; -1 when not arming).
  int64_t RemainingMs(int64_t t_ms) const;
  // The virtual pointer's offset from the ring's centre (DIPs, y down).
  double dx() const { return dx_; }
  double dy() const { return dy_; }

 private:
  Out StartContact(int64_t t_ms);
  void Clamp();

  FingerConfig config_;
  State state_ = State::kIdle;
  int64_t t0_ = 0;
  int hold_ms_ = 0;
  int64_t last_momentum_ms_ = -1000000;
  int64_t last_key_ms_ = -1000000;
  int64_t last_seen_ms_ = 0;   // The last scroll event (any).
  int64_t last_event_ms_ = 0;  // The last scroll event of the taken contact.
  bool pending_arm_ = false;  // Out::arm was asked; Arm() answers.
  bool momentum_running_ = false;
  int64_t drain_until_ = 0;
  bool contact_ended_ = false;  // kDraining: the fingers are up (only momentum is left to swallow).
  double slop_ = 0;             // Scroll delta seen while arming.
  double dx_ = 0, dy_ = 0;
};

}  // namespace veyra::wheel
