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

}  // namespace veyra::privacy
