#include "app/features/dashboard/core/dashboard_fetch.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <utility>
#include <vector>

namespace veyra::dashboard {
namespace {

char Lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

std::string LowerAscii(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = Lower(c);
  return out;
}

bool IsSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }

std::string_view Trim(std::string_view s) {
  while (!s.empty() && IsSpace(s.front())) s.remove_prefix(1);
  while (!s.empty() && IsSpace(s.back())) s.remove_suffix(1);
  return s;
}

bool StartsWith(std::string_view s, std::string_view p) { return s.substr(0, p.size()) == p; }
bool EndsWith(std::string_view s, std::string_view p) {
  return s.size() >= p.size() && s.substr(s.size() - p.size()) == p;
}

void AppendUtf8(std::string& out, uint32_t cp) {
  if (cp < 0x80) {
    out.push_back(static_cast<char>(cp));
  } else if (cp < 0x800) {
    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

constexpr uint32_t kReplacement = 0xFFFD;

// windows-1252 0x80..0x9F (the rest of the byte range is ISO-8859-1).
constexpr std::array<uint16_t, 32> kCp1252 = {
    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
    0x2039, 0x0152, 0x008D, 0x017D, 0x008F, 0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
    0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178};

std::string FromLatin(std::string_view body) {
  std::string out;
  out.reserve(body.size() + body.size() / 8);
  for (unsigned char c : body) {
    if (c == 0) continue;
    if (c >= 0x80 && c <= 0x9F) {
      AppendUtf8(out, kCp1252[c - 0x80]);
    } else {
      AppendUtf8(out, c);
    }
  }
  return out;
}

std::string FromUtf16(std::string_view body, bool big_endian) {
  std::string out;
  out.reserve(body.size());
  size_t i = 0;
  auto unit = [&](size_t at) -> uint32_t {
    const auto a = static_cast<unsigned char>(body[at]);
    const auto b = static_cast<unsigned char>(body[at + 1]);
    return big_endian ? (a << 8 | b) : (b << 8 | a);
  };
  while (i + 1 < body.size()) {
    uint32_t u = unit(i);
    i += 2;
    if (u >= 0xD800 && u <= 0xDBFF) {
      if (i + 1 < body.size()) {
        const uint32_t lo = unit(i);
        if (lo >= 0xDC00 && lo <= 0xDFFF) {
          i += 2;
          AppendUtf8(out, 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00));
          continue;
        }
      }
      AppendUtf8(out, kReplacement);
    } else if (u >= 0xDC00 && u <= 0xDFFF) {
      AppendUtf8(out, kReplacement);
    } else if (u != 0) {
      AppendUtf8(out, u);
    }
  }
  return out;
}

// Valid UTF-8 is copied; every invalid byte becomes U+FFFD. NULs are dropped.
std::string CleanUtf8(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  size_t i = 0;
  const size_t n = s.size();
  auto at = [&](size_t k) { return static_cast<unsigned char>(s[k]); };
  while (i < n) {
    const unsigned char c = at(i);
    if (c < 0x80) {
      if (c) out.push_back(static_cast<char>(c));
      ++i;
      continue;
    }
    size_t len = 0;
    unsigned char lo = 0x80, hi = 0xBF;
    if (c >= 0xC2 && c <= 0xDF) {
      len = 2;
    } else if (c >= 0xE0 && c <= 0xEF) {
      len = 3;
      if (c == 0xE0) lo = 0xA0;
      if (c == 0xED) hi = 0x9F;
    } else if (c >= 0xF0 && c <= 0xF4) {
      len = 4;
      if (c == 0xF0) lo = 0x90;
      if (c == 0xF4) hi = 0x8F;
    }
    bool ok = len > 0 && i + len <= n;
    if (ok) {
      const unsigned char second = at(i + 1);
      ok = second >= lo && second <= hi;
      for (size_t k = 2; ok && k < len; ++k) ok = (at(i + k) & 0xC0) == 0x80;
    }
    if (ok) {
      out.append(s.substr(i, len));
      i += len;
    } else {
      AppendUtf8(out, kReplacement);
      ++i;
    }
  }
  return out;
}

// charset= / encoding= in the first bytes of an HTML or XML document.
std::string SniffCharset(std::string_view body) {
  const std::string head = LowerAscii(body.substr(0, 2048));
  for (std::string_view key : {std::string_view("charset="), std::string_view("encoding=")}) {
    size_t p = head.find(key);
    if (p == std::string::npos) continue;
    p += key.size();
    while (p < head.size() && (head[p] == '"' || head[p] == '\'' || head[p] == ' ')) ++p;
    size_t e = p;
    while (e < head.size() && (std::isalnum(static_cast<unsigned char>(head[e])) || head[e] == '-' || head[e] == '_')) ++e;
    if (e > p) return head.substr(p, e - p);
  }
  return {};
}

bool IsLatinCharset(std::string_view cs) {
  return cs == "iso-8859-1" || cs == "latin1" || cs == "latin-1" || cs == "l1" || cs == "windows-1252" ||
         cs == "cp1252" || cs == "x-cp1252" || cs == "us-ascii" || cs == "ascii" || cs == "iso-8859-15" ||
         cs == "iso8859-1" || cs == "iso_8859-1";
}

// "a.b.c.d" -> its four numbers (decimal only), else false.
bool ParseIpv4(std::string_view s, std::array<int, 4>* out) {
  int part = 0;
  size_t digits = 0;
  int value = 0;
  for (size_t i = 0; i <= s.size(); ++i) {
    if (i == s.size() || s[i] == '.') {
      if (!digits || part > 3) return false;
      (*out)[part++] = value;
      value = 0;
      digits = 0;
      continue;
    }
    if (s[i] < '0' || s[i] > '9' || ++digits > 3) return false;
    value = value * 10 + (s[i] - '0');
    if (value > 255) return false;
  }
  return part == 4;
}

bool IsLocalIpv4(const std::array<int, 4>& a) {
  return a[0] == 127 || a[0] == 10 || a[0] == 0 || (a[0] == 172 && a[1] >= 16 && a[1] <= 31) ||
         (a[0] == 192 && a[1] == 168) || (a[0] == 169 && a[1] == 254) || (a[0] == 100 && a[1] >= 64 && a[1] <= 127);
}

struct UrlParts {
  std::string scheme;     // lowercase
  std::string authority;  // as given
  std::string path;       // "/..." (may be empty)
  std::string query;      // "?..." (may be empty)
};

// Splits an absolute URL with "//" authority. False if it has none.
bool SplitUrl(std::string_view url, UrlParts* p) {
  const size_t colon = url.find(':');
  if (colon == std::string_view::npos || colon == 0) return false;
  for (size_t i = 0; i < colon; ++i) {
    const char c = url[i];
    if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '+' || c == '-' || c == '.')) return false;
  }
  if (url.substr(colon, 3) != "://") return false;
  p->scheme = LowerAscii(url.substr(0, colon));
  std::string_view rest = url.substr(colon + 3);
  const size_t frag = rest.find('#');
  if (frag != std::string_view::npos) rest = rest.substr(0, frag);
  const size_t end = rest.find_first_of("/?");
  p->authority = std::string(rest.substr(0, end));
  rest = end == std::string_view::npos ? std::string_view() : rest.substr(end);
  const size_t q = rest.find('?');
  p->path = std::string(rest.substr(0, q));
  p->query = q == std::string_view::npos ? std::string() : std::string(rest.substr(q));
  return true;
}

