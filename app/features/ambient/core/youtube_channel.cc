#include "app/features/ambient/core/youtube_channel.h"

#include <algorithm>
#include <cmath>

namespace veyra::ambient {

namespace {

// A section loop seeks this much before B (a command takes a moment).
constexpr double kSeekLeadMs = 30;
// After a seek, older position reports are ignored for this long.
constexpr int kSeekGuardMs = 2000;
// A fade around the loop point takes at most this share of the loop.
constexpr double kMaxSeamShare = 0.25;
// The player pausing by itself is answered with "play" this many times.
constexpr int kMaxResumeAttempts = 3;

}  // namespace

// ---------------------------------------------------------------------------
// YtRamp.

void YtRamp::Set(float value) {
  from_ = to_ = value;
  ms_ = 0;
}

void YtRamp::To(float target, int64_t now, int ms) {
  const float current = At(now);
  from_ = current;
  to_ = target;
  t0_ = now;
  ms_ = current == target ? 0 : std::max(0, ms);
}

float YtRamp::At(int64_t now) const {
  if (ms_ <= 0 || now >= t0_ + ms_) return to_;
  if (now <= t0_) return from_;
  const float x = static_cast<float>(now - t0_) / static_cast<float>(ms_);
  const float s = x * x * (3.0f - 2.0f * x);
  return from_ + (to_ - from_) * s;
}

// ---------------------------------------------------------------------------
// YtChannel.

const char* YtChannel::PhaseName(Phase phase) {
  switch (phase) {
    case Phase::kIdle:
      return "idle";
    case Phase::kLoading:
      return "loading";
    case Phase::kPlaying:
      return "playing";
    case Phase::kBuffering:
      return "buffering";
    case Phase::kPaused:
      return "paused";
    case Phase::kEnded:
      return "ended";
    case Phase::kError:
      return "error";
  }
  return "idle";
}

YtChannel::YtChannel(std::string video_id, const YtOptions& options, double duration_s)
    : video_id_(std::move(video_id)),
      options_(NormalizeYtOptions(options, duration_s)),
      duration_(duration_s > 0 ? duration_s : 0) {}

void YtChannel::Emit(YtCommand::Type type, double value) {
  YtCommand c;
  c.type = type;
  c.value = value;
  if (type == YtCommand::Type::kLoad) c.video_id = video_id_;
  commands_.push_back(std::move(c));
}

std::vector<YtCommand> YtChannel::TakeCommands() {
  std::vector<YtCommand> out;
  out.swap(commands_);
  return out;
}

double YtChannel::Position(int64_t now) const {
  if (phase_ != Phase::kPlaying) return pos_;
  const double p = pos_ + static_cast<double>(std::max<int64_t>(0, now - pos_at_)) / 1000.0 * options_.speed;
  return duration_ > 0 ? std::min(p, duration_) : p;
}

void YtChannel::Anchor(int64_t now) {
  pos_ = Position(now);
  pos_at_ = now;
}

void YtChannel::SeekTo(double seconds, int64_t now) {
  Emit(YtCommand::Type::kSeek, seconds);
  pos_ = seconds;
  pos_at_ = now;
  seek_guard_until_ = now + kSeekGuardMs;
  seam_out_ = false;
}

void YtChannel::Start(int64_t now, bool fade) {
  want_play_ = true;
  resume_attempts_ = 0;
  if (phase_ == Phase::kError) {
    // Try again with a new player.
    if (loaded_) Emit(YtCommand::Type::kUnload);
    loaded_ = ready_ = false;
    error_ = YtError::kNone;
  }
  if (!loaded_) {
    pos_ = resume_valid_ ? pos_ : options_.start_s;
    pos_at_ = now;
    Emit(YtCommand::Type::kLoad, pos_);
    loaded_ = true;
    ready_ = played_ = pause_sent_ = seam_out_ = false;
    phase_ = Phase::kLoading;
    // Loading takes a moment, so the caller's own fade may be over by the
    // time the player starts: a new player always fades in itself.
    own_.Set(0);
    fade_in_pending_ = true;
    seam_.Set(1);
    sent_volume_ = -1;
    sent_rate_ = 1;
    return;
  }
  if (phase_ == Phase::kEnded) SeekTo(options_.start_s, now);
  const bool paused = pause_sent_ || phase_ == Phase::kPaused || phase_ == Phase::kEnded ||
                      phase_ == Phase::kLoading;
  if (paused) {
    // A player that never played fades in by itself (see above).
    const bool fade_in = fade || !played_;
    fade_in_pending_ = fade_in;
    own_.Set(fade_in ? 0.0f : 1.0f);
    // Before "ready" the play command follows from OnEvent.
    if (ready_) Emit(YtCommand::Type::kPlay);
    pause_sent_ = false;
  } else {
    // Still fading out: back up from where it is.
    own_.To(1, now, fade ? options_.fade_in_ms : 0);
    fade_in_pending_ = false;
  }
  seam_.Set(1);
  seam_out_ = false;
}

void YtChannel::Stop(int64_t now, int fade_ms) {
  want_play_ = false;
  fade_in_pending_ = false;
  if (!loaded_ || pause_sent_) return;
  const bool audible = ready_ && (phase_ == Phase::kPlaying || phase_ == Phase::kBuffering);
  if (!audible || fade_ms <= 0) {
    own_.Set(0);
    FinishStop(now);
    return;
  }
  own_.To(0, now, fade_ms);
}

void YtChannel::FinishStop(int64_t now) {
  Anchor(now);
  resume_valid_ = played_;
  // A player that is not ready yet is simply never told to play.
  if (ready_ && phase_ != Phase::kPaused && phase_ != Phase::kEnded) Emit(YtCommand::Type::kPause);
  pause_sent_ = true;
}

void YtChannel::Unload(int64_t now) {
  if (loaded_) Emit(YtCommand::Type::kUnload);
  PlayerLost(now);
}

void YtChannel::PlayerLost(int64_t now) {
  Anchor(now);
  if (played_) resume_valid_ = true;
  loaded_ = ready_ = played_ = pause_sent_ = fade_in_pending_ = seam_out_ = false;
  if (phase_ != Phase::kError) phase_ = Phase::kIdle;
  sent_volume_ = -1;
}

void YtChannel::Rewind() {
  resume_valid_ = false;
  pos_ = options_.start_s;
}

void YtChannel::SetOptions(const YtOptions& options, int64_t now) {
  const YtOptions old = options_;
  Anchor(now);  // The position so far ran at the old speed.
  options_ = NormalizeYtOptions(options, duration_);
  if (ready_ && options_.speed != sent_rate_) {
    Emit(YtCommand::Type::kRate, options_.speed);
    sent_rate_ = options_.speed;
  }
  // A new A is heard at once (the user is setting the section).
  if (ready_ && want_play_ && options_.loop == YtLoop::kSection &&
      (old.loop != YtLoop::kSection || old.a_s != options_.a_s) &&
      (phase_ == Phase::kPlaying || phase_ == Phase::kBuffering)) {
    SeekTo(options_.a_s, now);
    seam_.Set(1);
  }
  if (!resume_valid_ && !loaded_) pos_ = options_.start_s;
}

void YtChannel::SetLevel(float gain, int64_t now, int glide_ms) {
  level_.To(std::clamp(gain, 0.0f, 1.0f), now, loaded_ && ready_ ? glide_ms : 0);
}

void YtChannel::Fail(YtError error) {
  phase_ = Phase::kError;
  error_ = error;
  want_play_ = false;
  fade_in_pending_ = false;
  own_.Set(0);
}

void YtChannel::OnEvent(const YtEvent& e, int64_t now) {
  if (!loaded_) return;  // A late event of a player that is gone.
  switch (e.type) {
    case YtEvent::Type::kReady:
      if (ready_) return;
      ready_ = true;
      sent_volume_ = -1;
      EmitVolume(now, last_global_);  // Before the first sound.
      if (options_.speed != 1.0) Emit(YtCommand::Type::kRate, options_.speed);
      sent_rate_ = options_.speed;
      if (want_play_) {
        Emit(YtCommand::Type::kPlay);
      } else {
        pause_sent_ = true;
      }
      return;
    case YtEvent::Type::kInfo:
      if (!e.title.empty()) title_ = e.title;
      if (e.duration > 0 && e.duration != duration_) {
        duration_ = e.duration;
        options_ = NormalizeYtOptions(options_, duration_);
      }
      return;
    case YtEvent::Type::kTime:
      if (e.duration > 0 && e.duration != duration_) {
        duration_ = e.duration;
        options_ = NormalizeYtOptions(options_, duration_);
      }
      // A report from before a seek would move the loop point's clock.
      if (now < seek_guard_until_ && std::abs(e.time - pos_) > 2.0) return;
      if (e.time >= 0) {
        pos_ = e.time;
        pos_at_ = now;
      }
      return;
    case YtEvent::Type::kError:
      Fail(YtErrorFromPlayerCode(e.code));
      return;
    case YtEvent::Type::kLoadFailed:
      Fail(YtError::kOffline);
      return;
    case YtEvent::Type::kState:
      break;
  }

  switch (e.code) {
    case kYtPlaying:
      Anchor(now);
      phase_ = Phase::kPlaying;
      played_ = true;
      resume_valid_ = true;
      resume_attempts_ = 0;
      if (!want_play_) {
        // A play command that was already on its way.
        if (pause_sent_) Emit(YtCommand::Type::kPause);
        return;
      }
      if (fade_in_pending_) {
        fade_in_pending_ = false;
        own_.Set(0);
        own_.To(1, now, options_.fade_in_ms);
      }
      return;
    case kYtBuffering:
      Anchor(now);
      if (phase_ != Phase::kError) phase_ = Phase::kBuffering;
      return;
    case kYtPaused:
      Anchor(now);
      phase_ = Phase::kPaused;
      if (want_play_ && !pause_sent_) {
        // Not our pause (the player stopped by itself): ask again a few
        // times, then accept it.
        if (++resume_attempts_ <= kMaxResumeAttempts) {
          Emit(YtCommand::Type::kPlay);
        } else {
          want_play_ = false;
          pause_sent_ = true;
        }
      }
      return;
    case kYtEnded:
      Anchor(now);
      if (!want_play_ || options_.loop == YtLoop::kOff) {
        phase_ = Phase::kEnded;
        if (want_play_) {
          // Played to the end once: done until the user plays it again.
          want_play_ = false;
          pause_sent_ = true;
          resume_valid_ = false;
          pos_ = options_.start_s;
          own_.Set(0);
        }
        return;
      }
      SeekTo(options_.loop == YtLoop::kSection ? options_.a_s : 0, now);
      Emit(YtCommand::Type::kPlay);
      phase_ = Phase::kBuffering;
      if (const int ms = SeamFadeInMs(); ms > 0) {
        seam_.Set(0);
        seam_.To(1, now, ms);
      } else {
        seam_.Set(1);
      }
      return;
    default:  // Unstarted, cued: still loading.
      return;
  }
}

double YtChannel::EndPoint() const {
  if (options_.loop == YtLoop::kSection && options_.b_s > 0) return options_.b_s;
  return duration_;
}

bool YtChannel::SeeksAtEnd() const {
  return options_.loop == YtLoop::kSection && options_.b_s > 0;
}

double YtChannel::MsToEnd(int64_t now) const {
  // Only meaningful while EndPoint() > 0; negative once past it.
  return (EndPoint() - Position(now)) / options_.speed * 1000.0;
}

int YtChannel::SeamFadeOutMs() const {
  if (!options_.fade_loop) return 0;
  const double end = EndPoint();
  if (end <= 0) return 0;
  const double from = options_.loop == YtLoop::kSection ? options_.a_s : 0;
  const double span_ms = std::max(0.0, end - from) / options_.speed * 1000.0;
  return static_cast<int>(std::min<double>(options_.fade_out_ms, span_ms * kMaxSeamShare));
}

int YtChannel::SeamFadeInMs() const {
  if (!options_.fade_loop) return 0;
  const double end = EndPoint();
  const double from = options_.loop == YtLoop::kSection ? options_.a_s : 0;
  // An unknown length (a live stream) cannot loop anyway.
  if (end <= 0) return options_.fade_in_ms;
  const double span_ms = std::max(0.0, end - from) / options_.speed * 1000.0;
  return static_cast<int>(std::min<double>(options_.fade_in_ms, span_ms * kMaxSeamShare));
}

void YtChannel::EmitVolume(int64_t now, float global) {
  if (!ready_) return;
  const double gain = static_cast<double>(level_.At(now)) * own_.At(now) * seam_.At(now) *
                      std::clamp(global, 0.0f, 1.0f);
  // One decimal: finer than the ear, and few enough commands.
  const double volume = std::round(std::clamp(gain, 0.0, 1.0) * 1000.0) / 10.0;
  if (sent_volume_ >= 0 && std::abs(volume - sent_volume_) < 0.05) return;
  sent_volume_ = volume;
  Emit(YtCommand::Type::kVolume, volume);
}

void YtChannel::Tick(int64_t now, float global) {
  last_global_ = global;
  if (!loaded_) return;
  // A fade-out that reached silence ends in a pause.
  if (!want_play_ && !pause_sent_ && !own_.Active(now)) {
    own_.Set(0);
    FinishStop(now);
  }
  if (want_play_ && phase_ == Phase::kPlaying && EndPoint() > 0) {
    const double left = MsToEnd(now);
    const int lead = SeamFadeOutMs();
    if (lead > 0 && !seam_out_ && left <= lead) {
      seam_.To(0, now, static_cast<int>(std::max(0.0, left)));
      seam_out_ = true;
    } else if (seam_out_ && left > lead + 1500) {
      // The end moved away (new options): come back.
      seam_.To(1, now, 300);
      seam_out_ = false;
    }
    if (SeeksAtEnd() && left <= kSeekLeadMs) {
      SeekTo(options_.a_s, now);
      if (const int ms = SeamFadeInMs(); ms > 0) {
        seam_.Set(0);
        seam_.To(1, now, ms);
      } else {
        seam_.Set(1);
      }
    }
  }
  EmitVolume(now, global);
}

int YtChannel::NextWakeMs(int64_t now) const {
  if (!loaded_ || !ready_) return -1;
  if (!want_play_ && !pause_sent_ && !own_.Active(now)) return 0;
  if (level_.Active(now) || own_.Active(now) || seam_.Active(now)) return kRampTickMs;
  if (!want_play_ || phase_ != Phase::kPlaying || EndPoint() <= 0) return -1;
  const double left = MsToEnd(now);
  const int lead = SeamFadeOutMs();
  double next;
  if (lead > 0 && !seam_out_) {
    next = left - lead;  // The fade before the loop point.
  } else if (SeeksAtEnd()) {
    next = left - kSeekLeadMs;  // The seek back to A.
  } else {
    return -1;  // The player's "ended" restarts it.
  }
  // Never sleep long past a position that may have drifted (buffering).
  return static_cast<int>(std::clamp(next, 0.0, 30000.0));
}

}  // namespace veyra::ambient
