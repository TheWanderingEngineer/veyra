// Resolves text typed into the address field into a URL to load.
// Pure C++ (no CEF dependency) so it can be unit-tested in isolation.
// Covers: OMN-001, OMN-005 (default engine), OMN-006 (keyword search),
// OMN-015, SEC-020 (https default)

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace veyra {

// Default search engine template (OMN-005: Brave Search). "{q}" is replaced by
// the URL-encoded query.
inline constexpr std::string_view kDefaultSearchTemplate =
    "https://search.brave.com/search?q={q}";

// Returns the URL to navigate to, or an empty string for empty input.
//  - Explicit URLs with an allowed scheme are returned unchanged.
//  - localhost, IP addresses and .local/.test/.internal/.localhost hosts are
//    treated as navigations over http:// (OMN-015).
//  - Other host-like input gets https:// (SEC-020).
//  - Everything else becomes a search using |search_template|
//    (kDefaultSearchTemplate when omitted or empty).
// The search engine is a per-profile setting (OMN-005, PRF-001): windows pass
// their profile's settings (FeatureHost::SetSearchTemplate and
// SetSearchKeywords, set by the search and bookmarks features).
std::string ResolveNavigationInput(std::string_view text);
std::string ResolveNavigationInput(std::string_view text,
                                   std::string_view search_template);

// True if ResolveNavigationInput(text) is a navigation, not a search (an
// explicit URL, a host, localhost/IP/.test..., about:blank). Empty: false.
// Used to keep typed URLs away from remote search suggestions (OMN-007).
bool IsNavigationInput(std::string_view text);

// LIC-002: the Veyra page that takes the place of a Chromium page with a
// Veyra equivalent (chrome://settings[/...], chrome://help, chrome://history,
// chrome://bookmarks, chrome://downloads, chrome://newtab): those say
// "Chromium" and show Chrome's own settings. "" for every other URL,
// including chrome:// pages without an equivalent (extensions, version, gpu).
// Typed input (ResolveNavigationInput) and every tab navigation
// (VeyraWindow::OnBeforeBrowse) use it.
std::string VeyraPageForChromeUrl(std::string_view url);

// application/x-www-form-urlencoded style encoding of a query component.
std::string EncodeQueryComponent(std::string_view text);

// ------------------------------------------------------- keywords (OMN-006)
//
// A keyword is a short word typed before a query: "yt cats" searches YouTube
// for "cats". Search engines (built-in and custom) and bookmarks can have one.
//  - A keyword followed by whitespace and a non-empty query searches with the
//    keyword's template ("{q}" or "%s" replaced by the encoded query).
//  - A bookmark keyword without a placeholder opens that bookmark when typed
//    alone ("news" -> https://news.example/), unless the text is itself a
//    navigation (it never shadows a host, OMN-015).
//  - Text with a scheme ("https://...") or without a query is never a keyword
//    search, and keywords can never be localhost, an IP address or a
//    .local/.test/.internal/.localhost name, so OMN-015 navigations stay
//    navigations.
//  - Keywords are 1..32 characters of a-z, 0-9, '.', '-', '_' (stored in
//    lowercase, matched case-insensitively). None of the command palette
//    prefixes (KEY-004: > @ * # ? /) is allowed, so the two never overlap.

inline constexpr size_t kMaxKeywordLength = 32;

struct SearchKeyword {
  std::string keyword;       // Normalized (NormalizeKeyword).
  std::string name;          // Shown in the address field's chip ("YouTube").
  std::string url_template;  // "{q}"/"%s" = query; none: a plain bookmark.
  std::string source;        // "engine:<id>" or "bookmark:<id>" (UI only).

  // A template with a query placeholder (a search, not a plain bookmark).
  bool is_search() const;
};

// Lowercase, trimmed |keyword| if it is a valid keyword, else "".
std::string NormalizeKeyword(std::string_view keyword);
bool IsValidKeyword(std::string_view keyword);  // Already normalized.

// |url_template| with every "{q}" and "%s" replaced by the encoded |query|
// (appended if it has no placeholder).
std::string FillSearchTemplate(std::string_view url_template,
                               std::string_view query);
// True if |url_template| contains "{q}" or "%s".
bool HasQueryPlaceholder(std::string_view url_template);

struct KeywordMatch {
  const SearchKeyword* keyword = nullptr;  // Null: no keyword applies.
  std::string query;                       // Trimmed; empty for a bookmark.
};

// The keyword |text| starts with (first match in |keywords| order wins), by
// the rules above. Does not look at whether the text is a navigation; use
// ResolveNavigationInput(text, SearchSettings) for the final URL.
KeywordMatch MatchKeyword(std::string_view text,
                          const std::vector<SearchKeyword>& keywords);

// A profile's address-bar search settings.
struct SearchSettings {
  std::string default_template;          // Empty: kDefaultSearchTemplate.
  std::vector<SearchKeyword> keywords;   // Earlier entries win.
};

// ResolveNavigationInput with keywords applied first (see above). This is
// what Enter in the address field uses (nav.go, tabs.new): authoritative.
std::string ResolveNavigationInput(std::string_view text,
                                   const SearchSettings& search);
// Always a search with the default engine, even for URL-like text (a search
// suggestion row picked in the address field). Empty for blank text.
std::string ResolveSearchInput(std::string_view text,
                               const SearchSettings& search);

}  // namespace veyra
