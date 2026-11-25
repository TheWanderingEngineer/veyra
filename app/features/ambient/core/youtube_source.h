// A custom ambient source that plays one YouTube video (AMB-006): what the
// user saved about it (the video id, a name, how it loops) and what the
// embedded player may report about it. CEF-free, unit tested
// (tests/unit/ambient_youtube_test.cc).
//
// Covers: AMB-006

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace veyra::ambient {

enum class YtLoop {
  kOff,      // Plays once (from the start offset) and stops.
  kAll,      // The whole video, again from 0:00.
  kSection,  // From A to B, again from A.
};
const char* YtLoopName(YtLoop loop);  // "off" | "all" | "section"
std::optional<YtLoop> ParseYtLoop(std::string_view name);

struct YtOptions {
  YtLoop loop = YtLoop::kAll;
  double start_s = 0;     // Where playback begins.
  double a_s = 0;         // Section loop: start.
  double b_s = 0;         // Section loop: end; 0 = the end of the video.
  double speed = 1.0;     // 0.25..2 in steps of 0.05.
  int fade_in_ms = 1500;  // When the source starts (and after the loop point).
  int fade_out_ms = 1500; // When it is removed (and before the loop point).
  bool fade_loop = true;  // Fade out and in around the loop point / the end.
  bool operator==(const YtOptions&) const = default;
};

constexpr double kMinYtSpeed = 0.25;
constexpr double kMaxYtSpeed = 2.0;
constexpr int kMaxYtFadeMs = 10000;
// A looped section is at least this long.
constexpr double kMinYtSectionSeconds = 1.0;

// Clamps every value to its range (speed to the 0.05 grid, times to 0..48 h
// and, when |duration_s| is known (> 0), to the video; B after A; a start
// offset at or after B moves to A).
YtOptions NormalizeYtOptions(YtOptions options, double duration_s);

// "loop=all;start=0;a=0;b=0;speed=1.00;fi=1500;fo=1500;fl=1". Parsing is
// lenient about missing keys (defaults) and strict about malformed ones.
std::string SerializeYtOptions(const YtOptions& options);
std::optional<YtOptions> ParseYtOptions(std::string_view text);

struct YtSource {
  int64_t id = 0;
  std::string video_id;
  std::string name;       // The user's name for it (the video title at first).
  std::string title;      // The video's title as the player reported it.
  double duration_s = 0;  // 0: unknown or a live stream.
  YtOptions options;
  std::string thumb;      // "data:image/jpeg;base64,..." or empty.
};

constexpr size_t kMaxYtSources = 50;
constexpr size_t kMaxYtTitleBytes = 200;
constexpr size_t kMaxYtThumbBytes = 48 * 1024;  // Of the data URL.

// Why a source cannot play.
enum class YtError {
  kNone,
  kInvalid,        // Player error 2: not a video id.
  kPlayback,       // Player error 5: the HTML5 player failed.
  kUnavailable,    // 100: removed or private.
  kEmbedDisabled,  // 101 / 150: the owner does not allow embedding.
  kConfig,         // 153: the player refused the embedding page.
  kOffline,        // The player page did not load.
  kTimeout,        // The player did not answer in time.
  kUnknown,
};
YtError YtErrorFromPlayerCode(int code);
// A short stable name for the bridge ("" for kNone): "invalid", "playback",
// "unavailable", "embed-disabled", "config", "offline", "timeout", "error".
const char* YtErrorName(YtError error);
// One sentence for the user.
const char* YtErrorMessage(YtError error);

// The player's states (IFrame Player API).
constexpr int kYtUnstarted = -1;
constexpr int kYtEnded = 0;
constexpr int kYtPlaying = 1;
constexpr int kYtPaused = 2;
constexpr int kYtBuffering = 3;
constexpr int kYtCued = 5;

}  // namespace veyra::ambient
