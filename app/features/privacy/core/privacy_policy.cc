#include "app/features/privacy/core/privacy_policy.h"

#include <algorithm>
#include <set>

namespace veyra::privacy {
namespace {

char Lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

struct ParsedOrigin {
  std::string scheme;
  std::string origin;  // scheme://host[:port]
};

std::optional<ParsedOrigin> ParseOrigin(std::string_view url) {
  const size_t sep = url.find("://");
  if (sep == std::string_view::npos || sep == 0 || sep > 5) return std::nullopt;
  ParsedOrigin out;
  for (char c : url.substr(0, sep)) out.scheme.push_back(Lower(c));
  if (out.scheme != "http" && out.scheme != "https" && out.scheme != "ws" &&
      out.scheme != "wss") {
    return std::nullopt;
  }
  std::string_view authority = url.substr(sep + 3);
  authority = authority.substr(0, authority.find_first_of("/?#"));
  if (const size_t at = authority.rfind('@'); at != std::string_view::npos) {
    authority.remove_prefix(at + 1);
  }
  std::string host;
  std::string port;
  if (!authority.empty() && authority.front() == '[') {
    const size_t close = authority.find(']');
    if (close == std::string_view::npos) return std::nullopt;
    for (char c : authority.substr(0, close + 1)) host.push_back(Lower(c));
    if (close + 1 < authority.size()) {
      if (authority[close + 1] != ':') return std::nullopt;
      port = std::string(authority.substr(close + 2));
    }
  } else {
    const size_t colon = authority.find(':');
    for (char c : authority.substr(0, colon)) host.push_back(Lower(c));
    if (colon != std::string_view::npos) port = std::string(authority.substr(colon + 1));
  }
  if (host.empty()) return std::nullopt;
  for (char c : port) {
    if (c < '0' || c > '9') return std::nullopt;
  }
  while (port.size() > 1 && port.front() == '0') port.erase(0, 1);
  const bool secure = out.scheme == "https" || out.scheme == "wss";
  if (port == (secure ? "443" : "80")) port.clear();
  out.origin = out.scheme + "://" + host;
  if (!port.empty()) out.origin += ":" + port;
  return out;
}

bool IsSecureScheme(std::string_view scheme) { return scheme == "https" || scheme == "wss"; }

}  // namespace

// ------------------------------------------------------------ settings

int CookieControlsModeFor(bool block_third_party) { return block_third_party ? 1 : 2; }

const std::vector<std::string_view>& WebRtcPolicyNames() {
  static const std::vector<std::string_view> names = {"default", "public-only", "proxy-only"};
  return names;
}

std::string_view ChromiumWebRtcPolicy(std::string_view name) {
  if (name == "default") return "default";
  if (name == "proxy-only") return "disable_non_proxied_udp";
  return "default_public_interface_only";
}

// ------------------------------------------------------------ referrer

const std::vector<std::string_view>& ReferrerPolicyNames() {
  static const std::vector<std::string_view> names = {"chromium", "trim", "strict"};
  return names;
}

ReferrerMode ParseReferrerMode(std::string_view name) {
  if (name == "chromium") return ReferrerMode::kChromium;
  if (name == "strict") return ReferrerMode::kStrict;
  return ReferrerMode::kTrim;
}

std::string OriginOf(std::string_view url) {
  std::optional<ParsedOrigin> o = ParseOrigin(url);
  return o ? o->origin : std::string();
}

ReferrerDecision CapReferrer(ReferrerMode mode, std::string_view referrer, RefPolicy policy,
                             std::string_view request_url) {
  ReferrerDecision out;
  out.referrer = std::string(referrer);
  out.policy = policy;
  if (mode == ReferrerMode::kChromium || referrer.empty()) return out;
  const std::optional<ParsedOrigin> from = ParseOrigin(referrer);
  if (!from) return out;  // Not a web referrer: nothing Veyra knows to trim.
  const std::optional<ParsedOrigin> to = ParseOrigin(request_url);
  const bool same_origin = to && to->origin == from->origin;

  if (mode == ReferrerMode::kStrict) {
    if (policy != RefPolicy::kNoReferrer) out.policy = RefPolicy::kSameOrigin;
    if (!same_origin) out.referrer.clear();
  } else {  // kTrim
    switch (policy) {
      case RefPolicy::kNoReferrerWhenDowngrade:
      case RefPolicy::kUnsafeUrl:
      case RefPolicy::kOriginWhenCrossOrigin:
        out.policy = RefPolicy::kStrictOriginWhenCrossOrigin;
        break;
      case RefPolicy::kOrigin:
        out.policy = RefPolicy::kStrictOrigin;
        break;
      default:
        break;
    }
    if (!same_origin) {
      const bool downgrade =
          IsSecureScheme(from->scheme) && (!to || !IsSecureScheme(to->scheme));
      out.referrer = downgrade ? std::string() : from->origin + "/";
    }
  }
  out.change = out.referrer != referrer || out.policy != policy;
  return out;
}

// --------------------------------------------------- external protocols

std::string SchemeOf(std::string_view url) {
  const size_t colon = url.find(':');
  if (colon == std::string_view::npos || colon == 0 || colon > 64) return {};
  std::string scheme;
  for (size_t i = 0; i < colon; ++i) {
    const char c = Lower(url[i]);
    const bool ok = (c >= 'a' && c <= 'z') ||
                    (i > 0 && ((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.'));
    if (!ok) return {};
    scheme.push_back(c);
  }
  return scheme;
}

ProtocolAction ClassifyExternalProtocol(std::string_view url) {
  const std::string scheme = SchemeOf(url);
  // No scheme, or a single letter (a Windows drive: "C:\..." is a file).
  if (scheme.size() < 2) return ProtocolAction::kBlock;
  // Never handed to the OS: browser-internal schemes, local files, script
  // schemes, and Windows handlers abused to run or fetch code (Chromium's
  // own deny list plus search-ms/ms-msdt/ms-officecmd/ms-appinstaller and
  // friends).
  static constexpr std::string_view kBlocked[] = {
      "about", "afp", "blob", "chrome", "chrome-extension", "chrome-untrusted", "data",
      "devtools", "disk", "disks", "file", "filesystem", "hcp", "ie.http", "its",
      "javascript", "jar", "mhtml", "mk", "ms-appinstaller", "ms-cxh", "ms-cxh-full",
      "ms-help", "ms-its", "ms-msdt", "ms-officecmd", "ms-search", "nntp", "res",
      "search", "search-ms", "shell", "vbscript", "veyra", "view-source", "vnd.ms.radio",
      "wyciwyg"};
  if (std::find(std::begin(kBlocked), std::end(kBlocked), scheme) != std::end(kBlocked)) {
    return ProtocolAction::kBlock;
  }
  if (scheme == "mailto" || scheme == "news" || scheme == "snews") {
    return ProtocolAction::kVeyraPrompt;
  }
  return ProtocolAction::kChromiumPrompt;
}

bool IsLaunchableUrl(std::string_view url) {
  if (url.empty() || url.size() > 2048) return false;
  if (ClassifyExternalProtocol(url) != ProtocolAction::kVeyraPrompt) return false;
  // RFC 3986 characters only: nothing that could change how the OS handler's
  // command line is split or quoted ("", <>, ^, |, spaces, controls, ...).
  for (char c : url) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                    std::string_view("-._~:/?#[]@!$&'()*+,;=%").find(c) != std::string_view::npos;
    if (!ok) return false;
  }
  return true;
}

// --------------------------------------------------- site permissions

const std::vector<PermissionSpec>& Permissions() {
  static const std::vector<PermissionSpec> specs = {
      {"location", true},    {"camera", true},     {"microphone", true},
      {"notifications", true}, {"clipboard", true}, {"automaticDownloads", true},
      {"popups", false},     {"javascript", false}, {"images", false},
      {"sound", false},      {"autoplay", false},
  };
  return specs;
}

const PermissionSpec* FindPermission(std::string_view name) {
  for (const PermissionSpec& spec : Permissions()) {
    if (spec.name == name) return &spec;
  }
  return nullptr;
}

bool IsValidPermissionValue(const PermissionSpec& spec, std::string_view value) {
  return value == "default" || value == "allow" || value == "block" ||
         (spec.can_ask && value == "ask");
}

// --------------------------------------------------- autoplay (MED-005)

std::string_view NormalizeAutoplayDefault(std::string_view value) {
  return value == "allow" ? "allow" : kDefaultAutoplay;
}

std::vector<std::string> AutoplayAllowlist(const std::vector<ContentException>& exceptions) {
  constexpr int kAllow = 1;  // CONTENT_SETTING_ALLOW
  std::set<std::string> patterns;
  for (const ContentException& e : exceptions) {
    if (e.setting != kAllow) continue;
    const std::string primary = e.key.substr(0, e.key.find(','));
    if (primary.empty() || primary == "*" || primary.size() > 2048) continue;
    const bool clean = std::all_of(primary.begin(), primary.end(), [](char c) {
      return static_cast<unsigned char>(c) > 0x20 && c != 0x7f;
    });
    if (clean) patterns.insert(primary);
  }
  std::vector<std::string> out(patterns.begin(), patterns.end());
  if (out.size() > kMaxAutoplayAllowlist) out.resize(kMaxAutoplayAllowlist);
  return out;
}

std::string_view EffectiveAutoplay(std::string_view global_default, std::string_view site_rule) {
  if (NormalizeAutoplayDefault(global_default) == "allow") return "allow";
  return site_rule == "allow" ? "allow" : "block";
}

}  // namespace veyra::privacy
