#include "app/features/httpsonly/core/https_only.h"

#include <algorithm>
#include <array>
#include <cstdlib>

namespace veyra::httpsonly {
namespace {

char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool EndsWith(std::string_view s, std::string_view suffix) {
  return s.size() >= suffix.size() && s.substr(s.size() - suffix.size()) == suffix;
}

// "a.b.c.d" -> four bytes (decimal, canonical as Chromium writes it). False otherwise.
bool ParseIpv4(std::string_view host, std::array<int, 4>* out) {
  int part = 0;
  size_t i = 0;
  for (; part < 4; ++part) {
    if (i >= host.size() || host[i] < '0' || host[i] > '9') return false;
    int v = 0;
    size_t digits = 0;
    while (i < host.size() && host[i] >= '0' && host[i] <= '9') {
      v = v * 10 + (host[i] - '0');
      if (++digits > 3 || v > 255) return false;
      ++i;
    }
    (*out)[part] = v;
    if (part < 3) {
      if (i >= host.size() || host[i] != '.') return false;
      ++i;
    }
  }
  return i == host.size();
}

bool IsExemptIpv4(const std::array<int, 4>& a) {
  if (a[0] == 127 || a[0] == 10 || a[0] == 0) return true;            // loopback, private, "this network"
  if (a[0] == 172 && a[1] >= 16 && a[1] <= 31) return true;            // private
  if (a[0] == 192 && a[1] == 168) return true;                         // private
  if (a[0] == 169 && a[1] == 254) return true;                         // link-local
  if (a[0] == 100 && a[1] >= 64 && a[1] <= 127) return true;           // 100.64.0.0/10: CGNAT, Tailscale
  return false;
}

// IPv6 (no brackets): only the leading group and a few whole forms matter here.
bool IsExemptIpv6(std::string_view host) {
  if (host.find(':') == std::string_view::npos) return false;
  if (host == "::1" || host == "::") return true;
  // IPv4-mapped (::ffff:a.b.c.d): the IPv4 rules.
  constexpr std::string_view kMapped = "::ffff:";
  if (host.substr(0, kMapped.size()) == kMapped) {
    std::array<int, 4> v4{};
    if (ParseIpv4(host.substr(kMapped.size()), &v4)) return IsExemptIpv4(v4);
  }
  const size_t colon = host.find(':');
  const std::string_view first = host.substr(0, colon);
  if (first.empty() || first.size() > 4) return false;
  const unsigned long group = std::strtoul(std::string(first).c_str(), nullptr, 16);
  if ((group & 0xFE00) == 0xFC00) return true;  // fc00::/7 unique local (Tailscale: fd7a:115c:a1e0::/48)
  if ((group & 0xFFC0) == 0xFE80) return true;  // fe80::/10 link-local
  return false;
}

bool IsUnreserved(unsigned char c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' ||
         c == '_' || c == '~';
}

std::string PercentEncode(std::string_view s) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(s.size() * 3);
  for (unsigned char c : s) {
    if (IsUnreserved(c)) {
      out.push_back(static_cast<char>(c));
    } else {
      out.push_back('%');
      out.push_back(kHex[c >> 4]);
      out.push_back(kHex[c & 0xF]);
    }
  }
  return out;
}

int HexValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool PercentDecode(std::string_view s, std::string* out) {
  out->clear();
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '%') {
      if (i + 2 >= s.size()) return false;
      const int hi = HexValue(s[i + 1]);
      const int lo = HexValue(s[i + 2]);
      if (hi < 0 || lo < 0) return false;
      out->push_back(static_cast<char>(hi * 16 + lo));
      i += 2;
    } else {
      out->push_back(s[i]);
    }
  }
  return true;
}

}  // namespace

bool ParseUrl(std::string_view url, UrlParts* out) {
  *out = UrlParts{};
  const size_t sep = url.find("://");
  if (sep == std::string_view::npos || sep == 0 || sep > 5) return false;
  std::string scheme;
  for (char c : url.substr(0, sep)) scheme.push_back(Lower(c));
  if (scheme != "http" && scheme != "https") return false;
  std::string_view rest = url.substr(sep + 3);
  const size_t auth_end = std::min(rest.find_first_of("/?#"), rest.size());
  std::string_view authority = rest.substr(0, auth_end);
  std::string_view tail = rest.substr(auth_end);
  // user:pass@ (Chromium keeps it in the URL; the host follows the last '@').
  if (const size_t at = authority.rfind('@'); at != std::string_view::npos) authority = authority.substr(at + 1);
  std::string_view host;
  std::string_view port;
  if (!authority.empty() && authority.front() == '[') {
    const size_t close = authority.find(']');
    if (close == std::string_view::npos) return false;
    host = authority.substr(1, close - 1);
    std::string_view after = authority.substr(close + 1);
    if (!after.empty()) {
      if (after.front() != ':') return false;
      port = after.substr(1);
    }
  } else {
    const size_t colon = authority.rfind(':');
    host = authority.substr(0, colon);
    if (colon != std::string_view::npos) port = authority.substr(colon + 1);
  }
  if (host.empty()) return false;
  for (char c : host) out->host.push_back(Lower(c));
  // A trailing dot names the same host ("example.com." == "example.com").
  while (!out->host.empty() && out->host.back() == '.') out->host.pop_back();
  if (out->host.empty()) return false;
  if (!port.empty()) {
    if (port.size() > 5 || !std::all_of(port.begin(), port.end(), [](char c) { return c >= '0' && c <= '9'; })) {
      return false;
    }
    const int p = std::atoi(std::string(port).c_str());
    if (p <= 0 || p > 65535) return false;
    out->port = p;
  }
  out->scheme = scheme;
  out->rest = tail.empty() ? std::string("/") : std::string(tail);
  return true;
}