// RFC 3986 5.2.4.
std::string RemoveDotSegments(std::string_view path) {
  std::vector<std::string_view> out;
  size_t i = 0;
  const bool absolute = !path.empty() && path[0] == '/';
  if (absolute) i = 1;
  bool trailing = false;
  while (i <= path.size()) {
    size_t j = path.find('/', i);
    if (j == std::string_view::npos) j = path.size();
    const std::string_view seg = path.substr(i, j - i);
    trailing = false;
    if (seg == "..") {
      if (!out.empty()) out.pop_back();
      trailing = true;
    } else if (seg == ".") {
      trailing = true;
    } else {
      out.push_back(seg);
    }
    i = j + 1;
  }
  std::string r = absolute ? "/" : "";
  for (size_t k = 0; k < out.size(); ++k) {
    if (k) r += '/';
    r += out[k];
  }
  if (trailing && !r.empty() && r.back() != '/') r += '/';
  return r;
}

}  // namespace

std::optional<FetchKind> ParseFetchKind(std::string_view name) {
  if (name == "text") return FetchKind::kText;
  if (name == "json") return FetchKind::kJson;
  if (name == "feed") return FetchKind::kFeed;
  if (name == "image") return FetchKind::kImage;
  return std::nullopt;
}

std::string_view FetchKindName(FetchKind kind) {
  switch (kind) {
    case FetchKind::kText:
      return "text";
    case FetchKind::kJson:
      return "json";
    case FetchKind::kFeed:
      return "feed";
    case FetchKind::kImage:
      return "image";
  }
  return "text";
}

