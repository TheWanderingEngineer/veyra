#include "app/core/error_pages.h"

#include <algorithm>
#include <charconv>
#include <cstdio>

#include "app/core/internal_pages.h"

namespace veyra {
namespace {

// net::Error values (net/base/net_error_list.h), duplicated so this file
// stays CEF-free.
constexpr int kErrAborted = -3;
constexpr int kErrTimedOut = -7;
constexpr int kErrSocketNotConnected = -15;
constexpr int kErrBlockedByClient = -20;
constexpr int kErrNetworkChanged = -21;
constexpr int kErrBlockedByAdministrator = -22;
constexpr int kErrConnectionClosed = -100;
constexpr int kErrConnectionReset = -101;
constexpr int kErrConnectionRefused = -102;
constexpr int kErrConnectionAborted = -103;
constexpr int kErrConnectionFailed = -104;
constexpr int kErrNameNotResolved = -105;
constexpr int kErrInternetDisconnected = -106;
constexpr int kErrSslProtocolError = -107;
constexpr int kErrAddressInvalid = -108;
constexpr int kErrAddressUnreachable = -109;
constexpr int kErrSslClientAuthCertNeeded = -110;
constexpr int kErrTunnelConnectionFailed = -111;
constexpr int kErrNoSslVersionsEnabled = -112;
constexpr int kErrSslVersionOrCipherMismatch = -113;
constexpr int kErrBadSslClientAuthCert = -117;
constexpr int kErrConnectionTimedOut = -118;
constexpr int kErrSocksConnectionFailed = -120;
constexpr int kErrSocksConnectionHostUnreachable = -121;
constexpr int kErrProxyConnectionFailed = -130;
constexpr int kErrNameResolutionFailed = -137;
constexpr int kErrSslHandshakeNotCompleted = -148;
constexpr int kErrSslPinnedKeyNotInCertChain = -150;
constexpr int kErrSslObsoleteCipher = -172;
constexpr int kErrCertBegin = -200;  // Certificate errors: -200 .. -299.
constexpr int kErrCertEnd = -299;
constexpr int kErrEmptyResponse = -324;
constexpr int kErrCacheMiss = -400;  // POST resubmission prompt.
constexpr int kErrDnsBegin = -800;  // DNS errors: -800 .. -899.
constexpr int kErrDnsEnd = -899;

bool IsUnreserved(char c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
         (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' ||
         c == '~';
}

std::string PercentEncode(std::string_view s) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(s.size() * 3);
  for (char c : s) {
    if (IsUnreserved(c)) {
      out.push_back(c);
    } else {
      const auto b = static_cast<unsigned char>(c);
      out.push_back('%');
      out.push_back(kHex[b >> 4]);
      out.push_back(kHex[b & 0xF]);
    }
  }
  return out;
}

int HexValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// Strict: malformed escapes and NUL bytes fail. '+' stays '+'.
bool PercentDecode(std::string_view s, std::string* out) {
  out->clear();
  out->reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    char c = s[i];
    if (c == '%') {
      if (i + 2 >= s.size()) return false;
      const int hi = HexValue(s[i + 1]);
      const int lo = HexValue(s[i + 2]);
      if (hi < 0 || lo < 0) return false;
      c = static_cast<char>(hi * 16 + lo);
      i += 2;
    }
    if (c == '\0') return false;
    out->push_back(c);
  }
  return true;
}

// Lowercased scheme of |url| ("" if none).
std::string SchemeOf(std::string_view url) {
  const size_t colon = url.find(':');
  if (colon == std::string_view::npos || colon == 0) return {};
  std::string scheme(url.substr(0, colon));
  for (char& c : scheme) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                    c == '+' || c == '-' || c == '.';
    if (!ok) return {};
  }
  return scheme;
}

bool HasControlChars(std::string_view s) {
  return std::any_of(s.begin(), s.end(), [](char c) {
    const auto b = static_cast<unsigned char>(c);
    return b < 0x20 || b == 0x7F;
  });
}

bool IsHexNonce(std::string_view s) {
  if (s.size() > 64) return false;
  return std::all_of(s.begin(), s.end(),
                     [](char c) { return HexValue(c) >= 0; });
}

}  // namespace

