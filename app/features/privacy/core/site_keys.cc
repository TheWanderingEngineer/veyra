#include "app/features/privacy/core/site_keys.h"

#include <cctype>

namespace veyra::privacy {
namespace {

constexpr std::string_view kWww = "www.";
constexpr std::string_view kDomainWildcard = "[*.]";

char Lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

std::string_view Trim(std::string_view s) {
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
  return s;
}

bool IsIpv4(std::string_view host) {
  int parts = 0;
  size_t i = 0;
  while (i <= host.size()) {
    size_t end = host.find('.', i);
    if (end == std::string_view::npos) end = host.size();
    const std::string_view part = host.substr(i, end - i);
    if (part.empty() || part.size() > 3) return false;
    int value = 0;
    for (char c : part) {
      if (c < '0' || c > '9') return false;
      value = value * 10 + (c - '0');
    }
    if (value > 255) return false;
    ++parts;
    i = end + 1;
    if (end == host.size()) break;
  }
  return parts == 4;
}

bool IsIpv6Literal(std::string_view host) {
  if (host.size() < 4 || host.front() != '[' || host.back() != ']') return false;
  for (char c : host.substr(1, host.size() - 2)) {
    if (!(std::isxdigit(static_cast<unsigned char>(c)) || c == ':' || c == '.')) return false;
  }
  return host.find(':') != std::string_view::npos;
}

bool IsValidHostName(std::string_view host) {
  if (host.empty() || host.size() > 253) return false;
  size_t label = 0;
  for (size_t i = 0; i <= host.size(); ++i) {
    if (i == host.size() || host[i] == '.') {
      if (label == 0 || label > 63) return false;
      label = 0;
      continue;
    }
    const char c = host[i];
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
    ++label;
  }
  return true;
}

// Splits "scheme://authority/rest" or "authority/rest" into scheme (lowercase,
// may be empty) and authority (without userinfo).
void SplitUrl(std::string_view input, std::string* scheme, std::string_view* authority) {
  scheme->clear();
  std::string_view rest = input;
  const size_t sep = rest.find("://");
  if (sep != std::string_view::npos) {
    for (char c : rest.substr(0, sep)) scheme->push_back(Lower(c));
    rest.remove_prefix(sep + 3);
  }
  const size_t end = rest.find_first_of("/?#");
  rest = rest.substr(0, end);
  if (const size_t at = rest.rfind('@'); at != std::string_view::npos) rest.remove_prefix(at + 1);
  *authority = rest;
}

// "host[:port]" -> lowercase host (IPv6 keeps brackets) and port text.
bool SplitHostPort(std::string_view authority, std::string* host, std::string* port) {
  host->clear();
  port->clear();
  std::string_view h = authority;
  std::string_view p;
  if (!h.empty() && h.front() == '[') {
    const size_t close = h.find(']');
    if (close == std::string_view::npos) return false;
    if (close + 1 < h.size()) {
      if (h[close + 1] != ':') return false;
      p = h.substr(close + 2);
    }
    h = h.substr(0, close + 1);
  } else if (const size_t colon = h.find(':'); colon != std::string_view::npos) {
    p = h.substr(colon + 1);
    h = h.substr(0, colon);
  }
  for (char c : h) host->push_back(Lower(c));
  if (!host->empty() && host->back() == '.') host->pop_back();
  if (!p.empty()) {
    if (p.size() > 5) return false;
    int value = 0;
    for (char c : p) {
      if (c < '0' || c > '9') return false;
      value = value * 10 + (c - '0');
    }
    if (value == 0 || value > 65535) return false;
    *port = std::to_string(value);
  }
  return true;
}

bool IsValidHost(std::string_view host) {
  return IsIpv4(host) || IsIpv6Literal(host) || IsValidHostName(host);
}

}  // namespace

bool IsIpLiteral(std::string_view host) { return IsIpv4(host) || IsIpv6Literal(host); }

std::optional<std::string> NormalizeSite(std::string_view input, bool strip_www) {
  input = Trim(input);
  if (input.empty() || input.size() > 2048) return std::nullopt;
  std::string scheme;
  std::string_view authority;
  SplitUrl(input, &scheme, &authority);
  if (!scheme.empty() && scheme != "http" && scheme != "https") return std::nullopt;
  std::string host;
  std::string port;
  if (!SplitHostPort(authority, &host, &port)) return std::nullopt;
  if (strip_www && host.size() > kWww.size() && host.compare(0, kWww.size(), kWww) == 0) {
    host.erase(0, kWww.size());
  }
  if (!IsValidHost(host)) return std::nullopt;
  return host;
}

std::optional<std::string> NormalizeOrigin(std::string_view input) {
  input = Trim(input);
  if (input.empty() || input.size() > 2048) return std::nullopt;
  std::string scheme;
  std::string_view authority;
  SplitUrl(input, &scheme, &authority);
  if (scheme.empty()) scheme = "https";
  if (scheme != "http" && scheme != "https") return std::nullopt;
  std::string host;
  std::string port;
  if (!SplitHostPort(authority, &host, &port) || !IsValidHost(host)) return std::nullopt;
  if ((scheme == "http" && port == "80") || (scheme == "https" && port == "443")) port.clear();
  std::string out = scheme + "://" + host;
  if (!port.empty()) out += ":" + port;
  return out;
}

std::string CookieSiteKey(std::string_view cookie_domain) {
  std::string host;
  for (char c : cookie_domain) host.push_back(Lower(c));
  while (!host.empty() && host.front() == '.') host.erase(0, 1);
  if (host.size() > kWww.size() && host.compare(0, kWww.size(), kWww) == 0) {
    host.erase(0, kWww.size());
  }
  return host;
}

std::string SitePattern(std::string_view site) {
  if (IsIpLiteral(site)) return std::string(site);
  return std::string(kDomainWildcard) + std::string(site);
}

std::string_view CookieRuleName(CookieRule rule) {
  switch (rule) {
    case CookieRule::kAllowThirdParty:
      return "allow";
    case CookieRule::kSessionOnly:
      return "session";
    case CookieRule::kBlock:
      return "block";
    default:
      return "default";
  }
}

std::optional<CookieRule> ParseCookieRule(std::string_view name) {
  if (name == "default") return CookieRule::kDefault;
  if (name == "allow") return CookieRule::kAllowThirdParty;
  if (name == "session") return CookieRule::kSessionOnly;
  if (name == "block") return CookieRule::kBlock;
  return std::nullopt;
}

std::string CookieExceptionKey(CookieRule rule, std::string_view site) {
  switch (rule) {
    case CookieRule::kAllowThirdParty:
      return "*," + SitePattern(site);
    case CookieRule::kSessionOnly:
    case CookieRule::kBlock:
      return SitePattern(site) + ",*";
    default:
      return {};
  }
}

std::optional<ParsedCookieException> ParseCookieException(std::string_view key, int setting) {
  const size_t comma = key.find(',');
  if (comma == std::string_view::npos || key.find(',', comma + 1) != std::string_view::npos) {
    return std::nullopt;
  }
  const std::string_view primary = key.substr(0, comma);
  const std::string_view secondary = key.substr(comma + 1);
  // "[*.]host" or a bare IP literal -> site; anything else (schemes, ports,
  // paths, exact hosts Chromium wrote) is not one of Veyra's shapes.
  auto site_of = [](std::string_view pattern) -> std::optional<std::string> {
    std::string_view host = pattern;
    const bool wildcard = host.substr(0, kDomainWildcard.size()) == kDomainWildcard;
    if (wildcard) host.remove_prefix(kDomainWildcard.size());
    if (wildcard == IsIpLiteral(host)) return std::nullopt;
    std::string lower;
    for (char c : host) lower.push_back(Lower(c));
    if (lower != host || !IsValidHost(lower)) return std::nullopt;
    return lower;
  };
  ParsedCookieException out;
  if (primary == "*" && secondary != "*") {
    if (setting != kContentSettingAllow) return std::nullopt;
    std::optional<std::string> site = site_of(secondary);
    if (!site) return std::nullopt;
    out.site = std::move(*site);
    out.rule = CookieRule::kAllowThirdParty;
    return out;
  }
  if (secondary == "*" && primary != "*") {
    if (setting != kContentSettingBlock && setting != kContentSettingSessionOnly) {
      return std::nullopt;
    }
    std::optional<std::string> site = site_of(primary);
    if (!site) return std::nullopt;
    out.site = std::move(*site);
    out.rule = setting == kContentSettingBlock ? CookieRule::kBlock : CookieRule::kSessionOnly;
    return out;
  }
  return std::nullopt;
}

bool IsCookieExceptionKeyFor(std::string_view key, std::string_view site) {
  const std::string pattern = SitePattern(site);
  return key == "*," + pattern || key == pattern + ",*";
}

namespace {

struct ParsedPattern {
  std::string scheme;  // "" or "*" = any
  bool subdomains = false;
  std::string host;
  std::string port;    // "" or "*" = any
};

std::optional<ParsedPattern> ParsePattern(std::string_view pattern) {
  if (pattern.empty() || pattern == "*" || pattern.size() > 512) return std::nullopt;
  ParsedPattern out;
  std::string_view rest = pattern;
  if (const size_t sep = rest.find("://"); sep != std::string_view::npos) {
    for (char c : rest.substr(0, sep)) out.scheme.push_back(Lower(c));
    rest.remove_prefix(sep + 3);
    if (out.scheme != "*" && out.scheme != "http" && out.scheme != "https") return std::nullopt;
  }
  // A trailing "/" or "/*" path is allowed (Chromium writes none for origins).
  if (const size_t slash = rest.find('/'); slash != std::string_view::npos) {
    const std::string_view path = rest.substr(slash);
    if (path != "/" && path != "/*") return std::nullopt;
    rest = rest.substr(0, slash);
  }
  if (rest.substr(0, kDomainWildcard.size()) == kDomainWildcard) {
    out.subdomains = true;
    rest.remove_prefix(kDomainWildcard.size());
  }
  if (!rest.empty() && rest.back() == '*' && rest.size() >= 2 && rest[rest.size() - 2] == ':') {
    out.port = "*";
    rest.remove_suffix(2);
  }
  std::string host;
  std::string port;
  if (!SplitHostPort(rest, &host, &port) || !IsValidHost(host)) return std::nullopt;
  if (out.port.empty()) out.port = port;
  out.host = std::move(host);
  return out;
}

}  // namespace

bool PatternMatchesOrigin(std::string_view pattern, std::string_view origin) {
  const std::optional<ParsedPattern> p = ParsePattern(pattern);
  if (!p) return false;
  std::string scheme;
  std::string_view authority;
  SplitUrl(origin, &scheme, &authority);
  std::string host;
  std::string port;
  if (scheme.empty() || !SplitHostPort(authority, &host, &port)) return false;
  if (port.empty()) port = scheme == "https" ? "443" : "80";
  if (!p->scheme.empty() && p->scheme != "*" && p->scheme != scheme) return false;
  if (!p->port.empty() && p->port != "*") {
    if (p->port != port) return false;
  } else if (p->port.empty() && !p->scheme.empty() && p->scheme != "*") {
    // "https://x.example" without a port means the scheme's default port.
    if (port != (p->scheme == "https" ? "443" : "80")) return false;
  }
  if (host == p->host) return true;
  return p->subdomains && host.size() > p->host.size() &&
         host.compare(host.size() - p->host.size(), p->host.size(), p->host) == 0 &&
         host[host.size() - p->host.size() - 1] == '.';
}

std::string PatternSiteKey(std::string_view pattern) {
  const std::optional<ParsedPattern> p = ParsePattern(pattern);
  if (!p) return {};
  return CookieSiteKey(p->host);
}

std::string PatternOrigin(std::string_view pattern) {
  const std::optional<ParsedPattern> p = ParsePattern(pattern);
  if (!p || p->subdomains || (p->scheme != "http" && p->scheme != "https") || p->port == "*") {
    return {};
  }
  std::string out = p->scheme + "://" + p->host;
  const std::string default_port = p->scheme == "https" ? "443" : "80";
  if (!p->port.empty() && p->port != default_port) out += ":" + p->port;
  return out;
}

}  // namespace veyra::privacy