UrlCheck CheckFetchUrl(std::string_view raw) {
  UrlCheck r;
  const std::string_view url = Trim(raw);
  if (url.empty()) {
    r.error = "no address";
    return r;
  }
  if (url.size() > kMaxUrlBytes) {
    r.error = "the address is too long";
    return r;
  }
  for (unsigned char c : url) {
    if (c <= 0x20 || c == 0x7F) {
      r.error = "the address contains spaces or control characters";
      return r;
    }
  }
  UrlParts p;
  if (!SplitUrl(url, &p) || (p.scheme != "http" && p.scheme != "https")) {
    r.error = "only web addresses (http, https) can be fetched";
    return r;
  }
  if (p.authority.find('@') != std::string::npos) {
    r.error = "addresses with a user name or password are not fetched";
    return r;
  }
  std::string host;
  std::string port;
  if (!p.authority.empty() && p.authority[0] == '[') {
    const size_t close = p.authority.find(']');
    if (close == std::string::npos) {
      r.error = "the address has no valid host";
      return r;
    }
    host = p.authority.substr(1, close - 1);
    std::string_view after = std::string_view(p.authority).substr(close + 1);
    if (!after.empty()) {
      if (after[0] != ':') {
        r.error = "the address has no valid host";
        return r;
      }
      port = std::string(after.substr(1));
    }
    for (char c : host) {
      if (!(std::isxdigit(static_cast<unsigned char>(c)) || c == ':' || c == '.')) {
        r.error = "the address has no valid host";
        return r;
      }
    }
  } else {
    const size_t colon = p.authority.rfind(':');
    host = p.authority.substr(0, colon);
    if (colon != std::string::npos) port = p.authority.substr(colon + 1);
    for (unsigned char c : host) {
      if (!(std::isalnum(c) || c == '-' || c == '.' || c == '_' || c >= 0x80)) {
        r.error = "the address has no valid host";
        return r;
      }
    }
  }
  if (host.empty() || host == ".") {
    r.error = "the address has no host";
    return r;
  }
  if (!port.empty()) {
    if (port.size() > 5 || !std::all_of(port.begin(), port.end(), [](char c) { return c >= '0' && c <= '9'; }) ||
        std::stoi(port) < 1 || std::stoi(port) > 65535) {
      r.error = "the address has an invalid port";
      return r;
    }
  }
  r.host = LowerAscii(host);
  r.ok = true;
  r.url = p.scheme + "://" + LowerAscii(p.authority) + (p.path.empty() ? "/" : p.path) + p.query;
  return r;
}

bool IsLocalHost(std::string_view raw) {
  std::string host = LowerAscii(raw);
  if (!host.empty() && host.front() == '[' && host.back() == ']') host = host.substr(1, host.size() - 2);
  while (!host.empty() && host.back() == '.') host.pop_back();
  if (host.empty()) return true;
  if (host == "localhost" || EndsWith(host, ".localhost") || EndsWith(host, ".local") ||
      EndsWith(host, ".lan") || EndsWith(host, ".internal") || EndsWith(host, ".home.arpa")) {
    return true;
  }
  std::array<int, 4> v4{};
  if (ParseIpv4(host, &v4)) return IsLocalIpv4(v4);
  if (host.find(':') != std::string::npos) {
    if (host == "::1" || host == "::") return true;
    if (StartsWith(host, "fc") || StartsWith(host, "fd")) return true;
    if (StartsWith(host, "fe8") || StartsWith(host, "fe9") || StartsWith(host, "fea") || StartsWith(host, "feb")) {
      return true;
    }
    // IPv4-mapped (::ffff:a.b.c.d).
    const size_t last = host.rfind(':');
    if (StartsWith(host, "::ffff:") && ParseIpv4(host.substr(last + 1), &v4)) return IsLocalIpv4(v4);
    return false;
  }
  // A single-label name ("router", "nas") is a local network name.
  return host.find('.') == std::string::npos;
}

