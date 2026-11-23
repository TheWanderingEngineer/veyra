#include "app/core/url_input.h"

#include <algorithm>
#include <array>
#include <cctype>

namespace veyra {
namespace {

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
  return FillSearchTemplate(
      search_template.empty() ? kDefaultSearchTemplate : search_template, query);
}

// ResolveNavigationInput's work; |*is_search| tells which branch produced it.
std::string Resolve(std::string_view raw, std::string_view search_template,
                    bool* is_search) {
  *is_search = false;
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
      // veyra://about (UPD-008) is the settings page's About section, which
      // shows the Veyra, Chromium and CEF versions and the update status.
      const std::string rest = ToLower(text.substr(sep + 3));
      if (scheme == "veyra" && (rest == "about" || rest == "about/")) {
        return "veyra://settings/#about";
      }
      // LIC-002: Chromium's own pages for things Veyra has (they say
      // "Chromium" and show Chrome's settings) open Veyra's page instead.
      if (const std::string page = VeyraPageForChromeUrl(text); !page.empty()) return page;
      return std::string(text);
    }
    *is_search = true;
    return Search(text, search_template);
  }

  const std::string lower = ToLower(text);
  if (lower == "about:blank") return "about:blank";

  // Any whitespace means a search query.
  if (std::any_of(text.begin(), text.end(), IsSpace)) {
    *is_search = true;
    return Search(text, search_template);
  }

  const std::string host = ExtractHost(text);
  if (!host.empty()) {
    if (IsLocalHost(host)) return "http://" + std::string(text);
    if (LooksLikePublicHost(host)) return "https://" + std::string(text);
  }
  *is_search = true;
  return Search(text, search_template);
}

}  // namespace

std::string VeyraPageForChromeUrl(std::string_view url) {
  constexpr std::string_view kChrome = "chrome://";
  if (url.size() < kChrome.size() || ToLower(url.substr(0, kChrome.size())) != kChrome) return {};
  const std::string rest = ToLower(Trim(url.substr(kChrome.size())));
  const size_t end = rest.find_first_of("/?#");
  const std::string host = rest.substr(0, end);
  const std::string path = end == std::string::npos ? std::string() : rest.substr(end);
  if (host == "help" || (host == "settings" && StartsWith(path, "/help"))) {
    return "veyra://settings/#about";
  }
  if (host == "settings") return "veyra://settings/";
  if (host == "history") return "veyra://history/";
  if (host == "bookmarks") return "veyra://bookmarks/";
  if (host == "downloads") return "veyra://downloads/";
  if (host == "newtab" || host == "new-tab-page") return "veyra://newtab/";
  return {};
}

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

std::string ResolveNavigationInput(std::string_view raw) {
  return ResolveNavigationInput(raw, kDefaultSearchTemplate);
}

std::string ResolveNavigationInput(std::string_view raw,
                                   std::string_view search_template) {
  bool is_search = false;
  return Resolve(raw, search_template, &is_search);
}

bool IsNavigationInput(std::string_view text) {
  bool is_search = false;
  const std::string url = Resolve(text, kDefaultSearchTemplate, &is_search);
  return !url.empty() && !is_search;
}

// ------------------------------------------------------------- keywords

bool SearchKeyword::is_search() const {
  return HasQueryPlaceholder(url_template);
}

bool IsValidKeyword(std::string_view k) {
  if (k.empty() || k.size() > kMaxKeywordLength) return false;
  bool digits_and_dots_only = true;
  for (char c : k) {
    const bool lower = c >= 'a' && c <= 'z';
    const bool digit = c >= '0' && c <= '9';
    if (!lower && !digit && c != '.' && c != '-' && c != '_') return false;
    if (!digit && c != '.') digits_and_dots_only = false;
  }
  // "1", "10.0.0.1": numbers and IPv4-like words stay what they are.
  if (digits_and_dots_only) return false;
  if (k.front() == '.' || k.back() == '.' || k.find("..") != std::string_view::npos) {
    return false;
  }
  // Never a name OMN-015 always navigates to.
  return !IsLocalHost(k);
}

std::string NormalizeKeyword(std::string_view keyword) {
  std::string k = ToLower(Trim(keyword));
  return IsValidKeyword(k) ? k : std::string();
}

bool HasQueryPlaceholder(std::string_view url_template) {
  return url_template.find("{q}") != std::string_view::npos ||
         url_template.find("%s") != std::string_view::npos;
}

std::string FillSearchTemplate(std::string_view url_template,
                               std::string_view query) {
  const std::string encoded = EncodeQueryComponent(query);
  std::string out;
  out.reserve(url_template.size() + encoded.size());
  bool replaced = false;
  for (size_t i = 0; i < url_template.size();) {
    if (url_template.compare(i, 3, "{q}") == 0) {
      out += encoded;
      i += 3;
      replaced = true;
    } else if (url_template.compare(i, 2, "%s") == 0) {
      out += encoded;
      i += 2;
      replaced = true;
    } else {
      out.push_back(url_template[i++]);
    }
  }
  if (!replaced) out += encoded;
  return out;
}

KeywordMatch MatchKeyword(std::string_view raw,
                          const std::vector<SearchKeyword>& keywords) {
  KeywordMatch match;
  const std::string_view text = Trim(raw);
  if (text.empty() || keywords.empty()) return match;
  size_t end = 0;
  while (end < text.size() && !IsSpace(text[end])) ++end;
  const std::string word = ToLower(text.substr(0, end));
  if (!IsValidKeyword(word)) return match;  // Also rules out "https://...".
  const std::string_view query = Trim(text.substr(end));
  for (const SearchKeyword& k : keywords) {
    if (k.keyword != word) continue;
    // A search needs a query; a plain bookmark must be typed alone.
    if (k.is_search() != !query.empty()) continue;
    match.keyword = &k;
    match.query = std::string(query);
    return match;
  }
  return match;
}

std::string ResolveNavigationInput(std::string_view text,
                                   const SearchSettings& search) {
  const KeywordMatch match = MatchKeyword(text, search.keywords);
  if (match.keyword) {
    if (match.keyword->is_search()) {
      return FillSearchTemplate(match.keyword->url_template, match.query);
    }
    // A bookmark keyword typed alone, unless the word is a navigation.
    if (!IsNavigationInput(text)) return match.keyword->url_template;
  }
  return ResolveNavigationInput(text, search.default_template);
}

std::string ResolveSearchInput(std::string_view raw,
                               const SearchSettings& search) {
  const std::string_view text = Trim(raw);
  if (text.empty()) return {};
  return Search(text, search.default_template);
}

}  // namespace veyra
