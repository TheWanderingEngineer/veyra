// One YouTube source while it is part of the playing mix (AMB-006): the
// state machine between what the user wants (play, stop, a volume, loop
// options) and YouTube's embedded player, which only understands the IFrame
// Player API's commands and reports its state and position now and then.
//
// The channel never talks to a browser. It is fed player events and the
// clock, and hands out the commands to send (TakeCommands); the CEF glue
// (app/features/ambient/ambient_youtube.cc) relays both ways. That keeps
// the looping, fading and volume logic testable without a network
// (tests/unit/ambient_youtube_test.cc):
//
//   - loop: the whole video (restart when the player reports "ended"), or a
//     section A-B (seek to A when the position, extrapolated from the last
//     report and the playback speed, reaches B);
//   - fades: in when the source starts playing, out before it is paused,
//     and optionally out/in around the loop point (a single player cannot
//     crossfade with itself);
//   - volume: the layer's gain x the channel's own fades x the gain shared
//     by every source (master fade, sleep timer, ducking), sent as the
//     player's 0..100 volume (whole numbers: the player drops fractions)
//     whenever it changes, and at once (the owner ticks the channel after
//     every change, not only while something fades). What was sent while
//     the player was paused or still starting is not relied on: whenever it
//     starts playing the volume is sent again (and once more a second
//     later), and what the player reports as its volume and mute is checked
//     against what was sent ("unMute" if it muted itself).
//
// Time is the owner's monotonic clock in ms. CEF-free.
//
// Covers: AMB-006, AMB-007, AMB-008

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "app/features/ambient/core/youtube_source.h"

namespace veyra::ambient {

// A value gliding to a target along an S-curve.
class YtRamp {
 public:
  explicit YtRamp(float value = 0) : from_(value), to_(value) {}
  void Set(float value);
  // From the value it has at |now|.
  void To(float target, int64_t now, int ms);
  float At(int64_t now) const;
  bool Active(int64_t now) const { return ms_ > 0 && now < t0_ + ms_; }
  float target() const { return to_; }

 private:
  float from_;
  float to_;
  int64_t t0_ = 0;
  int ms_ = 0;
};

struct YtCommand {
  enum class Type {
    kLoad,    // Create the player for video_id, cued at |value| seconds.
    kPlay,
    kPause,
    kSeek,    // To |value| seconds.
    kVolume,  // |value| 0..100.
    kRate,    // |value| playback speed.
    kUnload,  // Destroy the player.
    kUnmute,  // Turn the player's own mute off.
  };
  Type type = Type::kPlay;
  std::string video_id;
  double value = 0;
  bool operator==(const YtCommand&) const = default;
};

struct YtEvent {
  enum class Type {
    kReady,       // The player answers commands.
    kState,       // |code|: kYtPlaying, ...
    kTime,        // |time|, |duration| (0: unknown).
    kInfo,        // |title|, |duration|.
    kError,       // |code|: the player's error code.
    kLoadFailed,  // The player page did not load (offline).
    kVolume,      // What the player says its volume is: |time| 0..100, |code| 1 if muted.
  };
  Type type = Type::kState;
  int code = 0;
  double time = 0;
  double duration = 0;
  std::string title;
};

class YtChannel {
 public:
  enum class Phase { kIdle, kLoading, kPlaying, kBuffering, kPaused, kEnded, kError };
  static const char* PhaseName(Phase phase);

  // How often Tick wants to run while something glides.
  static constexpr int kRampTickMs = 40;
  // The layer volume glides this long after a change (a dragged slider).
  static constexpr int kLevelGlideMs = 120;

  YtChannel(std::string video_id, const YtOptions& options, double duration_s);

  // The user's intent. Start: play (a new player is created if there is
  // none; it continues where it stopped). |fade|: fade in with the source's
  // own fade (false when the caller fades everything in itself). Stop:
  // fade out over |fade_ms|, then pause.
  void Start(int64_t now, bool fade);
  void Stop(int64_t now, int fade_ms);
  // Destroys the player (after Stop finished, or at once). The position is
  // remembered for the next Start.
  void Unload(int64_t now);
  // The browser hosting the player is gone: like Unload, without a command.
  void PlayerLost(int64_t now);
  // The next Start begins at the start offset again.
  void Rewind();
  // Gives up with |error| (a player that never started, a host that keeps
  // dying).
  void Abort(YtError error) { Fail(error); }

