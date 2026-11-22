// Secure DNS (DNS-over-HTTPS) settings, without CEF (SEC-022).
//
// Chromium keeps these in Local State (installation-wide, every profile):
//   dns_over_https.mode       "off" | "automatic" | "secure"
//   dns_over_https.templates  whitespace-separated URI templates (RFC 8484)
// "automatic" (Chromium's default) upgrades to DoH only when the OS resolver
// is a provider known to offer DoH and falls back to plain DNS; "secure"
// always uses the given templates and never falls back.
//
// Unit tested: tests/unit/privacy_secure_dns_test.cc.

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::privacy {

inline constexpr char kDohModePref[] = "dns_over_https.mode";
inline constexpr char kDohTemplatesPref[] = "dns_over_https.templates";

enum class DnsMode { kOff, kAutomatic, kSecure };
std::optional<DnsMode> ParseDnsMode(std::string_view name);
std::string_view DnsModeName(DnsMode mode);  // Chromium's pref values.

struct DohProvider {
  std::string_view id;
  std::string_view name;
  std::string_view url_template;  // "" for "nextdns" and "custom": built from user input.
};
// cloudflare, quad9, mullvad, nextdns, custom (in display order).
const std::vector<DohProvider>& DohProviders();
const DohProvider* FindDohProvider(std::string_view id);

// A DoH URI template: https, a valid host name (no IP literal, no userinfo),
// optional port, a path, at most an "{?dns}" variable, no fragment, no
// whitespace or control characters, <= 512 bytes. nullopt if invalid.
std::optional<std::string> ValidateDohTemplate(std::string_view input);

// NextDNS configuration id (letters and digits, 1..32) -> its template.
std::optional<std::string> NextDnsTemplate(std::string_view config_id);

// The template to store for a provider choice: the built-in one, the NextDNS
// template for |custom| as the id, or |custom| validated as a template.
std::optional<std::string> TemplateForProvider(std::string_view provider_id,
                                               std::string_view custom);

// Which provider a stored template belongs to ("custom" if none matches,
// "nextdns" for dns.nextdns.io/<id>); |custom_out| gets the NextDNS id or the
// template for "custom".
std::string ProviderForTemplate(std::string_view templates, std::string* custom_out);

}  // namespace veyra::privacy
