// Validation of user shortcuts (pinned new tab page tiles). CEF-free, unit
// tested. Only plain http(s) URLs are accepted: no javascript:, data:, file:,
// veyra:// or chrome:// targets, no embedded credentials.
// Covers: NTP-003 (pinned tiles), SEC (bridge argument validation)

#pragma once

#include <string>
#include <string_view>

namespace veyra::newtab {

inline constexpr size_t kMaxShortcutUrlBytes = 2048;
inline constexpr size_t kMaxShortcutTitleChars = 80;
inline constexpr size_t kMaxShortcuts = 24;

// Returns the canonical URL for |input|, or "" if it is not acceptable.
//  - Trims surrounding whitespace; "example.com/x" (no "://") gets "https://"
//    ("http://" for localhost, 127.0.0.1, [::1] and *.localhost).
//  - Scheme must be http or https (any case; lowercased).
//  - Authority: host (letters, digits, '-', '.', '_', non-ASCII for IDN, or a
//    bracketed IPv6 literal) with an optional numeric port 1..65535. Host is
//    lowercased (ASCII). No user:password@.
//  - No whitespace or control characters anywhere; at most 2048 bytes.
//  - An empty path becomes "/" ("https://example.com" -> "https://example.com/").
std::string NormalizeShortcutUrl(std::string_view input);

// Display title: cleaned (CleanText) and capped at 80 code points. May be
// empty (the page then shows the host).
std::string CleanShortcutTitle(std::string_view input);

}  // namespace veyra::newtab
