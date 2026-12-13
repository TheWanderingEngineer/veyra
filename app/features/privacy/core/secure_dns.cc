#include "app/features/privacy/core/secure_dns.h"

#include <cctype>

#include "app/features/privacy/core/site_keys.h"

namespace veyra::privacy {
namespace {

constexpr std::string_view kNextDnsPrefix = "https://dns.nextdns.io/";

std::string_view Trim(std::string_view s) {
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
  return s;
}

}  // namespace

std::optional<DnsMode> ParseDnsMode(std::string_view name) {
  if (name == "off") return DnsMode::kOff;
  if (name == "automatic") return DnsMode::kAutomatic;
  if (name == "secure") return DnsMode::kSecure;
  return std::nullopt;
}

std::string_view DnsModeName(DnsMode mode) {
  switch (mode) {
    case DnsMode::kOff:
      return "off";
    case DnsMode::kSecure:
      return "secure";
    default:
      return "automatic";
  }
}

const std::vector<DohProvider>& DohProviders() {
  // Templates as published by each provider (and, for Cloudflare, the one
  // Chromium's own provider list uses).
  static const std::vector<DohProvider> providers = {
      {"cloudflare", "Cloudflare (1.1.1.1)", "https://chrome.cloudflare-dns.com/dns-query"},
      {"quad9", "Quad9 (9.9.9.9)", "https://dns.quad9.net/dns-query"},
      {"mullvad", "Mullvad", "https://dns.mullvad.net/dns-query"},
      {"nextdns", "NextDNS", ""},
      {"custom", "Custom", ""},
  };
  return providers;
}

const DohProvider* FindDohProvider(std::string_view id) {
  for (const DohProvider& p : DohProviders()) {
    if (p.id == id) return &p;
  }
  return nullptr;
}

std::optional<std::string> ValidateDohTemplate(std::string_view input) {
  input = Trim(input);
  if (input.empty() || input.size() > 512) return std::nullopt;
  for (char c : input) {
    const unsigned char uc = static_cast<unsigned char>(c);
    if (uc <= 0x20 || uc >= 0x7F || c == '"' || c == '<' || c == '>' || c == '\\' ||
        c == '^' || c == '`' || c == '|' || c == '#') {
      return std::nullopt;
    }
  }
  constexpr std::string_view kHttps = "https://";
  if (input.size() <= kHttps.size()) return std::nullopt;
  for (size_t i = 0; i < kHttps.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(input[i])) != kHttps[i]) return std::nullopt;
  }
  std::string_view rest = input.substr(kHttps.size());
  const size_t slash = rest.find('/');
  if (slash == std::string_view::npos) return std::nullopt;  // RFC 8484 needs a path.
  const std::string_view authority = rest.substr(0, slash);
  if (authority.find('@') != std::string_view::npos) return std::nullopt;
  std::string_view host = authority;
  if (const size_t colon = host.find(':'); colon != std::string_view::npos) {
    const std::string_view port = host.substr(colon + 1);
    if (port.empty() || port.size() > 5) return std::nullopt;
    int value = 0;
    for (char c : port) {
      if (c < '0' || c > '9') return std::nullopt;
      value = value * 10 + (c - '0');
    }
    if (value == 0 || value > 65535) return std::nullopt;
    host = host.substr(0, colon);
  }
  // A name, not an address: Chromium bootstraps DoH servers by name.
  std::optional<std::string> normalized = NormalizeSite(host, /*strip_www=*/false);
  if (!normalized || IsIpLiteral(*normalized) || normalized->find('.') == std::string::npos) {
    return std::nullopt;
  }
  // Only the RFC 8484 "dns" variable; any other brace is an error.
  std::string_view path = rest.substr(slash);
  const size_t open = path.find('{');
  if (open != std::string_view::npos) {
    if (path.substr(open) != "{?dns}") return std::nullopt;
  } else if (path.find('}') != std::string_view::npos) {
    return std::nullopt;
  }
  std::string out = "https://" + *normalized;
  if (host.size() != authority.size()) out += std::string(authority.substr(host.size()));
  out += std::string(path);
  return out;
}

std::optional<std::string> NextDnsTemplate(std::string_view config_id) {
  config_id = Trim(config_id);
  if (config_id.empty() || config_id.size() > 32) return std::nullopt;
  for (char c : config_id) {
    if (!std::isalnum(static_cast<unsigned char>(c))) return std::nullopt;
  }
  return std::string(kNextDnsPrefix) + std::string(config_id);
}

