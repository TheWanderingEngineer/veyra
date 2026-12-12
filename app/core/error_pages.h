// Themed error pages (UI-040) and the crashed-tab page.
//
// When a tab's main-frame load fails, Chromium commits its own error page for
// the failed URL. Veyra then replaces that history entry with
// veyra://error/?kind=..&code=..&name=..&url=..&n=.. (see
// docs/adr/0010-feature-plugins-and-internal-pages.md and
// app/core/veyra_window.cc, OnLoadError). The tab keeps reporting the failed
// URL to the sidebar and to features, and Reload/Retry loads that URL again.
//
// Trust model (SEC-006): only Veyra navigates to veyra://error/: the window
// allows one exact URL (with a random nonce) once per failure, plus
// back/forward to entries created that way. Everything the page reads from
// its URL is rendered as plain text and validated again in the page.
//
// Certificate errors, Safe Browsing and other interstitials, ERR_ABORTED
// (user stop, downloads, cancelled navigations) and requests blocked by Veyra
// itself never get an error page (ShouldShowErrorPage).
//
// Pure string helpers (no CEF): unit tested in tests/unit/error_pages_test.cc.

#pragma once

#include <string>
#include <string_view>

namespace veyra {

inline constexpr char kErrorPageHost[] = "error";
inline constexpr char kErrorPageUrlPrefix[] = "veyra://error/";

// Longest failed URL the error page carries; longer ones keep Chromium's page.
inline constexpr size_t kMaxErrorPageTargetUrl = 8192;

enum class ErrorPageKind {
  kOffline,     // No internet connection.
  kDns,         // The host name could not be resolved.
  kConnection,  // Refused, reset, closed, unreachable.
  kTimeout,     // The server took too long.
  kSsl,         // TLS protocol failure that is not a certificate error.
  kGeneric,     // Anything else.
  kCrashed,     // The tab's renderer process ended unexpectedly.
  kVpn,         // VPN-004: the VPN is on and its tunnel is not up (kill switch); app/features/vpn decides.
};

// "offline", "dns", "connection", "timeout", "ssl", "generic", "crashed", "vpn".
std::string_view ErrorPageKindName(ErrorPageKind kind);
// Inverse of ErrorPageKindName; false for unknown names.
bool ParseErrorPageKind(std::string_view name, ErrorPageKind* out);

// Should a failed main-frame load with this net error (negative
// net::Error value) be replaced by Veyra's error page? False for OK,
// ERR_ABORTED (stop, downloads, cancelled navigations), certificate errors
// (Chromium's interstitial, SEC-005/UI-041), Safe Browsing / blocked by client
// or administrator, and client-certificate requests.
bool ShouldShowErrorPage(int net_error);

// The page kind for a net error that ShouldShowErrorPage() accepts.
ErrorPageKind ErrorKindForNetError(int net_error);

// May |url| (the failed URL) be carried by an error page? http(s) and file
// URLs up to kMaxErrorPageTargetUrl bytes. Crashed pages accept any URL that
// is not a veyra:// URL (see IsCrashPageTargetUrl).
bool IsErrorPageTargetUrl(std::string_view url);
bool IsCrashPageTargetUrl(std::string_view url);

struct ErrorPageParams {
  ErrorPageKind kind = ErrorPageKind::kGeneric;
  int code = 0;            // net::Error (negative) or the crash exit code.
  std::string code_name;   // e.g. "ERR_CONNECTION_REFUSED"; [A-Z0-9_]{0,64}.
  std::string url;         // The failed URL (shown as text, reloaded on Retry).
  std::string nonce;       // Random hex, makes each error page URL unique.
};

// Keeps only names made of [A-Z0-9_] (max 64 chars); anything else -> "".
std::string SanitizeErrorCodeName(std::string_view name);

// veyra://error/?kind=..&code=..&name=..&url=..&n=.. with every value
// percent-encoded (only [A-Za-z0-9-._~] stay as they are).
std::string BuildErrorPageUrl(const ErrorPageParams& params);

// Parses a URL built by BuildErrorPageUrl. False if |url| is not a
// veyra://error/ URL or kind/code/url are missing or invalid.
bool ParseErrorPageUrl(std::string_view url, ErrorPageParams* out);

// True for any veyra://error URL (valid or not).
bool IsErrorPageUrl(std::string_view url);

// The URL a tab reports while it shows |url|: the failed URL for a valid
// error page URL, |url| itself otherwise.
std::string ErrorPageDisplayUrl(std::string_view url);

// |s| as a JavaScript string literal (double quotes; <, >, &, quotes,
// backslashes, control and line/paragraph separators escaped).
std::string JsStringLiteral(std::string_view s);

}  // namespace veyra
