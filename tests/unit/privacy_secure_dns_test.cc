// Covers: SEC-022 (secure DNS: modes, providers, DoH template validation)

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
