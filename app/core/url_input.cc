#include "app/core/url_input.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <mutex>

namespace veyra {
namespace {

std::mutex& TemplateMutex() {
  static std::mutex* mutex = new std::mutex();  // Leaked: no exit-time dtor.
  return *mutex;
}

std::string& TemplateStorage() {
  static std::string* value = new std::string(kDefaultSearchTemplate);
  return *value;
}

bool IsSpace(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' ||
         c == '\v';
}

std::string_view Trim(std::string_view s) {
  while (!s.empty() && IsSpace(s.front())) s.remove_prefix(1);
  while (!s.empty() && IsSpace(s.back())) s.remove_suffix(1);
  return s;
}

std::string ToLower(std::string_view s) {
  std::string out(s);
  std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return out;
}

bool EndsWith(std::string_view s, std::string_view suffix) {
  return s.size() >= suffix.size() &&
         s.substr(s.size() - suffix.size()) == suffix;
}

bool StartsWith(std::string_view s, std::string_view prefix) {
  return s.size() >= prefix.size() && s.substr(0, prefix.size()) == prefix;
}

// Schemes that may be typed directly. Anything else is treated as text.
bool IsAllowedTypedScheme(std::string_view scheme) {
  static constexpr std::array<std::string_view, 7> kSchemes = {
      "http",   "https",    "veyra",           "file",
      "chrome", "devtools", "chrome-extension"};
  return std::find(kSchemes.begin(), kSchemes.end(), scheme) != kSchemes.end();
}

bool IsIPv4(std::string_view host) {
  int parts = 0;
  size_t i = 0;
  while (i <= host.size()) {
    size_t j = host.find('.', i);
    if (j == std::string_view::npos) j = host.size();
    std::string_view part = host.substr(i, j - i);
    if (part.empty() || part.size() > 3) return false;
    int value = 0;
    for (char c : part) {
      if (!std::isdigit(static_cast<unsigned char>(c))) return false;
      value = value * 10 + (c - '0');
    }
    if (value > 255) return false;
    ++parts;
    i = j + 1;
    if (j == host.size()) break;
  }
  return parts == 4;
}

bool IsValidHostnameChars(std::string_view host) {
  if (host.empty() || host.front() == '.' || host.back() == '.' ||
      host.front() == '-') {
    return false;
  }
  for (char c : host) {
    const unsigned char uc = static_cast<unsigned char>(c);
    // Allow non-ASCII bytes (IDN input); Chromium handles IDN conversion.
    if (!(std::isalnum(uc) || c == '-' || c == '.' || uc >= 0x80)) return false;
  }
  return host.find("..") == std::string_view::npos;
}

bool IsLocalHost(std::string_view host) {
  return host == "localhost" || EndsWith(host, ".localhost") ||
         EndsWith(host, ".local") || EndsWith(host, ".test") ||
         EndsWith(host, ".internal") || IsIPv4(host) ||
         (StartsWith(host, "[") && EndsWith(host, "]"));
}

// Extracts the host from input without a scheme ("example.com:8080/path").
std::string ExtractHost(std::string_view text) {
  size_t end = text.find_first_of("/?#");
  std::string_view authority =
      end == std::string_view::npos ? text : text.substr(0, end);
  // Drop userinfo.
  size_t at = authority.rfind('@');
  if (at != std::string_view::npos) authority = authority.substr(at + 1);
  if (StartsWith(authority, "[")) {
    size_t close = authority.find(']');
    if (close == std::string_view::npos) return {};
    return ToLower(authority.substr(0, close + 1));
  }
  size_t colon = authority.rfind(':');
  if (colon != std::string_view::npos) {
    std::string_view port = authority.substr(colon + 1);
    if (port.empty() ||
        !std::all_of(port.begin(), port.end(), [](char c) {
          return std::isdigit(static_cast<unsigned char>(c));
        })) {
      return {};
    }
    authority = authority.substr(0, colon);
  }
  return ToLower(authority);
}

bool LooksLikePublicHost(std::string_view host) {
  if (!IsValidHostnameChars(host)) return false;
  size_t dot = host.rfind('.');
  if (dot == std::string_view::npos) return false;
  std::string_view tld = host.substr(dot + 1);
  if (tld.size() < 2) return false;
  return std::all_of(tld.begin(), tld.end(), [](char c) {
    const unsigned char uc = static_cast<unsigned char>(c);
    return std::isalpha(uc) || uc >= 0x80 || c == '-';
  });
}

std::string Search(std::string_view query, std::string_view search_template) {
  std::string out(search_template);
  const std::string encoded = EncodeQueryComponent(query);
  size_t pos = out.find("{q}");
  if (pos == std::string::npos) return out + encoded;
  out.replace(pos, 3, encoded);
  return out;
}

}  // namespace

std::string EncodeQueryComponent(std::string_view text) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(text.size() * 3);
  for (char c : text) {
    const unsigned char uc = static_cast<unsigned char>(c);
    if (std::isalnum(uc) || c == '-' || c == '_' || c == '.' || c == '~') {
      out.push_back(c);
    } else if (c == ' ') {
      out.push_back('+');
    } else {
      out.push_back('%');
      out.push_back(kHex[uc >> 4]);
      out.push_back(kHex[uc & 0x0F]);
    }
  }
  return out;
}

void SetSearchTemplate(std::string_view search_template) {
  std::lock_guard<std::mutex> lock(TemplateMutex());
  TemplateStorage() = search_template.empty()
                          ? std::string(kDefaultSearchTemplate)
                          : std::string(search_template);
}

std::string CurrentSearchTemplate() {
  std::lock_guard<std::mutex> lock(TemplateMutex());
  return TemplateStorage();
}

std::string ResolveNavigationInput(std::string_view raw) {
  return ResolveNavigationInput(raw, CurrentSearchTemplate());
}

std::string ResolveNavigationInput(std::string_view raw,
                                   std::string_view search_template) {
  const std::string_view text = Trim(raw);
  if (text.empty()) return {};

  // Explicit scheme://...
  const size_t sep = text.find("://");
  if (sep != std::string_view::npos && sep > 0) {
    const std::string scheme = ToLower(text.substr(0, sep));
    const bool scheme_chars_ok =
        std::all_of(scheme.begin(), scheme.end(), [](char c) {
          return std::isalnum(static_cast<unsigned char>(c)) || c == '+' ||
                 c == '-' || c == '.';
        });
    if (scheme_chars_ok && IsAllowedTypedScheme(scheme) &&
        text.find_first_of(" \t") == std::string_view::npos) {
      return std::string(text);
    }
    return Search(text, search_template);
  }

  const std::string lower = ToLower(text);
  if (lower == "about:blank") return "about:blank";

  // Any whitespace means a search query.
  if (std::any_of(text.begin(), text.end(), IsSpace)) {
    return Search(text, search_template);
  }

  const std::string host = ExtractHost(text);
  if (!host.empty()) {
    if (IsLocalHost(host)) return "http://" + std::string(text);
    if (LooksLikePublicHost(host)) return "https://" + std::string(text);
  }
  return Search(text, search_template);
}

}  // namespace veyra
