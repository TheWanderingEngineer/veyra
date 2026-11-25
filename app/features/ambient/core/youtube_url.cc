#include "app/features/ambient/core/youtube_url.h"

#include <cmath>
#include <cstdio>

namespace veyra::ambient {

namespace {

char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool IsDigit(char c) { return c >= '0' && c <= '9'; }

bool StartsWithNoCase(std::string_view s, std::string_view prefix) {
  if (s.size() < prefix.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i) {
    if (Lower(s[i]) != prefix[i]) return false;
  }
  return true;
}

std::string_view Trim(std::string_view s) {
  auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
  while (!s.empty() && space(s.front())) s.remove_prefix(1);
  while (!s.empty() && space(s.back())) s.remove_suffix(1);
  return s;
}

enum class Site { kNone, kYoutube, kShort };

Site SiteOfHost(std::string host) {
  for (char& c : host) c = Lower(c);
  if (!host.empty() && host.back() == '.') host.pop_back();
  for (const char* h : {"youtube.com", "www.youtube.com", "m.youtube.com", "music.youtube.com",
                        "youtube-nocookie.com", "www.youtube-nocookie.com"}) {
    if (host == h) return Site::kYoutube;
  }
  if (host == "youtu.be" || host == "www.youtu.be") return Site::kShort;
  return Site::kNone;
}

// The value of |key| in "a=1&b=2" (the first one), or null.
std::optional<std::string_view> QueryValue(std::string_view query, std::string_view key) {
  while (!query.empty()) {
    const size_t amp = query.find('&');
    const std::string_view part = query.substr(0, amp);
    query = amp == std::string_view::npos ? std::string_view() : query.substr(amp + 1);
    const size_t eq = part.find('=');
    if (part.substr(0, eq) != key) continue;
    return eq == std::string_view::npos ? std::string_view() : part.substr(eq + 1);
  }
  return std::nullopt;
}

}  // namespace

bool IsValidYoutubeId(std::string_view id) {
  if (id.size() != 11) return false;
  for (char c : id) {
    const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || IsDigit(c) || c == '_' || c == '-';
    if (!ok) return false;
  }
  return true;
}

std::optional<double> ParseYoutubeTime(std::string_view text) {
  if (text.empty() || text.size() > 16) return std::nullopt;
  double total = 0;
  double number = 0;
  int digits = 0;
  int last_unit = 0;  // 1 h, 2 m, 3 s: units must appear in this order, once.
  for (char c : text) {
    if (IsDigit(c)) {
      number = number * 10 + (c - '0');
      if (++digits > 7) return std::nullopt;
      continue;
    }
    const char u = Lower(c);
    const int unit = u == 'h' ? 1 : u == 'm' ? 2 : u == 's' ? 3 : 0;
    if (!unit || !digits || unit <= last_unit) return std::nullopt;
    total += number * (unit == 1 ? 3600 : unit == 2 ? 60 : 1);
    last_unit = unit;
    number = 0;
    digits = 0;
  }
  if (digits) {
    // A bare number is seconds; a trailing one after a unit ("1m30") too.
    if (last_unit == 3) return std::nullopt;
    total += number;
  }
  if (total > kMaxYoutubeSeconds) return std::nullopt;
  return total;
}

std::optional<YoutubeLink> ParseYoutubeUrl(std::string_view text) {
  text = Trim(text);
  if (text.empty() || text.size() > kMaxYoutubeUrlBytes) return std::nullopt;
  for (char c : text) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u <= 0x20 || u == 0x7f || c == '\\' || c == '"' || c == '<' || c == '>') return std::nullopt;
  }
  if (StartsWithNoCase(text, "https://")) {
    text.remove_prefix(8);
  } else if (StartsWithNoCase(text, "http://")) {
    text.remove_prefix(7);
  } else if (text.find("://") != std::string_view::npos || text.front() == '/') {
    return std::nullopt;  // Another scheme, or no host.
  }

  // authority / path ? query # fragment
  std::string_view fragment;
  if (const size_t hash = text.find('#'); hash != std::string_view::npos) {
    fragment = text.substr(hash + 1);
    text = text.substr(0, hash);
  }
  std::string_view query;
  if (const size_t q = text.find('?'); q != std::string_view::npos) {
    query = text.substr(q + 1);
    text = text.substr(0, q);
  }
  const size_t slash = text.find('/');
  const std::string_view authority = text.substr(0, slash);
  std::string_view path = slash == std::string_view::npos ? std::string_view() : text.substr(slash);
  // No user names ("youtube.com@evil.example") and no ports.
  if (authority.empty() || authority.find('@') != std::string_view::npos ||
      authority.find(':') != std::string_view::npos) {
    return std::nullopt;
  }
  const Site site = SiteOfHost(std::string(authority));
  if (site == Site::kNone) return std::nullopt;

  // The first path segment after |prefix| ("/shorts/<id>/..." -> <id>).
  auto segment_after = [&](std::string_view prefix) -> std::optional<std::string_view> {
    if (path.substr(0, prefix.size()) != prefix) return std::nullopt;
    std::string_view rest = path.substr(prefix.size());
    return rest.substr(0, rest.find('/'));
  };

  std::string_view id;
  if (site == Site::kShort) {
    id = segment_after("/").value_or(std::string_view());
  } else if (path == "/watch" || path == "/watch/") {
    id = QueryValue(query, "v").value_or(std::string_view());
  } else {
    for (const char* prefix : {"/shorts/", "/embed/", "/live/", "/v/"}) {
      if (std::optional<std::string_view> s = segment_after(prefix)) {
        id = *s;
        break;
      }
    }
  }
  if (!IsValidYoutubeId(id)) return std::nullopt;

  YoutubeLink link;
  link.video_id = std::string(id);
  // t= wins over start=; the fragment form ("#t=90") is the old share link.
  std::optional<std::string_view> t = QueryValue(query, "t");
  if (!t) t = QueryValue(query, "start");
  if (!t) t = QueryValue(fragment, "t");
  if (t) {
    // A malformed time is ignored (the video still plays from the start).
    if (std::optional<double> seconds = ParseYoutubeTime(*t)) link.start_s = *seconds;
  }
  return link;
}

