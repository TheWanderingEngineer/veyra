// URL and text helpers for the history feature. Pure C++ (no CEF, no SQLite)
// so they are unit tested in tests/unit/history_url_test.cc.
// Covers: HIS-001 (what is recorded), HIS-007 (excluded hosts), OMN-002

#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::history {

inline constexpr size_t kMaxUrlBytes = 8192;
inline constexpr size_t kMaxTitleBytes = 1024;
inline constexpr size_t kMaxHostBytes = 253;
inline constexpr size_t kMaxQueryBytes = 512;

// True if a committed main-frame URL belongs in history: http(s) and file
// URLs only. Internal and synthetic schemes (veyra:, about:, chrome:,
// devtools:, data:, blob:, chrome-extension:, javascript:, view-source:, ...)
// are never recorded, nor are URLs with embedded credentials (user:pass@) or
// longer than kMaxUrlBytes.
bool ShouldRecordUrl(std::string_view url);

// True if |title| of |url| is a live state rather than the page's name and is not stored: a workspace document's
// countdown ("12:34 · Focus", "1:05:00 · Paused": the Pomodoro page, WRK-006), which changes every second.
bool IsLiveTitle(std::string_view url, std::string_view title);

// Lowercase scheme without ':' ("https"), or "" if |url| has none.
std::string SchemeOf(std::string_view url);

// Lowercase host of a hierarchical URL ("www.example.com"; IPv6 keeps its
// brackets), without userinfo or port. "" if there is none (e.g. file:///).
std::string HostOf(std::string_view url);

// The part of |url| matched against typed text: the URL without its scheme
// and without a leading "www." ("https://www.github.com/a" ->
// "github.com/a"). Path case is preserved.
std::string UrlKey(std::string_view url);

// Typed omnibox text reduced the same way as UrlKey ("HTTPS://www.Git" ->
// "Git"). Leading whitespace is removed; trailing whitespace is kept.
std::string NormalizeTypedText(std::string_view text);

// |host| equals |pattern| or is a subdomain of it ("a.example.com" matches
// "example.com"; "badexample.com" does not).
bool HostMatches(std::string_view host, std::string_view pattern);

// Validates and normalizes a host typed by the user or sent over the bridge
// for "delete by site" / "never record": trims, lowercases, accepts a full URL
// ("https://www.example.com/x" -> "www.example.com"). Returns "" if the result
// is not a plausible host (letters, digits, '.', '-', '_', IPv6 brackets and
// ':' inside them; at most kMaxHostBytes).
std::string NormalizeHostInput(std::string_view input);

// FTS5 MATCH expression for |text|: every word becomes a quoted prefix term
// ("mdn csp" -> "\"mdn\"* \"csp\"*"), so FTS syntax in the input is inert.
// Words are split on ASCII punctuation and whitespace, like FTS5's unicode61
// tokenizer. At most 8 words. "" if there are none.
std::string BuildFtsQuery(std::string_view text);

// |text| cut to at most |max_bytes| without splitting a UTF-8 sequence.
std::string TruncateUtf8(std::string_view text, size_t max_bytes);

// True if |text| is valid UTF-8 (bridge strings are; this guards the store).
bool IsValidUtf8(std::string_view text);

}  // namespace veyra::history
