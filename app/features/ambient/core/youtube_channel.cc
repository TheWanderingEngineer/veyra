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
// The volume is sent once more this long after the player started playing.
constexpr int kResendMs = 1000;
// The player's report of its volume counts once this long has passed since
// the last volume was sent (the page sends its reports a moment late).
constexpr int kReportSettleMs = 600;
// A reported volume that differs from what was sent (whole numbers both) is
// sent again, at most this many times in a row.
constexpr double kVolumeSlack = 0.5;
constexpr int kMaxMismatches = 5;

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
    seek_pending_ = false;  // The new player is created there.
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
    player_volume_ = -1;
    player_muted_ = false;
    resend_at_ = 0;
    unmute_pending_ = false;
    mismatches_ = 0;
    sent_rate_ = 1;
    return;
  }
  const bool paused = pause_sent_ || phase_ == Phase::kPaused || phase_ == Phase::kEnded ||
                      phase_ == Phase::kLoading;
  if (seek_pending_ && ready_) {
    seek_pending_ = false;
    SeekTo(pos_, now);  // Where the user moved it while it was paused.
  } else if (phase_ == Phase::kEnded) {
    SeekTo(options_.start_s, now);
  }
  // Whatever the player did with volumes it got while paused: it gets the
  // volume again with the next Tick (see OnEvent "playing" too).
  sent_volume_ = -1;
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
  player_volume_ = -1;
  player_muted_ = false;
  resend_at_ = 0;
  unmute_pending_ = false;
  mismatches_ = 0;
}

void YtChannel::Rewind() {
  if (seek_pending_) return;  // The user chose where it goes on.
  resume_valid_ = false;
  pos_ = options_.start_s;
}

double YtChannel::ClampSeek(double seconds) const {
  const bool section = options_.loop == YtLoop::kSection;
  const double lo = section ? options_.a_s : 0.0;
  double hi = section && options_.b_s > 0 ? options_.b_s : duration_;
  if (hi > 0) hi = std::max(lo, hi - kSeekEndMarginS);
  const double s = std::isfinite(seconds) ? seconds : lo;
  return hi > 0 ? std::clamp(s, lo, hi) : std::max(lo, s);
}

double YtChannel::Seek(double seconds, int64_t now) {
  const double to = ClampSeek(seconds);
  if (loaded_ && ready_ && want_play_ && phase_ != Phase::kEnded && phase_ != Phase::kError) {
    seek_pending_ = false;
    SeekTo(to, now);
    // Out of a fade around the loop point, if it was in one.
    seam_.To(1, now, std::min(300, SeamFadeInMs()));
    return to;
  }
  // Paused, ended, starting or without a player: it continues there. A
  // player that is not ready yet gets the seek with "ready" (or the next
  // Start); one that does not exist is created there.
  pos_ = to;
  pos_at_ = now;
  resume_valid_ = true;
  seek_pending_ = true;
  return to;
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
  if (seek_pending_) pos_ = ClampSeek(pos_);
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
        if (seek_pending_) {
          seek_pending_ = false;
          SeekTo(pos_, now);  // Moved while the player was loading.
        }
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
      // A report from before a seek would move the loop point's clock; one
      // of a paused player would undo where the user moved it.
      if (now < seek_guard_until_ && std::abs(e.time - pos_) > 2.0) return;
      if (seek_pending_) return;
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
    case YtEvent::Type::kVolume: {
      player_volume_ = e.time;
      player_muted_ = e.code != 0;
      // Only once the player had time to apply what was sent last.
      if (!ready_ || !want_play_ || sent_volume_ < 0 || now - sent_volume_at_ < kReportSettleMs) return;
      const bool lost = (player_muted_ && sent_volume_ > 0) ||
                        std::abs(player_volume_ - sent_volume_) > kVolumeSlack;
      if (!lost) {
        mismatches_ = 0;
      } else if (++mismatches_ <= kMaxMismatches) {
        // It lost its volume or muted itself: send it again (next Tick).
        unmute_pending_ = unmute_pending_ || player_muted_;
        sent_volume_ = -1;
      }
      return;
    }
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
      // Volumes sent while it was paused or starting may not have stuck: the
      // volume again now (with the next Tick) and once more in a moment.
      // ("unMute" only if it says it is muted: YouTube's unMute raises a low
      // volume to 5 first.)
      sent_volume_ = -1;
      resend_at_ = now + kResendMs;
      mismatches_ = 0;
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
  // Whole numbers: YouTube's player keeps only those (it drops the
  // fraction, so 0.6 would be silence). A source that is to be heard at
  // all gets at least 1, the quietest the player can be.
  gain_ = std::clamp(gain, 0.0, 1.0);
  double volume = std::round(gain_ * 100.0);
  if (volume < 1 && gain_ > 0) volume = 1;
  if (unmute_pending_) {
    unmute_pending_ = false;
    Emit(YtCommand::Type::kUnmute);
  } else if (sent_volume_ >= 0 && volume == sent_volume_) {
    return;
  }
  sent_volume_ = volume;
  sent_volume_at_ = now;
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
  if (resend_at_ && now >= resend_at_) {
    resend_at_ = 0;
    if (want_play_) sent_volume_ = -1;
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
  // The volume is to be sent (again).
  if (sent_volume_ < 0 || unmute_pending_) return 0;
  const int loop = LoopWakeMs(now);
  if (!resend_at_ || !want_play_) return loop;
  const int resend = static_cast<int>(std::max<int64_t>(0, resend_at_ - now));
  return loop < 0 ? resend : std::min(loop, resend);
}

int YtChannel::LoopWakeMs(int64_t now) const {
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
