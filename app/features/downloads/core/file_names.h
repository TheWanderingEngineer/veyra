// Target file names for downloads and the Windows Mark-of-the-Web contents.
// CEF-free and filesystem-free (existence is a callback); unit tested in
// tests/unit/downloads_file_names_test.cc.
//
// Covers: DL-001 (save location), DL-003 (Zone.Identifier contents)

#pragma once

#include <functional>
#include <string>
#include <string_view>

namespace veyra::downloads {

inline constexpr size_t kMaxFileNameBytes = 200;

// A file name that is safe to create in a folder on Windows and macOS: no
// path parts, no control or bidirectional-override characters (which can
// disguise "evil‮txt.exe" as "evilexe.txt"), none of <>:"/\|?*, no
// trailing dots or spaces, no reserved device names (CON, NUL, COM1, ...),
// at most kMaxFileNameBytes bytes (UTF-8 aware, keeps the extension).
// Falls back to "download" if nothing usable is left.
std::string SanitizeFileName(std::string_view name);

// |dir| + separator + |name|, or "name (1).ext", "name (2).ext", ... (the
// first one |taken| says is free). Compound archive extensions stay together
// ("a (1).tar.gz"). |dir| may end with a separator.
std::string UniquePath(std::string_view dir, std::string_view name,
                       const std::function<bool(const std::string&)>& taken);

// The Zone.Identifier alternate data stream Windows uses as Mark-of-the-Web:
// ZoneId=3 (Internet), plus ReferrerUrl/HostUrl for http(s) URLs with the
// user name, password and fragment removed. Private downloads (and URLs of
// other schemes) only get "HostUrl=about:internet", like Chromium does in
// incognito, so no browsing data ends up on disk next to the file.
std::string BuildZoneIdentifier(std::string_view host_url, std::string_view referrer_url,
                                bool is_private);

// |url| without user info and fragment if it is a valid-looking http(s) URL,
// else empty. Exposed for tests.
std::string SanitizeUrlForMotw(std::string_view url);

}  // namespace veyra::downloads