std::optional<std::string> TemplateForProvider(std::string_view provider_id,
                                               std::string_view custom) {
  const DohProvider* provider = FindDohProvider(provider_id);
  if (!provider) return std::nullopt;
  if (provider->id == "nextdns") return NextDnsTemplate(custom);
  if (provider->id == "custom") return ValidateDohTemplate(custom);
  return std::string(provider->url_template);
}

std::string ProviderForTemplate(std::string_view templates, std::string* custom_out) {
  templates = Trim(templates);
  custom_out->clear();
  for (const DohProvider& p : DohProviders()) {
    if (!p.url_template.empty() && templates == p.url_template) return std::string(p.id);
  }
  if (templates.size() > kNextDnsPrefix.size() &&
      templates.substr(0, kNextDnsPrefix.size()) == kNextDnsPrefix) {
    const std::string_view id = templates.substr(kNextDnsPrefix.size());
    if (NextDnsTemplate(id)) {
      *custom_out = std::string(id);
      return "nextdns";
    }
  }
  *custom_out = std::string(templates);
  return "custom";
}

std::string DohTemplateHost(std::string_view templates) {
  templates = Trim(templates);
  // The first template (Chromium accepts several, separated by whitespace).
  size_t end = 0;
  while (end < templates.size() && !std::isspace(static_cast<unsigned char>(templates[end]))) ++end;
  const std::optional<std::string> first = ValidateDohTemplate(templates.substr(0, end));
  if (!first) return {};
  std::string_view rest = std::string_view(*first).substr(sizeof("https://") - 1);
  rest = rest.substr(0, rest.find('/'));
  return std::string(rest.substr(0, rest.find(':')));
}

std::string DohProviderShortName(std::string_view templates) {
  std::string custom;
  const std::string id = ProviderForTemplate(templates, &custom);
  if (id != "custom") {
    const DohProvider* p = FindDohProvider(id);
    std::string_view name = p ? p->name : std::string_view(id);
    if (const size_t paren = name.find(" ("); paren != std::string_view::npos) name = name.substr(0, paren);
    return std::string(name);
  }
  std::string host = DohTemplateHost(templates);
  return host.empty() ? std::string("your DNS provider") : host;
}

DnsDefaultAction DecideDnsDefault(const DnsDefaultInput& in) {
  // A policy decides; if it goes away later and the user never chose, the
  // default still applies then (no marker written now).
  if (in.managed) return DnsDefaultAction::kNone;
  if (in.decided_version >= kDnsDefaultVersion) return DnsDefaultAction::kNone;
  // Any valid mode the user wrote (off, automatic or secure) is their choice.
  // An unknown value is not a choice Chromium honours: the default replaces it.
  if (in.mode_user_set && ParseDnsMode(in.user_mode)) return DnsDefaultAction::kKeepUserMode;
  return DnsDefaultAction::kApplyDefault;
}

bool IsPrivateDnsName(std::string_view host) {
  while (!host.empty() && host.back() == '.') host.remove_suffix(1);
  // IPv6 addresses (with or without brackets) and IPv4 addresses are never looked up.
  if (host.empty() || host.find(':') != std::string_view::npos || IsIpLiteral(host)) return false;
  std::string lower;
  lower.reserve(host.size());
  for (char c : host) lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  if (lower == "localhost") return false;  // Never looked up (loopback).
  if (lower.find('.') == std::string::npos) return true;
  for (std::string_view suffix : {".lan", ".home", ".internal", ".intranet", ".corp", ".localdomain",
                                  ".home.arpa", ".ts.net"}) {
    if (lower.size() > suffix.size() && lower.compare(lower.size() - suffix.size(), suffix.size(), suffix) == 0) {
      return true;
    }
  }
  return false;
}

DnsHint DnsFailureHint(DnsMode mode, std::string_view host, std::optional<bool> provider_answered) {
  if (mode != DnsMode::kSecure) return DnsHint::kNone;
  if (IsPrivateDnsName(host)) return DnsHint::kPrivateName;
  if (provider_answered.has_value() && !*provider_answered) return DnsHint::kUnreachable;
  return DnsHint::kNone;
}

std::string_view DnsHintName(DnsHint hint) {
  switch (hint) {
    case DnsHint::kUnreachable:
      return "unreachable";
    case DnsHint::kPrivateName:
      return "privateName";
    default:
      return "none";
  }
}

}  // namespace veyra::privacy
