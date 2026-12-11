#include "app/features/wheel/core/finger_hold.h"

#include <algorithm>
#include <cmath>

namespace veyra::wheel {

FingerHold::Out FingerHold::StartContact(int64_t t_ms) {
  Out out;
  dx_ = dy_ = 0;
  slop_ = 0;
  contact_ended_ = false;
  state_ = State::kIgnored;  // Until Arm() says otherwise.
  pending_arm_ = false;
  // Fingers that stop a flick, or that rest on the trackpad while typing, never arm.
  if (momentum_running_ || t_ms - last_momentum_ms_ < config_.momentum_quiet_ms ||
      t_ms - last_key_ms_ < config_.typing_quiet_ms) {
    return out;
  }
  pending_arm_ = true;
  out.arm = true;
  return out;
}

void FingerHold::Arm(int64_t t_ms, int hold_ms) {
  if (!pending_arm_) return;
  pending_arm_ = false;
  if (hold_ms <= 0 || state_ != State::kIgnored) return;
  state_ = State::kArming;
  t0_ = t_ms;
  hold_ms_ = hold_ms;
}

void FingerHold::Clamp() {
  const double r = std::hypot(dx_, dy_);
  if (config_.reach > 0 && r > config_.reach) {
    dx_ *= config_.reach / r;
    dy_ *= config_.reach / r;
  }
}

FingerHold::Out FingerHold::Scroll(int64_t t_ms, ScrollPhase phase, MomentumPhase momentum, double dx, double dy) {
  Out out;
  last_seen_ms_ = t_ms;
  if (state_ == State::kOpen) last_event_ms_ = t_ms;
  // Momentum (the scroll that goes on after a flick): never a contact of its own.
  if (momentum != MomentumPhase::kNone) {
    last_momentum_ms_ = t_ms;
    momentum_running_ = momentum != MomentumPhase::kEnded;
    if (state_ == State::kOpen) {
      out.pass = false;
    } else if (state_ == State::kDraining) {
      if (contact_ended_ ? t_ms <= drain_until_ : t_ms - last_event_ms_ <= config_.stale_ms) {
        out.pass = false;
        if (momentum == MomentumPhase::kEnded && contact_ended_) state_ = State::kIdle;
      } else {
        state_ = State::kIdle;
      }
    }
    return out;
  }
  switch (phase) {
    case ScrollPhase::kMayBegin:
      if (state_ == State::kOpen) {  // Never seen in practice: the open contact goes on.
        out.pass = false;
        return out;
      }
      if (state_ == State::kHeld) out.abort = true;
      {
        const bool abort = out.abort;
        out = StartContact(t_ms);
        out.abort = abort;
      }
      return out;
    case ScrollPhase::kBegan:
    case ScrollPhase::kChanged:
    case ScrollPhase::kStationary:
      switch (state_) {
        case State::kArming:
        case State::kHeld:
          slop_ += std::abs(dx) + std::abs(dy);
          // The fingers moved first: a scroll, left alone.
          if (phase == ScrollPhase::kBegan || slop_ > config_.start_slop) {
            if (state_ == State::kHeld) out.abort = true;
            state_ = State::kIgnored;
          }
          return out;
        case State::kOpen:
          out.pass = false;
          if (dx != 0 || dy != 0) {
            dx_ += dx * config_.gain;
            dy_ += dy * config_.gain;
            Clamp();
            out.moved = true;
          }
          return out;
        case State::kDraining:
          if (!contact_ended_ && t_ms - last_event_ms_ <= config_.stale_ms) {
            out.pass = false;  // The fingers of a dismissed ring are still down.
            last_event_ms_ = t_ms;
          } else {
            // A scroll whose "may begin" never came, or long after the dismissed contact went quiet (its end was
            // lost): not ours.
            state_ = State::kIgnored;
          }
          return out;
        case State::kIdle:
        case State::kIgnored:
          return out;
      }
      return out;
    case ScrollPhase::kEnded:
    case ScrollPhase::kCancelled:
      // The fingers lifted. The end itself always passes, so the page's scroll sequence closes.
      switch (state_) {
        case State::kHeld:
          out.abort = true;
          state_ = State::kIdle;
          return out;
        case State::kOpen:
          out.lifted = true;
          [[fallthrough]];
        case State::kDraining:
          state_ = State::kDraining;
          contact_ended_ = true;
          drain_until_ = t_ms + config_.drain_ms;
          return out;
        case State::kArming:
        case State::kIgnored:
        case State::kIdle:
          state_ = State::kIdle;
          return out;
      }
      return out;
    case ScrollPhase::kNone:
      // A mouse wheel (no phases): never part of the gesture; not passed to the page under an open ring.
      if (state_ == State::kOpen) out.pass = false;
      return out;
  }
  return out;
}

FingerHold::Out FingerHold::Tick(int64_t t_ms) {
  Out out;
  if (state_ == State::kArming && t_ms - t0_ >= hold_ms_) {
    state_ = State::kHeld;
    out.open = true;
  } else if (state_ == State::kDraining && contact_ended_ && t_ms > drain_until_) {
    state_ = State::kIdle;
  }
  return out;
}

FingerHold::Out FingerHold::Opened(bool opened) {
  Out out;
  if (state_ != State::kHeld) {
    if (opened) out.dismissed = true;  // Aborted meanwhile: the ring must not stay.
    return out;
  }
  if (opened) {
    state_ = State::kOpen;
    dx_ = dy_ = 0;
  } else {
    state_ = State::kIgnored;
  }
  return out;
}

FingerHold::Out FingerHold::Interrupt() {
  Out out;
  switch (state_) {
    case State::kArming:
      state_ = State::kIgnored;
      break;
    case State::kHeld:
      out.abort = true;
      state_ = State::kIgnored;
      break;
    case State::kOpen:
      out.dismissed = true;
      out.pass = false;
      state_ = State::kDraining;
      contact_ended_ = false;
      last_event_ms_ = last_seen_ms_;
      break;
    default:
      break;
  }
  return out;
}

FingerHold::Out FingerHold::Key(int64_t t_ms) {
  last_key_ms_ = t_ms;
  return Interrupt();
}

FingerHold::Out FingerHold::Touches(int count) {
  if (count > 2) return Interrupt();
  return Out();
}

void FingerHold::Closed() {
  if (state_ == State::kOpen) {
    state_ = State::kDraining;
    contact_ended_ = false;
    last_event_ms_ = last_seen_ms_;
  } else if (state_ == State::kHeld) {
    state_ = State::kIgnored;
  }
}

void FingerHold::Reset() {
  state_ = State::kIdle;
  pending_arm_ = false;
  contact_ended_ = false;
  dx_ = dy_ = 0;
}

int64_t FingerHold::RemainingMs(int64_t t_ms) const {
  if (state_ != State::kArming) return -1;
  return std::max<int64_t>(0, t0_ + hold_ms_ - t_ms);
}

}  // namespace veyra::wheel
