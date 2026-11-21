// URL rules for bookmarks (CEF-free, unit tested in
// tests/unit/bookmarks_url_test.cc). The feature canonicalizes URLs with
// CefParseURL first; these checks run on every URL that reaches the store.
// Covers: BMK-001, SEC (no javascript:/data: bookmarks)

#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace veyra::bookmarks {

inline constexpr size_t kMaxUrlBytes = 8192;
inline constexpr size_t kMaxTitleBytes = 4096;

// True for http, https, file and ftp URLs and for veyra:// internal tab
// pages (veyra://bookmarks/, ...). Never javascript:, data:, blob:, chrome:,
// the sidebar (veyra://ui/) or anything longer than kMaxUrlBytes. The scheme
// comparison is case-insensitive; |url| must have no surrounding spaces and
// no control characters.
bool IsBookmarkableUrl(std::string_view url);

// Text typed into the bookmark editor's URL field -> URL candidate: trims
// spaces; adds "https://" when there is no scheme ("example.com/a"). Does not
// validate (call IsBookmarkableUrl on the canonical result).
std::string FixupTypedUrl(std::string_view text);

// Trims ASCII whitespace and replaces control characters (newlines, tabs, ...)
// with spaces; cuts to kMaxTitleBytes on a UTF-8 boundary.
std::string CleanTitle(std::string_view title);

}  // namespace veyra::bookmarks
