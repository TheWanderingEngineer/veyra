// The ambient player's data model (AMB-004, AMB-007, AMB-008): mixes and
// their text form, the built-in presets, the player settings with their
// validation, and the auto-ducking state machine. CEF-free, unit tested
// (tests/unit/ambient_model_test.cc).
//
// Covers: AMB-004, AMB-007, AMB-008

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::ambient {

// One sound of a mix and its slider position (0..1, perceptual taper).
struct MixLayer {
  std::string sound;
  float volume = 0.5f;
  bool operator==(const MixLayer&) const = default;
};

// One custom YouTube source of a mix (AMB-006, core/youtube_source.h): the
// saved source's id, its slider position, and whether it is muted or solo
// (while any source is solo, only solo sources are heard: every other
// source and every generated sound is silent).
struct YtLayer {
  int64_t source = 0;
  float volume = 0.5f;
  bool muted = false;
  bool solo = false;
  bool operator==(const YtLayer&) const = default;
};

struct Mix {
  std::vector<MixLayer> layers;  // Unique sounds, volume > 0.
  std::vector<YtLayer> yt;       // Unique sources, volume > 0.
  float master = 0.8f;           // 0..1 slider.
  bool operator==(const Mix&) const = default;
  bool empty() const { return layers.empty() && yt.empty(); }
  // Some YouTube source is solo.
  bool solo() const;
  // The generated sounds that are heard: none while a source is solo.
  Mix Native() const;
  // The gain of a YouTube layer before the master volume (0 when muted or
  // silenced by another layer's solo): the slider's square, like the sounds.
  float YtGain(const YtLayer& layer) const;
};

constexpr size_t kMaxLayers = 8;
// YouTube sources playing at once (each is a video player).
constexpr size_t kMaxYtLayers = 3;
constexpr size_t kMaxMixNameBytes = 60;
constexpr size_t kMaxSavedMixes = 50;

// "master=0.80;rain=0.60;wind=0.30" (volumes with two decimals). YouTube
// layers follow as "yt:<id>=0.50", with "yt:<id>:m=1" when muted and
// "yt:<id>:s=1" when solo.
std::string SerializeMix(const Mix& mix);
// Parses SerializeMix output. Unknown sounds, duplicates, volumes <= 0 and
// layers past kMaxLayers / kMaxYtLayers are dropped; volumes are clamped to
// 0..1. Null if the text is malformed.
std::optional<Mix> ParseMix(std::string_view text);
// Cleans a mix built from bridge input the same way.
Mix NormalizeMix(Mix mix);
// |mix| without the YouTube layers whose source |known| does not accept
// (deleted sources).
template <typename Known>
Mix KeepKnownYtLayers(Mix mix, Known known) {
  std::erase_if(mix.yt, [&](const YtLayer& l) { return !known(l.source); });
  return mix;
}

// Built-in presets, in display order.
struct Preset {
  std::string id;    // "focus", "rainy-night", ...
  std::string name;  // "Focus", "Rainy night", ...
  Mix mix;
};
const std::vector<Preset>& Presets();
const Preset* FindPreset(std::string_view id);

// A mix name as stored: trimmed, control characters removed, at most
// kMaxMixNameBytes bytes (whole UTF-8 characters). Empty if nothing is left.
std::string CleanMixName(std::string_view name);
// The same cleaning with another limit (video titles).
std::string CleanLabel(std::string_view text, size_t max_bytes);

// ---------------------------------------------------------------------------
// Settings (prefs "ambient.*", per profile).

enum class DuckMode { kDuck, kPause, kIgnore };
const char* DuckModeName(DuckMode mode);
std::optional<DuckMode> ParseDuckMode(std::string_view name);

struct Settings {
  bool show_button = true;      // ambient.showButton
  std::string default_mix = "focus";  // ambient.defaultMix: preset id or "mix:<id>"
  bool start_on_launch = false;  // ambient.startOnLaunch
  DuckMode duck_mode = DuckMode::kDuck;  // ambient.duckMode
  int duck_level = 20;           // ambient.duckLevel, percent 0..80
  int fade_in_ms = 2000;         // ambient.fadeInMs, 0..10000
  int fade_out_ms = 1500;        // ambient.fadeOutMs, 0..10000
  int timer_fade_sec = 30;       // ambient.timerFadeSec, 5..300
};

constexpr int kMaxDuckLevel = 80;
constexpr int kMaxFadeMs = 10000;
constexpr int kMinTimerFadeSec = 5;
constexpr int kMaxTimerFadeSec = 300;
constexpr int kMaxTimerMinutes = 720;

// "focus" (a preset) or "mix:12" (a saved mix id > 0).
bool IsValidDefaultMix(std::string_view value);

// ---------------------------------------------------------------------------
// Auto-ducking (AMB-008): what the player does when tabs start or stop
// playing sound. Fed with "some tab plays audible sound" (TAB-005: playing,
// unmuted media, kept for 2 s after it stops) and the player's own state.
class Ducker {
 public:
  enum class Action {
    kNone,
    kGain,    // Move the ducking gain to gain().
    kPause,   // Pause the player (pause mode).
    kResume,  // Resume what the pause mode paused.
  };

  // Mode or level changed. Returns what to do now.
  Action Configure(DuckMode mode, int level_percent, bool playing);
  // Whether some tab plays audible sound now.
  Action SetOtherAudio(bool audible, bool playing);
  // The user pressed play or pause, or the player stopped by itself (timer):
  // whatever ducking paused is the user's now (no automatic resume).
  void OnUserAction();

  float gain() const { return gain_; }
  bool other_audio() const { return audible_; }
  // The player is paused because a tab plays sound (pause mode).
  bool paused_by_ducking() const { return paused_; }
  // The ducking gain is lowered right now (duck mode and a tab plays sound).
  bool ducked() const { return gain_ < 1.0f; }

 private:
  Action Update(bool playing);
  DuckMode mode_ = DuckMode::kDuck;
  float level_ = 0.2f;
  bool audible_ = false;
  bool paused_ = false;
  float gain_ = 1.0f;
};

// Ramp durations of the ducking gain (ms): down quickly, up gently.
constexpr int kDuckDownMs = 600;
constexpr int kDuckUpMs = 1800;

// ---------------------------------------------------------------------------
// Sleep timer (AMB-007).

struct TimerPlan {
  int64_t fade_start_ms = 0;  // When the fade-out begins (monotonic ms).
  int64_t end_ms = 0;         // When the player is silent and stops.
  int fade_ms = 0;
};
// A timer started at |now_ms| for |duration_ms| that fades out over the last
// |fade_ms| (shortened to the duration if that is shorter).
TimerPlan PlanTimer(int64_t now_ms, int64_t duration_ms, int fade_ms);

}  // namespace veyra::ambient