std::string_view ErrorPageKindName(ErrorPageKind kind) {
  switch (kind) {
    case ErrorPageKind::kOffline: return "offline";
    case ErrorPageKind::kDns: return "dns";
    case ErrorPageKind::kConnection: return "connection";
    case ErrorPageKind::kTimeout: return "timeout";
    case ErrorPageKind::kSsl: return "ssl";
    case ErrorPageKind::kGeneric: return "generic";
    case ErrorPageKind::kCrashed: return "crashed";
    case ErrorPageKind::kVpn: return "vpn";
  }
  return "generic";
}

bool ParseErrorPageKind(std::string_view name, ErrorPageKind* out) {
  static constexpr ErrorPageKind kAll[] = {
      ErrorPageKind::kOffline, ErrorPageKind::kDns,
      ErrorPageKind::kConnection, ErrorPageKind::kTimeout,
      ErrorPageKind::kSsl, ErrorPageKind::kGeneric, ErrorPageKind::kCrashed,
      ErrorPageKind::kVpn};
  for (ErrorPageKind kind : kAll) {
    if (ErrorPageKindName(kind) == name) {
      *out = kind;
      return true;
    }
  }
  return false;
}

bool ShouldShowErrorPage(int net_error) {
  if (net_error >= 0) return false;  // OK (or not an error at all).
  if (net_error <= kErrCertBegin && net_error >= kErrCertEnd) {
    return false;  // Certificate interstitial (SEC-005, UI-041).
  }
  switch (net_error) {
    case kErrAborted:                     // Stop, downloads, cancelled loads.
    case kErrBlockedByClient:             // Veyra/Shields, Safe Browsing,
                                          // HTTPS-Only interstitials.
    case kErrBlockedByAdministrator:      // Policy page.
    case kErrSslClientAuthCertNeeded:     // Client certificate selection.
    case kErrSslPinnedKeyNotInCertChain:  // Pinning interstitial.
    case kErrCacheMiss:                   // "Confirm form resubmission".
      return false;
    default:
      return true;
  }
}

ErrorPageKind ErrorKindForNetError(int net_error) {
  if (net_error <= kErrDnsBegin && net_error >= kErrDnsEnd) {
    return ErrorPageKind::kDns;
  }
  switch (net_error) {
    case kErrInternetDisconnected:
      return ErrorPageKind::kOffline;
    case kErrNameNotResolved:
    case kErrNameResolutionFailed:
      return ErrorPageKind::kDns;
    case kErrTimedOut:
    case kErrConnectionTimedOut:
      return ErrorPageKind::kTimeout;
    case kErrConnectionClosed:
    case kErrConnectionReset:
    case kErrConnectionRefused:
    case kErrConnectionAborted:
    case kErrConnectionFailed:
    case kErrAddressInvalid:
    case kErrAddressUnreachable:
    case kErrSocketNotConnected:
    case kErrNetworkChanged:
    case kErrTunnelConnectionFailed:
    case kErrSocksConnectionFailed:
    case kErrSocksConnectionHostUnreachable:
    case kErrProxyConnectionFailed:
    case kErrEmptyResponse:
      return ErrorPageKind::kConnection;
    case kErrSslProtocolError:
    case kErrNoSslVersionsEnabled:
    case kErrSslVersionOrCipherMismatch:
    case kErrBadSslClientAuthCert:
    case kErrSslHandshakeNotCompleted:
    case kErrSslObsoleteCipher:
      return ErrorPageKind::kSsl;
    default:
      return ErrorPageKind::kGeneric;
  }
}

bool IsErrorPageTargetUrl(std::string_view url) {
  if (url.empty() || url.size() > kMaxErrorPageTargetUrl) return false;
  if (HasControlChars(url)) return false;
  const std::string scheme = SchemeOf(url);
  return scheme == "http" || scheme == "https" || scheme == "file";
}

bool IsCrashPageTargetUrl(std::string_view url) {
  if (url.empty() || url.size() > kMaxErrorPageTargetUrl) return false;
  if (HasControlChars(url) || IsVeyraUrl(url)) return false;
  const std::string scheme = SchemeOf(url);
  return !scheme.empty() && scheme != "javascript";
}

std::string SanitizeErrorCodeName(std::string_view name) {
  if (name.size() > 64) return {};
  const bool ok = std::all_of(name.begin(), name.end(), [](char c) {
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
  });
  return ok ? std::string(name) : std::string();
}

