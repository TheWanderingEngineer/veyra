#include "app/features/ambient/core/youtube_source.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "app/features/ambient/core/youtube_url.h"

namespace veyra::ambient {

namespace {

double ClampSeconds(double v, double max) {
  if (!(v >= 0)) return 0;  // NaN too.
  return std::min(v, max);
}

// Seconds with millisecond precision, without trailing zeros ("12.5", "90").
std::string Seconds(double v) {
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%.3f", v);
  std::string s = buf;
  while (!s.empty() && s.back() == '0') s.pop_back();
  if (!s.empty() && s.back() == '.') s.pop_back();
  return s.empty() ? "0" : s;
}

std::optional<double> ParseDouble(std::string_view s) {
  if (s.empty() || s.size() > 24) return std::nullopt;
  for (char c : s) {
    if (!((c >= '0' && c <= '9') || c == '.')) return std::nullopt;
  }
  const std::string copy(s);
  char* end = nullptr;
  const double v = std::strtod(copy.c_str(), &end);
  if (end != copy.c_str() + copy.size() || !std::isfinite(v)) return std::nullopt;
  return v;
}

}  // namespace

const char* YtLoopName(YtLoop loop) {
  switch (loop) {
    case YtLoop::kOff:
      return "off";
    case YtLoop::kAll:
      return "all";
    case YtLoop::kSection:
      return "section";
  }
  return "all";
}

std::optional<YtLoop> ParseYtLoop(std::string_view name) {
  if (name == "off") return YtLoop::kOff;
  if (name == "all") return YtLoop::kAll;
  if (name == "section") return YtLoop::kSection;
  return std::nullopt;
}

YtOptions NormalizeYtOptions(YtOptions o, double duration_s) {
  const double max = duration_s > 0 ? std::min(duration_s, kMaxYoutubeSeconds) : kMaxYoutubeSeconds;
  o.speed = std::isfinite(o.speed) ? std::clamp(o.speed, kMinYtSpeed, kMaxYtSpeed) : 1.0;
  o.speed = std::round(o.speed * 20.0) / 20.0;
  o.fade_in_ms = std::clamp(o.fade_in_ms, 0, kMaxYtFadeMs);
  o.fade_out_ms = std::clamp(o.fade_out_ms, 0, kMaxYtFadeMs);
  o.start_s = ClampSeconds(o.start_s, max);
  o.a_s = ClampSeconds(o.a_s, max);
  o.b_s = ClampSeconds(o.b_s, max);
  if (duration_s > 0) {
    // Nothing starts in the last second of the video.
    const double last = std::max(0.0, duration_s - kMinYtSectionSeconds);
    o.start_s = std::min(o.start_s, last);
    o.a_s = std::min(o.a_s, last);
    // B at the very end is "the end of the video".
    if (o.b_s >= duration_s) o.b_s = 0;
  }
  if (o.b_s > 0 && o.b_s < o.a_s + kMinYtSectionSeconds) o.b_s = o.a_s + kMinYtSectionSeconds;
  if (o.loop == YtLoop::kSection) {
    // A start offset behind the section would never reach B.
    if (o.b_s > 0 && o.start_s >= o.b_s) o.start_s = o.a_s;
  }
  return o;
}

std::string SerializeYtOptions(const YtOptions& o) {
  char speed[16];
  std::snprintf(speed, sizeof(speed), "%.2f", o.speed);
  return std::string("loop=") + YtLoopName(o.loop) + ";start=" + Seconds(o.start_s) + ";a=" +
         Seconds(o.a_s) + ";b=" + Seconds(o.b_s) + ";speed=" + speed +
         ";fi=" + std::to_string(o.fade_in_ms) + ";fo=" + std::to_string(o.fade_out_ms) +
         ";fl=" + (o.fade_loop ? "1" : "0");
}

std::optional<YtOptions> ParseYtOptions(std::string_view text) {
  if (text.size() > 256) return std::nullopt;
  YtOptions o;
  while (!text.empty()) {
    const size_t semi = text.find(';');
    const std::string_view part = text.substr(0, semi);
    text = semi == std::string_view::npos ? std::string_view() : text.substr(semi + 1);
    if (part.empty()) continue;
    const size_t eq = part.find('=');
    if (eq == std::string_view::npos) return std::nullopt;
    const std::string_view key = part.substr(0, eq);
    const std::string_view value = part.substr(eq + 1);
    if (key == "loop") {
      const std::optional<YtLoop> loop = ParseYtLoop(value);
      if (!loop) return std::nullopt;
      o.loop = *loop;
      continue;
    }
    const std::optional<double> number = ParseDouble(value);
    if (!number) return std::nullopt;
    if (key == "start") {
      o.start_s = *number;
    } else if (key == "a") {
      o.a_s = *number;
    } else if (key == "b") {
      o.b_s = *number;
    } else if (key == "speed") {
      o.speed = *number;
    } else if (key == "fi") {
      o.fade_in_ms = static_cast<int>(std::min(*number, 1e6));
    } else if (key == "fo") {
      o.fade_out_ms = static_cast<int>(std::min(*number, 1e6));
    } else if (key == "fl") {
      o.fade_loop = *number != 0;
    }
    // Unknown keys (a newer build's): ignored.
  }
  return NormalizeYtOptions(o, 0);
}

YtError YtErrorFromPlayerCode(int code) {
  switch (code) {
    case 2:
      return YtError::kInvalid;
    case 5:
      return YtError::kPlayback;
    case 100:
      return YtError::kUnavailable;
    case 101:
    case 150:
      return YtError::kEmbedDisabled;
    case 153:
      return YtError::kConfig;
    default:
      return YtError::kUnknown;
  }
}

const char* YtErrorName(YtError error) {
  switch (error) {
    case YtError::kNone:
      return "";
    case YtError::kInvalid:
      return "invalid";
    case YtError::kPlayback:
      return "playback";
    case YtError::kUnavailable:
      return "unavailable";
    case YtError::kEmbedDisabled:
      return "embed-disabled";
    case YtError::kConfig:
      return "config";
    case YtError::kOffline:
      return "offline";
    case YtError::kTimeout:
      return "timeout";
    case YtError::kUnknown:
      return "error";
  }
  return "error";
}

const char* YtErrorMessage(YtError error) {
  switch (error) {
    case YtError::kNone:
      return "";
    case YtError::kInvalid:
      return "YouTube does not know this video.";
    case YtError::kPlayback:
      return "YouTube's player could not play this video.";
    case YtError::kUnavailable:
      return "This video is not available (removed or private).";
    case YtError::kEmbedDisabled:
      return "The owner of this video does not allow playing it outside YouTube.";
    case YtError::kConfig:
      return "YouTube's player refused to start here.";
    case YtError::kOffline:
      return "YouTube could not be reached. Check your connection.";
    case YtError::kTimeout:
      return "YouTube's player did not answer in time.";
    case YtError::kUnknown:
      return "YouTube's player reported an error.";
  }
  return "";
}

}  // namespace veyra::ambient
