// Site and origin keys for the privacy feature (PERM-003, PERM-006, PERM-007,
// PRIV-010): user input -> host / origin, the content-setting patterns Veyra
// writes for cookie exceptions, and the cookie-domain -> site grouping of the
// cookie viewer. No CEF dependency (unit tested: tests/unit/privacy_site_keys_test.cc).
//
// A "site" here is a host name with a leading "www." removed, not a
// registrable domain: the viewer lists "accounts.example.com" and
// "example.com" separately. (Registrable domains from the Public Suffix List:
// app/features/passwords/core/public_suffix.h, used by the password manager.)

#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace veyra::privacy {

// True for a dotted IPv4 literal ("127.0.0.1") or a bracketed IPv6 literal
// ("[::1]").
bool IsIpLiteral(std::string_view host);

// User input or a URL -> lowercase host: trims, accepts "https://x.example/path",
// "x.example:8080" (port dropped), "[::1]", removes a trailing dot. With
// |strip_www| a leading "www." is removed. Labels [a-z0-9-_] of 1..63 chars,
// <= 253 chars in total. nullopt if invalid.
std::optional<std::string> NormalizeSite(std::string_view input, bool strip_www = true);

// User input or a URL -> "scheme://host[:port]" with scheme http or https
// (default https when the input has no scheme), lowercase host, default ports
// dropped. nullopt for other schemes or invalid hosts.
std::optional<std::string> NormalizeOrigin(std::string_view input);

// The site key of a cookie domain: lowercase, leading "." and "www." removed
// ("" if what remains is empty).
std::string CookieSiteKey(std::string_view cookie_domain);

// Chromium content-settings pattern for a site and all its subdomains:
// "[*.]example.com"; IP literals have no subdomains, so just the address.
std::string SitePattern(std::string_view site);

// Cookie rules of one site (PERM-006), stored as Chromium cookie exceptions
// in "profile.content_settings.exceptions.cookies":
//   kAllowThirdParty  "*,<site pattern>"  ALLOW: every embedded third party
//                     may use cookies while the top-level page is on the site
//                     (Chrome's "allowed to use third-party cookies" form);
//   kSessionOnly      "<site pattern>,*"  SESSION_ONLY: the site's cookies are
//                     cleared when Veyra closes;
//   kBlock            "<site pattern>,*"  BLOCK: the site may not use cookies.
enum class CookieRule { kDefault, kAllowThirdParty, kSessionOnly, kBlock };

std::string_view CookieRuleName(CookieRule rule);  // "default", "allow", "session", "block"
std::optional<CookieRule> ParseCookieRule(std::string_view name);

// Chromium ContentSetting values used in the exceptions dictionary.
inline constexpr int kContentSettingAllow = 1;
inline constexpr int kContentSettingBlock = 2;
inline constexpr int kContentSettingSessionOnly = 4;

// Dictionary key ("primary,secondary") for |rule| on |site|; "" for kDefault.
std::string CookieExceptionKey(CookieRule rule, std::string_view site);

// The (site, rule) a stored exception stands for, if it is one of the three
// shapes above with a matching setting value: "*,[*.]x.example" with 1,
// "[*.]x.example,*" with 2 or 4 (IP literals without "[*.]"). Other
// exceptions (Chromium's own, other scopes) return nullopt and are left alone.
struct ParsedCookieException {
  std::string site;
  CookieRule rule = CookieRule::kDefault;
};
std::optional<ParsedCookieException> ParseCookieException(std::string_view key, int setting);

// Keys that hold a rule for |site| (to remove before writing a new one).
bool IsCookieExceptionKeyFor(std::string_view key, std::string_view site);

// Chromium content-settings patterns as stored in the exceptions prefs
// ("https://example.com:443", "[*.]example.com", "http://[*.]x.test:8080",
// "example.com", "*"). Only the forms Chromium writes for web origins are
// understood; anything else (file: paths, "*" alone) is not site-specific.

// True if |pattern| is site-specific and matches |origin|
// ("scheme://host[:port]", as NormalizeOrigin returns).
bool PatternMatchesOrigin(std::string_view pattern, std::string_view origin);
// The site key of a site-specific pattern (host, "[*.]" and "www." removed),
// "" otherwise.
std::string PatternSiteKey(std::string_view pattern);
// The origin of a pattern naming exactly one origin ("https://x.example:443"
// -> "https://x.example"), "" for wildcards and host-only patterns.
std::string PatternOrigin(std::string_view pattern);

}  // namespace veyra::privacy