std::string BuildErrorPageUrl(const ErrorPageParams& params) {
  std::string url = kErrorPageUrlPrefix;
  url += "?kind=";
  url += ErrorPageKindName(params.kind);
  url += "&code=";
  url += std::to_string(params.code);
  const std::string name = SanitizeErrorCodeName(params.code_name);
  if (!name.empty()) {
    url += "&name=";
    url += name;
  }
  url += "&url=";
  url += PercentEncode(params.url);
  if (!params.nonce.empty() && IsHexNonce(params.nonce)) {
    url += "&n=";
    url += params.nonce;
  }
  return url;
}

bool IsErrorPageUrl(std::string_view url) {
  return InternalPageHost(url) == kErrorPageHost;
}

bool ParseErrorPageUrl(std::string_view url, ErrorPageParams* out) {
  if (!IsErrorPageUrl(url)) return false;
  const size_t q = url.find('?');
  if (q == std::string_view::npos) return false;
  // The path must be "/" (or empty): veyra://error/?... or veyra://error?...
  const std::string_view before = url.substr(0, q);
  if (before != "veyra://error/" && before != "veyra://error") return false;
  std::string_view query = url.substr(q + 1);
  if (const size_t hash = query.find('#'); hash != std::string_view::npos) {
    query = query.substr(0, hash);
  }

  ErrorPageParams result;
  bool have_kind = false, have_code = false, have_url = false;
  bool have_name = false, have_nonce = false;
  while (!query.empty()) {
    const size_t amp = query.find('&');
    const std::string_view pair = query.substr(0, amp);
    query = amp == std::string_view::npos ? std::string_view()
                                          : query.substr(amp + 1);
    const size_t eq = pair.find('=');
    if (eq == std::string_view::npos) continue;
    const std::string_view key = pair.substr(0, eq);
    std::string value;
    if (!PercentDecode(pair.substr(eq + 1), &value)) return false;
    if (key == "kind") {
      if (have_kind || !ParseErrorPageKind(value, &result.kind)) return false;
      have_kind = true;
    } else if (key == "code") {
      if (have_code || value.empty() || value.size() > 12) return false;
      int code = 0;
      const char* end = value.data() + value.size();
      const auto [ptr, ec] = std::from_chars(value.data(), end, code);
      if (ec != std::errc() || ptr != end) return false;
      result.code = code;
      have_code = true;
    } else if (key == "name") {
      if (have_name) return false;
      result.code_name = SanitizeErrorCodeName(value);
      if (result.code_name.size() != value.size()) return false;
      have_name = true;
    } else if (key == "url") {
      if (have_url) return false;
      result.url = std::move(value);  // Validated below, once kind is known.
      have_url = true;
    } else if (key == "n") {
      if (have_nonce || !IsHexNonce(value)) return false;
      result.nonce = std::move(value);
      have_nonce = true;
    }
  }
  if (!have_kind || !have_code || !have_url) return false;
  const bool url_ok = result.kind == ErrorPageKind::kCrashed
                          ? IsCrashPageTargetUrl(result.url)
                          : IsErrorPageTargetUrl(result.url);
  if (!url_ok) return false;
  *out = std::move(result);
  return true;
}

std::string ErrorPageDisplayUrl(std::string_view url) {
  ErrorPageParams params;
  if (ParseErrorPageUrl(url, &params)) return params.url;
  return std::string(url);
}

std::string JsStringLiteral(std::string_view s) {
  std::string out = "\"";
  for (char c : s) {
    const auto b = static_cast<unsigned char>(c);
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      case '<': out += "\\u003C"; break;
      case '>': out += "\\u003E"; break;
      case '&': out += "\\u0026"; break;
      case '\'': out += "\\u0027"; break;
      default:
        if (b < 0x20 || b == 0x7F) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04X", b);
          out += buf;
        } else {
          out.push_back(c);
        }
    }
  }
  // U+2028 / U+2029 (E2 80 A8 / E2 80 A9) end lines in older JS engines.
  for (size_t pos = 0; (pos = out.find("\xE2\x80\xA8", pos)) != std::string::npos;) {
    out.replace(pos, 3, "\\u2028");
  }
  for (size_t pos = 0; (pos = out.find("\xE2\x80\xA9", pos)) != std::string::npos;) {
    out.replace(pos, 3, "\\u2029");
  }
  out += "\"";
  return out;
}

}  // namespace veyra
