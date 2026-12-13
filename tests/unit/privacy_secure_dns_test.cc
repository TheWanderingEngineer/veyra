// Covers: SEC-022 (secure DNS: modes, providers, DoH template validation, Veyra's Quad9 default, failure hints)

#include "app/features/privacy/core/secure_dns.h"

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::privacy;

TEST(PrivacySecureDns, Modes) {
  EXPECT_EQ(ParseDnsMode("off"), DnsMode::kOff);
  EXPECT_EQ(ParseDnsMode("automatic"), DnsMode::kAutomatic);
  EXPECT_EQ(ParseDnsMode("secure"), DnsMode::kSecure);
  EXPECT_FALSE(ParseDnsMode("Secure"));
  EXPECT_EQ(DnsModeName(DnsMode::kSecure), "secure");
  EXPECT_EQ(DnsModeName(DnsMode::kOff), "off");
  EXPECT_EQ(DnsModeName(DnsMode::kAutomatic), "automatic");
}

TEST(PrivacySecureDns, ValidTemplates) {
  EXPECT_EQ(ValidateDohTemplate("https://dns.quad9.net/dns-query"), "https://dns.quad9.net/dns-query");
  EXPECT_EQ(ValidateDohTemplate("  HTTPS://DNS.Example.com/dns-query{?dns} "),
            "https://dns.example.com/dns-query{?dns}");
  EXPECT_EQ(ValidateDohTemplate("https://doh.example.net:8443/q"), "https://doh.example.net:8443/q");
}

TEST(PrivacySecureDns, InvalidTemplates) {
  for (const char* bad : {"", "http://dns.example.com/dns-query", "https://dns.example.com",
                          "https://1.1.1.1/dns-query", "https://localhost/dns-query",
                          "https://user@dns.example.com/q", "https://dns.example.com/q#x",
                          "https://dns.example.com/q{?name}", "https://dns.example.com/q}",
                          "https://dns example.com/q", "https://dns.example.com:0/q",
                          "https://dns.example.com:99999/q", "https://dns.example.com/q\"x",
                          "javascript:alert(1)//x/y"}) {
    EXPECT_FALSE(ValidateDohTemplate(bad)) << bad;
  }
  EXPECT_FALSE(ValidateDohTemplate("https://dns.example.com/" + std::string(600, 'a')));
}

TEST(PrivacySecureDns, Providers) {
  EXPECT_EQ(TemplateForProvider("quad9", ""), "https://dns.quad9.net/dns-query");
  EXPECT_EQ(TemplateForProvider("cloudflare", "ignored"), "https://chrome.cloudflare-dns.com/dns-query");
  EXPECT_EQ(TemplateForProvider("mullvad", ""), "https://dns.mullvad.net/dns-query");
  EXPECT_EQ(TemplateForProvider("nextdns", "abc123"), "https://dns.nextdns.io/abc123");
  EXPECT_FALSE(TemplateForProvider("nextdns", ""));
  EXPECT_FALSE(TemplateForProvider("nextdns", "ab/c"));
  EXPECT_EQ(TemplateForProvider("custom", "https://doh.example.org/dns-query"),
            "https://doh.example.org/dns-query");
  EXPECT_FALSE(TemplateForProvider("custom", "http://doh.example.org/dns-query"));
  EXPECT_FALSE(TemplateForProvider("google", ""));
}

TEST(PrivacySecureDns, ProviderReadBack) {
  std::string custom;
  EXPECT_EQ(ProviderForTemplate("https://dns.quad9.net/dns-query", &custom), "quad9");
  EXPECT_EQ(custom, "");
  EXPECT_EQ(ProviderForTemplate("https://dns.nextdns.io/abc123", &custom), "nextdns");
  EXPECT_EQ(custom, "abc123");
  EXPECT_EQ(ProviderForTemplate("https://doh.example.org/q", &custom), "custom");
  EXPECT_EQ(custom, "https://doh.example.org/q");
}

TEST(PrivacySecureDns, ShortNamesAndHosts) {
  EXPECT_EQ(DohProviderShortName("https://dns.quad9.net/dns-query"), "Quad9");
  EXPECT_EQ(DohProviderShortName("https://chrome.cloudflare-dns.com/dns-query"), "Cloudflare");
  EXPECT_EQ(DohProviderShortName("https://dns.mullvad.net/dns-query"), "Mullvad");
  EXPECT_EQ(DohProviderShortName("https://dns.nextdns.io/abc123"), "NextDNS");
  EXPECT_EQ(DohProviderShortName("https://doh.example.org:8443/q{?dns}"), "doh.example.org");
  EXPECT_EQ(DohProviderShortName("not a template"), "your DNS provider");
  EXPECT_EQ(DohTemplateHost("https://dns.quad9.net/dns-query"), "dns.quad9.net");
  EXPECT_EQ(DohTemplateHost(" https://a.example:444/q https://b.example/q "), "a.example");
  EXPECT_EQ(DohTemplateHost(""), "");
  EXPECT_EQ(DohTemplateHost("http://a.example/q"), "");
}