std::string YoutubeEmbedUrl(std::string_view video_id, std::string_view origin, int widget_id,
                            double start_s) {
  if (!IsValidYoutubeId(video_id)) return {};
  std::string url = std::string(kYoutubeEmbedOrigin) + "/embed/" + std::string(video_id) +
                    "?enablejsapi=1&playsinline=1&controls=0&disablekb=1&fs=0&iv_load_policy=3&rel=0"
                    "&widgetid=" + std::to_string(widget_id);
  if (start_s >= 1 && start_s <= kMaxYoutubeSeconds) {
    url += "&start=" + std::to_string(static_cast<long long>(std::floor(start_s)));
  }
  // Percent-encode the origin's ':' and '/' (the only reserved characters an
  // origin has).
  url += "&origin=";
  for (char c : origin) {
    if (c == ':') {
      url += "%3A";
    } else if (c == '/') {
      url += "%2F";
    } else {
      url += c;
    }
  }
  return url;
}

int YoutubeWidgetIdOfEmbedUrl(std::string_view url) {
  const std::string prefix = std::string(kYoutubeEmbedOrigin) + "/embed/";
  if (url.substr(0, prefix.size()) != prefix) return 0;
  const size_t q = url.find('?');
  if (q == std::string_view::npos) return 0;
  std::string_view query = url.substr(q + 1);
  query = query.substr(0, query.find('#'));
  const std::optional<std::string_view> value = QueryValue(query, "widgetid");
  if (!value || value->empty() || value->size() > 9) return 0;
  int id = 0;
  for (char c : *value) {
    if (!IsDigit(c)) return 0;
    id = id * 10 + (c - '0');
  }
  return id;
}

std::string YoutubeThumbnailUrl(std::string_view video_id) {
  if (!IsValidYoutubeId(video_id)) return {};
  return "https://i.ytimg.com/vi/" + std::string(video_id) + "/default.jpg";
}

std::string YoutubeWatchUrl(std::string_view video_id) {
  if (!IsValidYoutubeId(video_id)) return {};
  return "https://www.youtube.com/watch?v=" + std::string(video_id);
}

}  // namespace veyra::ambient
