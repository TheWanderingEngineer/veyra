// Which saved logins a frame may be offered (PWD-002). No CEF dependency (unit tested:
// tests/unit/passwords_origin_test.cc).
//
// Origins are "scheme://host[:port]" (http or https, lowercase host, default port dropped), as
// privacy::NormalizeOrigin writes them. Rules:
//   - exact: the entry's origin is the frame's origin; an http entry also matches the https page of
//     the same host and port (the site moved to HTTPS). Never an https entry on an http page.
//   - same site: another host with the same registrable domain ("login.example.com" for
//     "www.example.com"), same scheme (or http entry on an https page), same port. Shown with the
//     entry's host ("from login.example.com"); never for IP addresses or single-label hosts.
//
// There is no public-suffix list outside Chromium (see site_keys.h), so RegistrableDomain() is an
// approximation: the last two labels, or three when the last two are a known multi-label public
// suffix (co.uk, com.au, github.io, ...) or look like one (a two-letter country code under a short
// generic second level: "co", "com", "net", "org", "gov", "edu", "ac", "or", "ne", "go"). An unknown
// hosting suffix can therefore make two different sites look like one: same-site logins are only
// listed with their host, never filled without the user picking them (docs/KNOWN_GAPS.md).

#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace veyra::passwords {

// The origin of a frame or page URL: only http(s) URLs with an explicit scheme; nullopt otherwise.
std::optional<std::string> WebOriginOfUrl(std::string_view url);

// User input ("example.com", "https://login.example.com/path") -> origin; https when no scheme.
std::optional<std::string> OriginFromUserInput(std::string_view input);

// "host[:port]" of an origin ("" if it is not one).
std::string OriginHost(std::string_view origin);
// "http" / "https" ("" if not an origin).
std::string OriginScheme(std::string_view origin);

// See above. "" for IP literals and single-label hosts ("localhost").
std::string RegistrableDomain(std::string_view host);

enum class MatchKind { kNone, kExact, kSameSite };
MatchKind MatchOrigin(std::string_view entry_origin, std::string_view frame_origin);

// Whether a subframe at |frame_origin| inside a page at |top_origin| may use the password manager
// at all: the same origin, or the same scheme and registrable domain.
bool FrameAllowed(std::string_view frame_origin, std::string_view top_origin);

}  // namespace veyra::passwords
