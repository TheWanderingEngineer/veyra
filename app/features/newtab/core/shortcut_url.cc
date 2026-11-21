#include "app/features/newtab/core/shortcut_url.h"

#include "app/features/newtab/core/newtab_config.h"

namespace veyra::newtab {
namespace {

char Lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }
bool IsDigit(char c) { return c >= '0' && c <= '9'; }
bool IsAlnum(char c) {
  return IsDigit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
bool IsHex(char c) {
  return IsDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
bool IsWhitespace(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

std::string_view Trim(std::string_view s) {
  while (!s.empty() && IsWhitespace(s.front())) s.remove_prefix(1);
  while (!s.empty() && IsWhitespace(s.back())) s.remove_suffix(1);
  return s;
}

bool ValidHost(std::string_view host) {
  if (host.empty() || host.size() > 253) return false;
  if (host.front() == '[') {
    // IPv6 literal: [hex:hex::...] (optionally with an embedded IPv4 tail).
    if (host.size() < 4 || host.back() != ']') return false;
    bool colon = false;
    for (char c : host.substr(1, host.size() - 2)) {
      if (c == ':') colon = true;
      else if (!IsHex(c) && c != '.') return false;
    }
    return colon;
  }
  if (host.front() == '.' || host.front() == '-') return false;
  for (char c : host) {
    const auto u = static_cast<unsigned char>(c);
    if (u >= 0x80) continue;  // IDN (UTF-8); Chromium converts to punycode.
    if (!IsAlnum(c) && c != '-' && c != '.' && c != '_') return false;
  }
  return host.find("..") == std::string_view::npos;
}

bool IsLocalHost(std::string_view host) {
  std::string h;
  for (char c : host) h.push_back(Lower(c));
  const std::string_view suffix = ".localhost";
  return h == "localhost" || h == "127.0.0.1" || h == "[::1]" ||
         (h.size() > suffix.size() &&
          h.compare(h.size() - suffix.size(), suffix.size(), suffix) == 0);
}

}  // namespace

std::string NormalizeShortcutUrl(std::string_view input) {
  std::string_view s = Trim(input);
  if (s.empty() || s.size() > kMaxShortcutUrlBytes) return {};
  for (char c : s) {
    const auto u = static_cast<unsigned char>(c);
    if (u <= 0x20 || u == 0x7F) return {};  // Whitespace and controls.
  }

  std::string scheme;
  std::string_view rest;
  const size_t sep = s.find("://");
  if (sep == std::string_view::npos) {
    scheme = "https";
    rest = s;
  } else {
    for (char c : s.substr(0, sep)) scheme.push_back(Lower(c));
    rest = s.substr(sep + 3);
  }
  if (scheme != "http" && scheme != "https") return {};

  const size_t auth_end = rest.find_first_of("/?#");
  std::string_view authority = rest.substr(0, auth_end);
  const std::string_view tail =
      auth_end == std::string_view::npos ? std::string_view() : rest.substr(auth_end);
  if (authority.find('@') != std::string_view::npos) return {};
  if (authority.find('\\') != std::string_view::npos) return {};

  std::string_view host = authority;
  std::string_view port;
  if (!authority.empty() && authority.front() == '[') {
    const size_t close = authority.find(']');
    if (close == std::string_view::npos) return {};
    host = authority.substr(0, close + 1);
    const std::string_view after = authority.substr(close + 1);
    if (!after.empty()) {
      if (after.front() != ':') return {};
      port = after.substr(1);
      if (port.empty()) return {};
    }
  } else if (const size_t colon = authority.rfind(':');
             colon != std::string_view::npos) {
    host = authority.substr(0, colon);
    port = authority.substr(colon + 1);
    if (port.empty()) return {};
  }
  if (!ValidHost(host)) return {};
  if (!port.empty()) {
    if (port.size() > 5) return {};
    int value = 0;
    for (char c : port) {
      if (!IsDigit(c)) return {};
      value = value * 10 + (c - '0');
    }
    if (value < 1 || value > 65535) return {};
  }

  // Local development servers rarely speak TLS: "localhost:5173" means http.
  if (sep == std::string_view::npos && IsLocalHost(host)) scheme = "http";

  std::string out = scheme + "://";
  for (char c : host) out.push_back(Lower(c));
  if (!port.empty()) {
    out.push_back(':');
    out.append(port);
  }
  if (tail.empty() || tail.front() != '/') out.push_back('/');
  if (tail.find('\\') != std::string_view::npos) return {};
  out.append(tail);
  if (out.size() > kMaxShortcutUrlBytes) return {};
  return out;
}

std::string CleanShortcutTitle(std::string_view input) {
  return CleanText(input, kMaxShortcutTitleChars);
}

}  // namespace veyra::newtab
