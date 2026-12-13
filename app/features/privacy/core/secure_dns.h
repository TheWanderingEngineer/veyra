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

// A short provider name for messages: "Quad9", "Cloudflare", "Mullvad",
// "NextDNS", or the host of a custom template ("your DNS provider" if none).
std::string DohProviderShortName(std::string_view templates);

// The host of the first template ("" if none parses), e.g. "dns.quad9.net".
std::string DohTemplateHost(std::string_view templates);

// ----------------------------------------------------------- Veyra's default
//
// Veyra's default (privacy audit P7, SEC-022): mode "secure" with Quad9. It is
// written once into Local State at startup (privacy::ApplySecureDnsDefault,
// before the first window), for fresh installs and for existing installs whose
// user never chose a DNS setting, and the marker pref below records that it was
// decided. A user's own choice (any value of dns_over_https.mode written to
// Local State, by Veyra's Settings or otherwise) is never overwritten, and a
// policy-managed setting is left alone.

// Veyra-owned Local State pref (registered by VeyraApp): the version of the
// default that was applied or deliberately skipped; 0 = not decided yet.
inline constexpr char kDnsDefaultVersionPref[] = "veyra.secure_dns.default_version";
inline constexpr int kDnsDefaultVersion = 1;
inline constexpr std::string_view kDefaultDohProviderId = "quad9";

struct DnsDefaultInput {
  bool managed = false;          // A policy controls dns_over_https.*.
  int decided_version = 0;       // kDnsDefaultVersionPref.
  bool mode_user_set = false;    // dns_over_https.mode has a user value in Local State.
  std::string_view user_mode;    // That value ("" if none).
};

enum class DnsDefaultAction {
  kNone,          // Nothing to do (decided before, or managed by a policy).
  kKeepUserMode,  // The user chose a mode: keep it, only record the decision.
  kApplyDefault,  // Write templates = Quad9, mode = secure, then the marker.
};

DnsDefaultAction DecideDnsDefault(const DnsDefaultInput& in);

// ------------------------------------------------------ failure explanation
//
// What Veyra's error page adds to a "site can't be found" failure (a DNS net
// error) about secure DNS (veyra://error, privacy.dnsCheck). "secure" never
// falls back to plain DNS, so a provider that cannot be reached (Wi-Fi with a
// sign-in page, a network that blocks DNS over HTTPS) makes every name fail.

enum class DnsHint {
  kNone,         // Nothing to add (not secure mode, or the provider answers).
  kUnreachable,  // Secure DNS is on and its provider did not answer.
  kPrivateName,  // A name only a local network / Tailscale knows (single label,
                 // .lan, .home.arpa, .ts.net, ...): public DoH providers cannot
                 // answer it.
};

// Names public DNS-over-HTTPS providers cannot answer: no dot (single-label
// LAN names), or ending in .lan, .home, .internal, .intranet, .corp,
// .localdomain, .home.arpa or .ts.net (Tailscale MagicDNS). Not .local: Chromium
// resolves mDNS names with the system even in secure mode.
bool IsPrivateDnsName(std::string_view host);

// |provider_answered|: Veyra could resolve the provider's own host name through
// secure DNS just now (nullopt: not checked).
DnsHint DnsFailureHint(DnsMode mode, std::string_view host, std::optional<bool> provider_answered);
std::string_view DnsHintName(DnsHint hint);  // "none" | "unreachable" | "privateName"

}  // namespace veyra::privacy