std::string ResolveUrl(std::string_view base, std::string_view raw) {
  const std::string_view loc = Trim(raw);
  UrlParts b;
  if (!SplitUrl(base, &b)) return {};
  auto strip_fragment = [](std::string s) {
    const size_t f = s.find('#');
    if (f != std::string::npos) s.resize(f);
    return s;
  };
  if (loc.empty()) return {};
  // Absolute: a scheme before any '/', '?' or '#'.
  const size_t colon = loc.find(':');
  const size_t first_sep = loc.find_first_of("/?#");
  if (colon != std::string_view::npos && colon > 0 && (first_sep == std::string_view::npos || colon < first_sep)) {
    bool scheme = std::isalpha(static_cast<unsigned char>(loc[0])) != 0;
    for (size_t i = 0; scheme && i < colon; ++i) {
      const char c = loc[i];
      scheme = std::isalnum(static_cast<unsigned char>(c)) || c == '+' || c == '-' || c == '.';
    }
    if (scheme) return strip_fragment(std::string(loc));
  }
  const std::string origin = b.scheme + "://" + b.authority;
  if (StartsWith(loc, "//")) return strip_fragment(b.scheme + ":" + std::string(loc));
  if (loc[0] == '/') {
    std::string rest = strip_fragment(std::string(loc));
    const size_t q = rest.find('?');
    const std::string path = RemoveDotSegments(rest.substr(0, q));
    return origin + path + (q == std::string::npos ? "" : rest.substr(q));
  }
  if (loc[0] == '?') return origin + (b.path.empty() ? "/" : b.path) + strip_fragment(std::string(loc));
  if (loc[0] == '#') return origin + (b.path.empty() ? "/" : b.path) + b.query;
  std::string dir = b.path.empty() ? "/" : b.path.substr(0, b.path.rfind('/') + 1);
  std::string rest = strip_fragment(std::string(loc));
  const size_t q = rest.find('?');
  const std::string path = RemoveDotSegments(dir + rest.substr(0, q));
  return origin + path + (q == std::string::npos ? "" : rest.substr(q));
}

std::string MimeType(std::string_view content_type) {
  return LowerAscii(Trim(content_type.substr(0, content_type.find(';'))));
}

std::string Charset(std::string_view content_type) {
  const std::string lower = LowerAscii(content_type);
  size_t p = lower.find("charset=");
  if (p == std::string::npos) return {};
  p += 8;
  std::string v;
  for (; p < lower.size() && lower[p] != ';'; ++p) {
    if (lower[p] != '"' && lower[p] != '\'' && !IsSpace(lower[p])) v.push_back(lower[p]);
  }
  return v;
}

bool IsAcceptedType(FetchKind kind, std::string_view mime) {
  if (kind == FetchKind::kImage) return StartsWith(mime, "image/") && mime != "image/svg+xml";
  if (mime.empty()) return true;
  if (StartsWith(mime, "image/") || StartsWith(mime, "audio/") || StartsWith(mime, "video/") ||
      StartsWith(mime, "font/") || StartsWith(mime, "model/")) {
    return false;
  }
  static constexpr std::string_view kBinary[] = {
      "application/pdf",          "application/zip",         "application/gzip",
      "application/octet-stream", "application/x-7z-compressed", "application/x-rar-compressed",
      "application/x-tar",        "application/wasm",        "application/x-msdownload",
      "application/java-archive", "application/x-bzip2",     "application/vnd.ms-fontobject",
      "application/x-shockwave-flash"};
  return std::find(std::begin(kBinary), std::end(kBinary), mime) == std::end(kBinary);
}

std::string SniffImage(std::string_view b) {
  if (StartsWith(b, std::string_view("\x89PNG\r\n\x1a\n", 8))) return "image/png";
  if (StartsWith(b, std::string_view("\xFF\xD8\xFF", 3))) return "image/jpeg";
  if (StartsWith(b, "GIF87a") || StartsWith(b, "GIF89a")) return "image/gif";
  if (b.size() >= 12 && StartsWith(b, "RIFF") && b.substr(8, 4) == "WEBP") return "image/webp";
  if (StartsWith(b, std::string_view("\x00\x00\x01\x00", 4))) return "image/x-icon";
  if (StartsWith(b, "BM") && b.size() >= 26) return "image/bmp";
  if (b.size() >= 12 && b.substr(4, 4) == "ftyp" && (b.substr(8, 4) == "avif" || b.substr(8, 4) == "avis")) {
    return "image/avif";
  }
  return {};
}

std::string ToUtf8(std::string_view body, std::string_view charset_in) {
  if (StartsWith(body, "\xEF\xBB\xBF")) return CleanUtf8(body.substr(3));
  if (StartsWith(body, std::string_view("\xFF\xFE", 2))) return FromUtf16(body.substr(2), false);
  if (StartsWith(body, std::string_view("\xFE\xFF", 2))) return FromUtf16(body.substr(2), true);
  std::string cs = LowerAscii(charset_in);
  if (cs.empty()) cs = SniffCharset(body);
  if (cs == "utf-16" || cs == "utf-16le") return FromUtf16(body, false);
  if (cs == "utf-16be") return FromUtf16(body, true);
  if (IsLatinCharset(cs)) return FromLatin(body);
  return CleanUtf8(body);
}