TEST(PrivacySecureDns, DefaultIsQuad9Secure) {
  EXPECT_EQ(kDefaultDohProviderId, "quad9");
  EXPECT_EQ(TemplateForProvider(kDefaultDohProviderId, ""), "https://dns.quad9.net/dns-query");
  EXPECT_GE(kDnsDefaultVersion, 1);
}

TEST(PrivacySecureDns, DefaultDecision) {
  // Fresh install, or an existing one whose user never chose: apply.
  EXPECT_EQ(DecideDnsDefault({}), DnsDefaultAction::kApplyDefault);
  // The user chose something before (any valid mode): keep it, record the decision.
  for (const char* mode : {"off", "automatic", "secure"}) {
    DnsDefaultInput in;
    in.mode_user_set = true;
    in.user_mode = mode;
    EXPECT_EQ(DecideDnsDefault(in), DnsDefaultAction::kKeepUserMode) << mode;
  }
  // A junk value is not a choice Chromium honours.
  DnsDefaultInput junk;
  junk.mode_user_set = true;
  junk.user_mode = "bogus";
  EXPECT_EQ(DecideDnsDefault(junk), DnsDefaultAction::kApplyDefault);
  // Decided once: never again, whatever the current value (a later "automatic" stays).
  DnsDefaultInput decided;
  decided.decided_version = kDnsDefaultVersion;
  EXPECT_EQ(DecideDnsDefault(decided), DnsDefaultAction::kNone);
  decided.mode_user_set = true;
  decided.user_mode = "automatic";
  EXPECT_EQ(DecideDnsDefault(decided), DnsDefaultAction::kNone);
  // A policy manages it: hands off, and no marker (decided later if the policy goes away).
  DnsDefaultInput managed;
  managed.managed = true;
  EXPECT_EQ(DecideDnsDefault(managed), DnsDefaultAction::kNone);
  managed.mode_user_set = true;
  managed.user_mode = "off";
  EXPECT_EQ(DecideDnsDefault(managed), DnsDefaultAction::kNone);
}

TEST(PrivacySecureDns, PrivateNames) {
  for (const char* name : {"router", "nas", "NAS.", "printer.lan", "pi.home.arpa", "box.home", "git.corp",
                           "svc.internal", "x.intranet", "host.localdomain", "minipc.tail1234.ts.net"}) {
    EXPECT_TRUE(IsPrivateDnsName(name)) << name;
  }
  for (const char* name : {"example.com", "www.quad9.net", "printer.local", "localhost", "192.168.1.1",
                           "::1", "", "lan.example.com", "ts.net.example.org"}) {
    EXPECT_FALSE(IsPrivateDnsName(name)) << name;
  }
}

TEST(PrivacySecureDns, FailureHint) {
  // Only secure mode explains anything.
  EXPECT_EQ(DnsFailureHint(DnsMode::kAutomatic, "example.com", false), DnsHint::kNone);
  EXPECT_EQ(DnsFailureHint(DnsMode::kOff, "router", false), DnsHint::kNone);
  // The provider did not answer: say so.
  EXPECT_EQ(DnsFailureHint(DnsMode::kSecure, "example.com", false), DnsHint::kUnreachable);
  // It answered: the name itself does not exist (a typo); nothing to add.
  EXPECT_EQ(DnsFailureHint(DnsMode::kSecure, "example.com", true), DnsHint::kNone);
  EXPECT_EQ(DnsFailureHint(DnsMode::kSecure, "example.com", std::nullopt), DnsHint::kNone);
  // A LAN / Tailscale name: public providers cannot know it, reachable or not.
  EXPECT_EQ(DnsFailureHint(DnsMode::kSecure, "router", true), DnsHint::kPrivateName);
  EXPECT_EQ(DnsFailureHint(DnsMode::kSecure, "minipc.tail1234.ts.net", false), DnsHint::kPrivateName);
  EXPECT_EQ(DnsHintName(DnsHint::kNone), "none");
  EXPECT_EQ(DnsHintName(DnsHint::kUnreachable), "unreachable");
  EXPECT_EQ(DnsHintName(DnsHint::kPrivateName), "privateName");
}