bool IsExemptHost(std::string_view host) {
  if (host.empty()) return true;
  std::array<int, 4> v4{};
  if (ParseIpv4(host, &v4)) return IsExemptIpv4(v4);
  if (host.find(':') != std::string_view::npos) return IsExemptIpv6(host);
  // Single-label names ("router", "nas", "localhost") resolve only inside a local network.
  if (host.find('.') == std::string_view::npos) return true;
  static constexpr std::string_view kLocalSuffixes[] = {".localhost", ".local",     ".internal",    ".test", ".lan",
                                                        ".home.arpa", ".localdomain", ".ts.net"};
  for (std::string_view suffix : kLocalSuffixes) {
    if (EndsWith(host, suffix)) return true;
  }
  return false;
}

std::string UpgradeUrl(std::string_view url, int test_http_port, int test_https_port) {
  UrlParts p;
  if (!ParseUrl(url, &p) || p.scheme != "http") return {};
  // The user:pass@ part is not carried over (Chromium drops it from navigations anyway).
  const bool v6 = p.host.find(':') != std::string::npos;
  std::string out = "https://" + (v6 ? "[" + p.host + "]" : p.host);
  int port = p.port;
  if (test_http_port > 0 && test_https_port > 0 && port == test_http_port) {
    port = test_https_port;
  } else if (port == 80) {
    port = -1;
  }
  if (port > 0 && port != 443) out += ":" + std::to_string(port);
  return out + p.rest;
}

std::string WarningPageUrl(std::string_view http_url) {
  return std::string(kWarningPagePrefix) + "?url=" + PercentEncode(http_url);
}

bool ParseWarningPageUrl(std::string_view page_url, std::string* http_url) {
  const std::string_view prefix = kWarningPagePrefix;
  if (page_url.size() <= prefix.size() || page_url.substr(0, prefix.size()) != prefix) return false;
  std::string_view query = page_url.substr(prefix.size());
  if (query.substr(0, 5) != "?url=") return false;
  query = query.substr(5);
  if (const size_t end = query.find_first_of("&#"); end != std::string_view::npos) query = query.substr(0, end);
  std::string decoded;
  if (!PercentDecode(query, &decoded) || decoded.size() > kMaxWarnUrl) return false;
  UrlParts p;
  if (!ParseUrl(decoded, &p) || p.scheme != "http") return false;
  *http_url = std::move(decoded);
  return true;
}

void Allowlist::Allow(std::string_view host, bool is_private, int64_t now_ms) {
  auto& map = is_private ? private_ : normal_;
  // Drop expired entries now and then so the map cannot grow without end.
  for (auto it = map.begin(); it != map.end();) it = it->second <= now_ms ? map.erase(it) : std::next(it);
  map[std::string(host)] = now_ms + kAllowMs;
}

bool Allowlist::IsAllowed(std::string_view host, bool is_private, int64_t now_ms) const {
  const auto& map = is_private ? private_ : normal_;
  const auto it = map.find(host);
  return it != map.end() && it->second > now_ms;
}

void Allowlist::ClearPrivate() { private_.clear(); }

void Allowlist::Clear() {
  normal_.clear();
  private_.clear();
}

Action Decide(const Navigation& nav, const Allowlist& allowed, const TabUpgrade& last, int64_t now_ms) {
  UrlParts p;
  if (!ParseUrl(nav.url, &p) || p.scheme != "http") return Action::kAllow;
  if (IsExemptHost(p.host)) return Action::kAllow;
  if (allowed.IsAllowed(p.host, nav.is_private, now_ms)) return Action::kAllow;
  const bool recent = !last.host.empty() && last.host == p.host && now_ms - last.at_ms <= kDowngradeWindowMs;
  if (recent && (nav.is_redirect || nav.client_redirect)) return Action::kWarn;
  if (recent && last.count >= kMaxUpgradesInRow && now_ms - last.at_ms <= kLoopWindowMs) return Action::kWarn;
  if (nav.method != "GET" && nav.method != "HEAD") return Action::kWarn;
  return Action::kUpgrade;
}

const char* ActionName(Action action) {
  switch (action) {
    case Action::kAllow:
      return "allow";
    case Action::kUpgrade:
      return "upgrade";
    case Action::kWarn:
      return "warn";
  }
  return "allow";
}

}  // namespace veyra::httpsonly