bool LooksBinary(std::string_view body) {
  const std::string_view head = body.substr(0, 1024);
  // UTF-16 text has NULs too, but only with a byte order mark (ToUtf8 converts it).
  if (StartsWith(head, std::string_view("\xFF\xFE", 2)) || StartsWith(head, std::string_view("\xFE\xFF", 2))) {
    return false;
  }
  return head.find('\0') != std::string_view::npos;
}

bool RateLimiter::Allow(const std::string& key, int64_t now_ms) {
  std::deque<int64_t>& q = hits_[key];
  while (!q.empty() && now_ms - q.front() >= window_ms_) q.pop_front();
  if (static_cast<int>(q.size()) >= max_) return false;
  q.push_back(now_ms);
  // Forget idle keys now and then (a long session opens many dashboards).
  if (hits_.size() > 512) {
    for (auto it = hits_.begin(); it != hits_.end();) {
      it = (it->second.empty() || now_ms - it->second.back() >= window_ms_) && it->first != key ? hits_.erase(it)
                                                                                                 : std::next(it);
    }
  }
  return true;
}

int64_t RateLimiter::RetryAfterMs(const std::string& key, int64_t now_ms) const {
  auto it = hits_.find(key);
  if (it == hits_.end()) return 0;
  const std::deque<int64_t>& q = it->second;
  int live = 0;
  for (int64_t t : q) live += now_ms - t < window_ms_;
  if (live < max_) return 0;
  // The oldest hit still inside the window leaves it first.
  for (int64_t t : q) {
    if (now_ms - t < window_ms_) return window_ms_ - (now_ms - t);
  }
  return 0;
}

std::string ReplyCache::Key(FetchKind kind, std::string_view url) {
  return std::string(FetchKindName(kind)) + " " + std::string(url);
}

const CachedReply* ReplyCache::Get(const std::string& key, int64_t now_ms, int64_t max_age_ms) {
  auto it = map_.find(key);
  if (it == map_.end()) return nullptr;
  if (now_ms - it->second.reply.fetched_ms >= max_age_ms || now_ms < it->second.reply.fetched_ms) return nullptr;
  order_.splice(order_.begin(), order_, it->second.pos);
  return &it->second.reply;
}

void ReplyCache::Put(const std::string& key, CachedReply reply) {
  auto it = map_.find(key);
  if (it != map_.end()) {
    bytes_ -= it->second.reply.body.size();
    order_.erase(it->second.pos);
    map_.erase(it);
  }
  if (reply.body.size() > max_bytes_) return;
  bytes_ += reply.body.size();
  order_.push_front(key);
  map_.emplace(key, Slot{std::move(reply), order_.begin()});
  Evict();
}

void ReplyCache::Evict() {
  while (!order_.empty() && (map_.size() > max_entries_ || bytes_ > max_bytes_)) {
    auto it = map_.find(order_.back());
    bytes_ -= it->second.reply.body.size();
    map_.erase(it);
    order_.pop_back();
  }
}

void ReplyCache::Clear() {
  map_.clear();
  order_.clear();
  bytes_ = 0;
}

std::string DashboardIdFromUrl(std::string_view url) {
  constexpr std::string_view kPrefix = "veyra://dashboard/";
  if (!StartsWith(url, kPrefix)) return {};
  std::string_view rest = url.substr(kPrefix.size());
  const size_t q = rest.find('?');
  if (q == std::string_view::npos) return {};
  rest = rest.substr(q + 1);
  rest = rest.substr(0, rest.find('#'));
  while (!rest.empty()) {
    const size_t amp = rest.find('&');
    const std::string_view pair = rest.substr(0, amp);
    if (StartsWith(pair, "id=")) {
      const std::string_view id = pair.substr(3);
      if (id.size() == 16 && std::all_of(id.begin(), id.end(), [](char c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
          })) {
        return std::string(id);
      }
      return {};
    }
    if (amp == std::string_view::npos) break;
    rest = rest.substr(amp + 1);
  }
  return {};
}

std::string OneLine(std::string_view text, size_t max) {
  const std::string clean = CleanUtf8(text);
  std::string out;
  bool space = false;
  for (unsigned char c : clean) {
    if (c < 0x20 || c == 0x7F || c == ' ') {
      space = !out.empty();
      continue;
    }
    if (space) out.push_back(' ');
    space = false;
    out.push_back(static_cast<char>(c));
  }
  if (out.size() <= max) return out;
  constexpr std::string_view kEllipsis = "\xE2\x80\xA6";
  if (max < kEllipsis.size()) return {};
  size_t cut = max - kEllipsis.size();
  while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) --cut;
  out.resize(cut);
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out + std::string(kEllipsis);
}

}  // namespace veyra::dashboard
