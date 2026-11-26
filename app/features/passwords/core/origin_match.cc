#include "app/features/passwords/core/origin_match.h"

#include <array>

#include "app/features/privacy/core/site_keys.h"

namespace veyra::passwords {
namespace {

bool StartsWithNoCase(std::string_view s, std::string_view prefix) {
  if (s.size() < prefix.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i) {
    char c = s[i];
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if (c != prefix[i]) return false;
  }
  return true;
}

// Multi-label public suffixes common enough to matter (ICANN second levels and private hosting
// suffixes where every subdomain is a different owner).
constexpr std::array<std::string_view, 64> kKnownSuffixes = {
    "co.uk",          "org.uk",         "ac.uk",           "gov.uk",          "me.uk",
    "ltd.uk",         "plc.uk",         "net.uk",          "com.au",          "net.au",
    "org.au",         "edu.au",         "gov.au",          "co.nz",           "org.nz",
    "co.jp",          "ne.jp",          "or.jp",           "ac.jp",           "go.jp",
    "com.br",         "com.cn",         "com.mx",          "co.in",           "co.kr",
    "co.za",          "com.tr",         "com.tw",          "com.hk",          "com.sg",
    "com.ar",         "com.co",         "co.il",           "co.id",           "com.my",
    "com.ph",         "com.vn",         "com.ua",          "com.pl",          "com.es",
    "github.io",      "gitlab.io",      "blogspot.com",    "herokuapp.com",   "appspot.com",
    "netlify.app",    "vercel.app",     "pages.dev",       "workers.dev",     "web.app",
    "firebaseapp.com", "azurewebsites.net", "cloudfront.net", "amazonaws.com", "ngrok.io",
    "ngrok-free.app", "glitch.me",      "fly.dev",         "onrender.com",    "wixsite.com",
    "wordpress.com",  "tumblr.com",     "myshopify.com",   "repl.co",
};

constexpr std::array<std::string_view, 10> kShortSecondLevels = {"co", "com", "net", "org", "gov",
                                                                 "edu", "ac",  "or",  "ne",  "go"};

bool IsKnownSuffix(std::string_view two_labels) {
  for (std::string_view s : kKnownSuffixes) {
    if (s == two_labels) return true;
  }
  return false;
}

bool LooksLikeCcSecondLevel(std::string_view second, std::string_view tld) {
  if (tld.size() != 2) return false;
  for (std::string_view s : kShortSecondLevels) {
    if (s == second) return true;
  }
  return false;
}

// "host[:port]" -> host.
std::string_view HostPart(std::string_view host_port) {
  if (!host_port.empty() && host_port.front() == '[') {
    const size_t close = host_port.find(']');
    return close == std::string_view::npos ? host_port : host_port.substr(0, close + 1);
  }
  const size_t colon = host_port.rfind(':');
  return colon == std::string_view::npos ? host_port : host_port.substr(0, colon);
}

std::string_view PortPart(std::string_view host_port) {
  const std::string_view host = HostPart(host_port);
  return host.size() < host_port.size() ? host_port.substr(host.size() + 1) : std::string_view();
}

}  // namespace

std::optional<std::string> WebOriginOfUrl(std::string_view url) {
  if (!StartsWithNoCase(url, "http://") && !StartsWithNoCase(url, "https://")) return std::nullopt;
  return privacy::NormalizeOrigin(url);
}

std::optional<std::string> OriginFromUserInput(std::string_view input) {
  return privacy::NormalizeOrigin(input);
}

std::string OriginScheme(std::string_view origin) {
  if (origin.rfind("https://", 0) == 0) return "https";
  if (origin.rfind("http://", 0) == 0) return "http";
  return {};
}

std::string OriginHost(std::string_view origin) {
  const std::string scheme = OriginScheme(origin);
  if (scheme.empty()) return {};
  return std::string(origin.substr(scheme.size() + 3));
}

std::string RegistrableDomain(std::string_view host) {
  if (host.empty() || privacy::IsIpLiteral(host)) return {};
  // Labels from the right.
  const size_t last = host.rfind('.');
  if (last == std::string_view::npos || last == 0 || last + 1 >= host.size()) return {};
  const size_t second = host.rfind('.', last - 1);
  const std::string_view two =
      second == std::string_view::npos ? host : host.substr(second + 1);
  const std::string_view second_label =
      second == std::string_view::npos ? host.substr(0, last) : host.substr(second + 1, last - second - 1);
  const std::string_view tld = host.substr(last + 1);
  if (IsKnownSuffix(two) || LooksLikeCcSecondLevel(second_label, tld)) {
    if (second == std::string_view::npos || second == 0) return {};  // The suffix itself.
    const size_t third = host.rfind('.', second - 1);
    return std::string(third == std::string_view::npos ? host : host.substr(third + 1));
  }
  return std::string(two);
}

MatchKind MatchOrigin(std::string_view entry_origin, std::string_view frame_origin) {
  const std::string es = OriginScheme(entry_origin);
  const std::string fs = OriginScheme(frame_origin);
  if (es.empty() || fs.empty()) return MatchKind::kNone;
  if (entry_origin == frame_origin) return MatchKind::kExact;
  // Never an https login on an http page.
  if (es == "https" && fs == "http") return MatchKind::kNone;
  const std::string eh = OriginHost(entry_origin);
  const std::string fh = OriginHost(frame_origin);
  if (es == "http" && fs == "https" && eh == fh) return MatchKind::kExact;
  if (PortPart(eh) != PortPart(fh)) return MatchKind::kNone;
  const std::string ed = RegistrableDomain(HostPart(eh));
  if (ed.empty() || ed != RegistrableDomain(HostPart(fh))) return MatchKind::kNone;
  return MatchKind::kSameSite;
}

bool FrameAllowed(std::string_view frame_origin, std::string_view top_origin) {
  if (frame_origin.empty() || top_origin.empty()) return false;
  if (frame_origin == top_origin) return true;
  if (OriginScheme(frame_origin) != OriginScheme(top_origin)) return false;
  const std::string d = RegistrableDomain(HostPart(OriginHost(frame_origin)));
  return !d.empty() && d == RegistrableDomain(HostPart(OriginHost(top_origin)));
}

}  // namespace veyra::passwords