  // Jumps to |seconds|, clamped by ClampSeek. A playing source seeks at
  // once; a paused, ended or not yet loaded one continues there when it
  // plays. Returns where it went.
  double Seek(double seconds, int64_t now);
  // Where a seek to |seconds| lands: inside A..B while the loop is a
  // section (seeking never turns the loop off), else inside the video, and
  // at least kSeekEndMarginS before the end (so a seek is heard).
  double ClampSeek(double seconds) const;
  static constexpr double kSeekEndMarginS = 0.5;

  void SetOptions(const YtOptions& options, int64_t now);
  // The layer's gain (0..1, already including mute and solo).
  void SetLevel(float gain, int64_t now, int glide_ms = kLevelGlideMs);

  void OnEvent(const YtEvent& event, int64_t now);
  // Advances fades and the loop. |global|: the gain shared by every source
  // (0..1).
  void Tick(int64_t now, float global);
  // Ms until Tick should run again (0: now), or -1 if only an event can
  // change anything.
  int NextWakeMs(int64_t now) const;
  std::vector<YtCommand> TakeCommands();

  const std::string& video_id() const { return video_id_; }
  const YtOptions& options() const { return options_; }
  Phase phase() const { return phase_; }
  bool wants_play() const { return want_play_; }
  // A player exists (created, maybe still loading).
  bool loaded() const { return loaded_; }
  // Waiting for a new player to play for the first time (Chromium defers
  // media in a page that was never visible: the host must be shown).
  bool starting() const { return loaded_ && want_play_ && !played_; }
  // Stop() finished: paused and silent.
  bool stopped() const { return !want_play_ && (!loaded_ || pause_sent_); }
  double Position(int64_t now) const;
  double duration() const { return duration_; }
  const std::string& title() const { return title_; }
  YtError error() const { return error_; }
  // The volume last sent to the player (0..100, whole numbers), -1 before
  // the first; |gain| the exact gain it stands for (0..1).
  double sent_volume() const { return sent_volume_; }
  double gain() const { return gain_; }
  // What the player last said its volume is (0..100, -1: not said yet) and
  // whether its own mute is on.
  double player_volume() const { return player_volume_; }
  bool player_muted() const { return player_muted_; }

 private:
  void Emit(YtCommand::Type type, double value = 0);
  void Anchor(int64_t now);
  void SeekTo(double seconds, int64_t now);
  void FinishStop(int64_t now);
  void Fail(YtError error);
  void EmitVolume(int64_t now, float global);
  // NextWakeMs for the fades and the loop point.
  int LoopWakeMs(int64_t now) const;
  // Where the playing stretch ends (B, or the video's end), 0 if unknown.
  double EndPoint() const;
  // Real time until EndPoint at the current speed, or -1.
  double MsToEnd(int64_t now) const;
  int SeamFadeOutMs() const;
  int SeamFadeInMs() const;
  // True if reaching EndPoint needs a seek (a section that ends before the
  // video does); otherwise the player's "ended" restarts it.
  bool SeeksAtEnd() const;

  const std::string video_id_;
  YtOptions options_;
  double duration_ = 0;
  std::string title_;

  Phase phase_ = Phase::kIdle;
  bool want_play_ = false;
  bool loaded_ = false;
  bool ready_ = false;
  bool played_ = false;       // This player reached "playing" once.
  bool pause_sent_ = false;
  bool fade_in_pending_ = false;
  bool seam_out_ = false;     // Fading out before the loop point.
  bool resume_valid_ = false; // pos_ is where to continue.
  int resume_attempts_ = 0;
  double pos_ = 0;            // Position at pos_at_.
  int64_t pos_at_ = 0;
  int64_t seek_guard_until_ = 0;
  YtRamp level_{0};
  YtRamp own_{0};
  YtRamp seam_{1};
  float last_global_ = 1;
  // The volume last sent; -1 forces the next EmitVolume to send it.
  double sent_volume_ = -1;
  double gain_ = 0;
  int64_t sent_volume_at_ = 0;
  // The volume is sent once more this long after the player started
  // playing (0: not planned); "unMute" goes with the next volume.
  int64_t resend_at_ = 0;
  bool unmute_pending_ = false;
  // Reports of the player that did not match what was sent, in a row.
  int mismatches_ = 0;
  double player_volume_ = -1;
  bool player_muted_ = false;
  bool seek_pending_ = false;  // pos_ is where the user wants it to continue.
  double sent_rate_ = 1;
  YtError error_ = YtError::kNone;
  std::vector<YtCommand> commands_;
};

}  // namespace veyra::ambient
