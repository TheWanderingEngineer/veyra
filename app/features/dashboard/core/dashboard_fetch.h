// The rules of the Dashboard's web requests (WRK-005, docs/bridge/dashboard.md): which addresses may be fetched,
// how redirects are followed, what a reply may contain, how often a dashboard may ask and how long an answer is
// reused. CEF-free (unit tested in tests/unit/dashboard_fetch_test.cc); app/features/dashboard/dashboard_feature.cc
// does the requests.

#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <list>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace veyra::dashboard {

// What the page wants: a web page (HTML or plain text, for "watch a part of a page"), JSON, a feed (RSS / Atom /
// JSON Feed, or a site's HTML to find its feed in) or a small picture (a site icon, a feed's thumbnail).
enum class FetchKind { kText, kJson, kFeed, kImage };
std::optional<FetchKind> ParseFetchKind(std::string_view name);
std::string_view FetchKindName(FetchKind kind);

// Limits.
inline constexpr size_t kMaxUrlBytes = 4096;
inline constexpr size_t kMaxTextBytes = 2 * 1024 * 1024;   // text, json, feed
inline constexpr size_t kMaxImageBytes = 512 * 1024;       // image
inline constexpr int kMaxRedirects = 5;
inline constexpr int64_t kTimeoutMs = 15000;
// An answer is reused for this long (a page refreshing faster gets the same answer): the minimum refresh.
inline constexpr int64_t kMinRefreshMs = 60 * 1000;
// Pictures change rarely: an hour.
inline constexpr int64_t kImageReuseMs = 60 * 60 * 1000;
// Requests that reach the network, per dashboard document, in any 60 s (cached answers do not count).
inline constexpr int kMaxFetchesPerMinute = 30;
inline constexpr int kMaxImageFetchesPerMinute = 60;
// The in-memory answer cache (all dashboards of a profile).
inline constexpr size_t kCacheMaxEntries = 256;
inline constexpr size_t kCacheMaxBytes = 24 * 1024 * 1024;

// The URL check of a request (the first one and every redirect hop). |url| is trimmed; the scheme and host are
// lowercased. Refused: anything but http/https (file:, veyra:, data:, javascript:, ...), user names or passwords
// in the address, no host, spaces or control characters, longer than kMaxUrlBytes.
struct UrlCheck {
  bool ok = false;
  std::string url;    // Normalized (ok only).
  std::string host;   // Lowercase host without brackets or port (ok only).
  std::string error;  // For the page ("only web addresses (http, https) can be fetched").
};
UrlCheck CheckFetchUrl(std::string_view url);

// A host on this device or the local network: localhost, *.localhost, 127/8, 10/8, 172.16/12, 192.168/16,
// 169.254/16, 0.0.0.0, ::1, fc00::/7, fe80::/10. A redirect from a public site may not lead there.
bool IsLocalHost(std::string_view host);

// The absolute address a redirect's Location header names, relative to |base| (absolute, protocol-relative,
// absolute-path, relative-path and query-only forms; the fragment is dropped). "" when it cannot be resolved.
std::string ResolveUrl(std::string_view base, std::string_view location);

// "text/html; charset=UTF-8" -> "text/html" (lowercase) and "utf-8".
std::string MimeType(std::string_view content_type);
std::string Charset(std::string_view content_type);

// Whether a reply of this type is accepted for |kind| (an empty type is accepted for the text kinds; the body is
// checked anyway). Text kinds refuse pictures, audio, video, fonts, archives, PDFs and other binary types.
bool IsAcceptedType(FetchKind kind, std::string_view mime);

// The picture format of |body| by its first bytes (PNG, JPEG, GIF, WebP, ICO, BMP, AVIF), or "" for anything else
// (SVG included: never sent to the page as a picture). Returns the MIME type to use in the data: URL.
std::string SniffImage(std::string_view body);

// A text body as UTF-8 for the page: a UTF-8 / UTF-16 byte order mark is honored, ISO-8859-1 / windows-1252 /
// latin1 / us-ascii charsets are converted, anything else is taken as UTF-8 with invalid bytes replaced by U+FFFD.
// NUL characters are dropped.
std::string ToUtf8(std::string_view body, std::string_view charset);

// Whether |body| looks like binary data (NUL bytes in its first 1 KB): refused for the text kinds.
bool LooksBinary(std::string_view body);

// The per-dashboard request budget: at most |max| network requests per key in any |window_ms|.
class RateLimiter {
 public:
  RateLimiter(int max, int64_t window_ms) : max_(max), window_ms_(window_ms) {}
  // True (and counts it) if |key| may make a request now.
  bool Allow(const std::string& key, int64_t now_ms);
  // How long until |key| may make one again (0: now).
  int64_t RetryAfterMs(const std::string& key, int64_t now_ms) const;

 private:
  int max_;
  int64_t window_ms_;
  std::map<std::string, std::deque<int64_t>> hits_;
};

// One finished request, as the page receives it.
struct CachedReply {
  int status = 0;
  std::string url;           // The final address (after redirects).
  std::string content_type;  // MIME type ("image/png" for pictures).
  std::string body;          // UTF-8 text, or a data: URL for pictures.
  int64_t fetched_ms = 0;    // Wall clock.
};

// Answers by (kind, URL), least recently used out first, bounded by entry count and total body bytes.
class ReplyCache {
 public:
  ReplyCache(size_t max_entries = kCacheMaxEntries, size_t max_bytes = kCacheMaxBytes)
      : max_entries_(max_entries), max_bytes_(max_bytes) {}
  static std::string Key(FetchKind kind, std::string_view url);
  // The answer for |key| if it is younger than |max_age_ms|.
  const CachedReply* Get(const std::string& key, int64_t now_ms, int64_t max_age_ms);
  void Put(const std::string& key, CachedReply reply);
  size_t size() const { return map_.size(); }
  size_t bytes() const { return bytes_; }
  void Clear();

 private:
  void Evict();
  size_t max_entries_;
  size_t max_bytes_;
  size_t bytes_ = 0;
  std::list<std::string> order_;  // Most recent first.
  struct Slot {
    CachedReply reply;
    std::list<std::string>::iterator pos;
  };
  std::map<std::string, Slot> map_;
};

// The dashboard document id of a tab address (veyra://dashboard/?id=<16 hex>), or "".
std::string DashboardIdFromUrl(std::string_view url);

// The text of a notification: one line, control characters removed, at most |max| UTF-8 bytes (cut on a character
// boundary, with "…").
std::string OneLine(std::string_view text, size_t max);

}  // namespace veyra::dashboard
