// YouTube links for custom ambient sources (AMB-006): which video a pasted
// link names and where it starts. Only the link is read here: nothing is
// fetched, and no stream is ever downloaded (the video plays in YouTube's own
// embedded player, app/features/ambient/youtube_host.h). CEF-free, unit
// tested (tests/unit/ambient_youtube_test.cc).
//
// Covers: AMB-006

#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace veyra::ambient {

// Longest start time accepted from a link or an option (48 h).
constexpr double kMaxYoutubeSeconds = 48 * 3600.0;
constexpr size_t kMaxYoutubeUrlBytes = 2048;

struct YoutubeLink {
  std::string video_id;  // 11 characters of [A-Za-z0-9_-].
  double start_s = 0;    // From t= / start= (0: the beginning).
  bool operator==(const YoutubeLink&) const = default;
};

// Exactly 11 characters of [A-Za-z0-9_-].
bool IsValidYoutubeId(std::string_view id);

// A link to one video on youtube.com (www., m., music.), youtu.be or
// youtube-nocookie.com: /watch?v=<id>, youtu.be/<id>, /shorts/<id>,
// /embed/<id>, /live/<id>, /v/<id>, with or without "https://", with an
// optional start (t=90, t=1m30s, start=90, #t=90). Null for anything else:
// other hosts (including look-alikes such as youtube.com.example), other
// schemes, links with a user name or port, playlists and channels without a
// video, malformed ids.
std::optional<YoutubeLink> ParseYoutubeUrl(std::string_view text);

// "90", "90s", "1m30s", "1h2m3s" (YouTube's t= forms) -> seconds. Null if
// malformed or longer than kMaxYoutubeSeconds.
std::optional<double> ParseYoutubeTime(std::string_view text);

// The embedded player's page for a video (youtube-nocookie.com: no cookies
// until playback), with the IFrame Player API enabled and the player's own
// controls, keyboard handling, full screen and annotations off. |origin| is
// the embedding page's origin (the API only talks to it), |widget_id| tells
// several players of one page apart, |start_s| the first position.
std::string YoutubeEmbedUrl(std::string_view video_id, std::string_view origin, int widget_id,
                            double start_s);
// The widget id of an embed URL made by YoutubeEmbedUrl (0 if none).
int YoutubeWidgetIdOfEmbedUrl(std::string_view url);

// The small poster image of a video (120x90 JPEG, no key, no cookies).
std::string YoutubeThumbnailUrl(std::string_view video_id);
// The video's page, for "Open on YouTube".
std::string YoutubeWatchUrl(std::string_view video_id);

inline constexpr char kYoutubeEmbedOrigin[] = "https://www.youtube-nocookie.com";

}  // namespace veyra::ambient
