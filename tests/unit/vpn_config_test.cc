// Covers: VPN-001 (WireGuard configuration import), VPN-002 (country and city from provider file names),
// VPN-004 (bypass list and the kill switch's proxy errors)

#include "app/features/vpn/core/location_guess.h"
#include "app/features/vpn/core/proxy_rules.h"
#include "app/features/vpn/core/wg_config.h"

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::vpn;

namespace {

constexpr char kPriv[] = "yAnz5TF+lXXJte14tji3zlMNq+hd2rYUIgJBgB3fBmk=";
constexpr char kPub[] = "xTIBA5rboUvnH4htodjb6e697QjLERt1NAB4mZqp8Dg=";
constexpr char kPsk[] = "HIgo9xNzJMWLKASShiTqIybxZ0U3wGLiUeJ1PKf8ykw=";

std::string Conf(const std::string& extra_interface = "", const std::string& extra_peer = "",
                 const std::string& endpoint = "185.65.134.66:51820") {
  return std::string("[Interface]\n# Device: Quiet Fox\nPrivateKey = ") + kPriv +
         "\nAddress = 10.64.1.2/32,fc00:bbbb:bbbb:bb01::1:2/128\nDNS = 10.64.0.1\n" + extra_interface +
         "\n[Peer]\nPublicKey = " + kPub + "\nAllowedIPs = 0.0.0.0/0,::0/0\nEndpoint = " + endpoint + "\n" +
         extra_peer;
}

}  // namespace

TEST(VpnConfig, ParsesProviderFile) {
  ParseResult r = ParseWgConfig(Conf());
  ASSERT_TRUE(r.config) << r.error;
  const WgConfig& c = *r.config;
  EXPECT_EQ(c.private_key, kPriv);
  ASSERT_EQ(c.addresses.size(), 2u);
  EXPECT_EQ(c.addresses[0], "10.64.1.2/32");
  EXPECT_EQ(c.addresses[1], "fc00:bbbb:bbbb:bb01::1:2/128");
  EXPECT_TRUE(c.has_ipv6_address());
  ASSERT_EQ(c.dns.size(), 1u);
  EXPECT_EQ(c.dns[0], "10.64.0.1");
  EXPECT_EQ(c.peer.public_key, kPub);
  EXPECT_EQ(c.peer.endpoint_host, "185.65.134.66");
  EXPECT_EQ(c.peer.endpoint_port, 51820);
  ASSERT_EQ(c.peer.allowed_ips.size(), 2u);
  EXPECT_EQ(c.peer.allowed_ips[1], "::0/0");
  EXPECT_TRUE(c.routes_ipv6());
  EXPECT_EQ(c.mtu, 0);
  EXPECT_TRUE(c.ignored.empty());
}

TEST(VpnConfig, OptionalFieldsCommentsAndScripts) {
  const std::string text = "\xEF\xBB\xBF" + Conf("MTU = 1380\r\nPostUp = iptables -A FORWARD\r\nListenPort = 51820",
                                                 "PresharedKey = " + std::string(kPsk) +
                                                     "  # inline comment\nPersistentKeepalive = 25\n") +
                           "# Country: Germany\n# City: Berlin\n";
  ParseResult r = ParseWgConfig(text);
  ASSERT_TRUE(r.config) << r.error;
  EXPECT_EQ(r.config->mtu, 1380);
  EXPECT_EQ(r.config->peer.preshared_key, kPsk);
  EXPECT_EQ(r.config->peer.keepalive, 25);
  EXPECT_EQ(r.config->hint_country, "Germany");
  EXPECT_EQ(r.config->hint_city, "Berlin");
  ASSERT_EQ(r.config->ignored.size(), 2u);
  EXPECT_EQ(r.config->ignored[0], "PostUp");
  EXPECT_EQ(r.config->ignored[1], "ListenPort");
}

TEST(VpnConfig, Endpoints) {
  ParseResult v6 = ParseWgConfig(Conf("", "", "[2a03:1b20:1:f011::a01f]:51820"));
  ASSERT_TRUE(v6.config) << v6.error;
  EXPECT_EQ(v6.config->peer.endpoint_host, "2a03:1b20:1:f011::a01f");
  ParseResult host = ParseWgConfig(Conf("", "", "SE-STO-WG-001.relays.example.net:443"));
  ASSERT_TRUE(host.config) << host.error;
  EXPECT_EQ(host.config->peer.endpoint_host, "se-sto-wg-001.relays.example.net");
  EXPECT_EQ(host.config->peer.endpoint_port, 443);
  for (const char* bad : {"2a03::1:51820", "1.2.3.4", "1.2.3.4:0", "1.2.3.4:70000", "[::1]51820", "bad host:1",
                          ":51820", "1.2.3:51820"}) {
    EXPECT_FALSE(ParseWgConfig(Conf("", "", bad)).config) << bad;
  }
}

TEST(VpnConfig, RejectsBrokenFiles) {
  struct Case {
    std::string text;
    const char* must_mention;
  };
  const std::string good = Conf();
  const Case cases[] = {
      {"", "[Interface]"},
      {"hello world", "Key = value"},
      {"PrivateKey = x\n", "before the [Interface]"},
      {"[Interface]\nAddress = 10.0.0.2/32\nDNS=1.1.1.1\n[Peer]\nPublicKey = " + std::string(kPub) +
           "\nEndpoint = 1.2.3.4:5\nAllowedIPs=0.0.0.0/0",
       "PrivateKey"},
      {Conf() + "\n[Peer]\nPublicKey = " + kPub + "\n", "more than one [Peer]"},
      {std::string("[Interface]\nPrivateKey = ") + kPriv + "\nAddress = 10.0.0.2/32\n[Peer]\nPublicKey = " + kPub +
           "\nEndpoint = 1.2.3.4:5\nAllowedIPs=0.0.0.0/0",
       "DNS"},
      {Conf("MTU = 100000"), "MTU"},
      {Conf("Address = 300.1.1.1/32"), "not an IP address"},
      {Conf("DNS = 1.1.1.1/32"), "not a DNS server"},
      {std::string("[Interface]\nPrivateKey = abc\n"), "not a valid WireGuard key"},
      {std::string("[Interface]\nPrivateKey = ") + kPriv + "\nAddress = 10.0.0.2/32\nDNS = 1.1.1.1\n", "[Peer]"},
      {std::string("[Interface]\nPrivateKey = ") + kPub + "\nAddress = 10.0.0.2/32\nDNS = 1.1.1.1\n[Peer]\nPublicKey = " +
           kPub + "\nEndpoint = 1.2.3.4:5\nAllowedIPs=0.0.0.0/0",
       "the same"},
      {std::string(70 * 1024, 'a'), "too large"},
      {std::string("[Interface]\0x", 13), "not a text file"},
  };
  for (const Case& c : cases) {
    ParseResult r = ParseWgConfig(c.text);
    EXPECT_FALSE(r.config) << c.must_mention;
    EXPECT_NE(r.error.find(c.must_mention), std::string::npos) << r.error;
    // Errors never carry key material.
    EXPECT_EQ(r.error.find(kPriv), std::string::npos);
  }
}

TEST(VpnConfig, Keys) {
  auto bytes = DecodeKey(kPriv);
  ASSERT_TRUE(bytes);
  EXPECT_EQ(bytes->size(), 32u);
  EXPECT_EQ(EncodeKey(bytes->data(), bytes->size()), kPriv);
  EXPECT_FALSE(DecodeKey("yAnz5TF+lXXJte14tji3zlMNq+hd2rYUIgJBgB3fBml="));  // non-canonical last character
  EXPECT_FALSE(DecodeKey("yAnz5TF+lXXJte14tji3zlMNq+hd2rYUIgJBgB3fBmk"));   // no padding
  EXPECT_FALSE(DecodeKey("yAnz5TF-lXXJte14tji3zlMNq+hd2rYUIgJBgB3fBmk="));  // URL-safe alphabet
  const uint8_t three[] = {1, 2, 3};
  EXPECT_EQ(EncodeKey(three, 3), "AQID");
  const uint8_t one[] = {0xff};
  EXPECT_EQ(EncodeKey(one, 1), "/w==");
}

TEST(VpnConfig, AddressesAndHosts) {
  EXPECT_EQ(NormalizeCidr("10.0.0.1", true), "10.0.0.1/32");
  EXPECT_EQ(NormalizeCidr("FD00::1", true), "fd00::1/128");
  EXPECT_EQ(NormalizeCidr("::/0", false), "::/0");
  EXPECT_FALSE(NormalizeCidr("10.0.0.1", false));
  EXPECT_FALSE(NormalizeCidr("10.0.0.1/33", false));
  EXPECT_FALSE(NormalizeCidr("010.0.0.1/8", false));
  for (const char* ok : {"::", "::1", "1::", "fe80::1:2", "2001:db8::8a2e:370:7334", "::ffff:1.2.3.4",
                         "1:2:3:4:5:6:7:8"}) {
    EXPECT_TRUE(IsIpv6Literal(ok)) << ok;
  }
  for (const char* bad : {"1:2:3:4:5:6:7:8:9", "1::2::3", ":1", "1:", "12345::", "g::1", "1.2.3.4"}) {
    EXPECT_FALSE(IsIpv6Literal(bad)) << bad;
  }
  EXPECT_TRUE(IsHostName("se-sto-wg-001.relays.mullvad.net"));
  EXPECT_FALSE(IsHostName("1.2.3"));
  EXPECT_FALSE(IsHostName("-bad.example"));
  EXPECT_FALSE(IsHostName("a b.example"));
}

TEST(VpnLocation, ProviderFileNames) {
  struct Case {
    const char* file;
    const char* country;
    const char* city;
    const char* name;
  };
  const Case cases[] = {
      {"se-sto-wg-001.conf", "SE", "Stockholm", "Stockholm 001"},
      {"C:\\Users\\me\\Downloads\\us-nyc-wg-301.conf", "US", "New York", "New York 301"},
      {"mullvad-se4.conf", "SE", "", "mullvad-se4"},
      {"NL-FREE#12.conf", "NL", "", "NL-FREE#12"},
      {"US-NY#44.conf", "US", "", "US-NY#44"},
      {"IS-DE#1.conf", "DE", "", "IS-DE#1"},
      {"CH-US#3.conf", "US", "", "CH-US#3"},
      {"CH#1.conf", "CH", "", "CH#1"},
      {"wg-CH-42.conf", "CH", "", "wg-CH-42"},
      {"ProtonVPN-JP-12.conf", "JP", "", "ProtonVPN-JP-12"},
      {"ivpn-nl1.conf", "NL", "", "ivpn-nl1"},
      {"NL-Amsterdam-nl1.conf", "NL", "Amsterdam", "NL-Amsterdam-nl1"},
      {"AirVPN_Germany_UDP-1637.conf", "DE", "", "AirVPN_Germany_UDP-1637"},
      {"AirVPN_DE-Frankfurt_Alathfar_UDP-1637.conf", "DE", "Frankfurt", "AirVPN_DE-Frankfurt_Alathfar_UDP-1637"},
      {"AirVPN_United-Kingdom_UDP-1637.conf", "GB", "", "AirVPN_United-Kingdom_UDP-1637"},
      {"Windscribe-Amsterdam-Tulip.conf", "NL", "Amsterdam", "Windscribe-Amsterdam-Tulip"},
      {"Windscribe-Hong-Kong.conf", "HK", "Hong Kong", "Windscribe-Hong-Kong"},
      {"de-fra-wg.conf", "DE", "Frankfurt", "de-fra-wg"},
      {"united_states.conf", "US", "", "united_states"},
      {"my-vpn.conf", "", "", "my-vpn"},
      {"wg0.conf", "", "", "wg0"},
      {"home.conf", "", "", "home"},
  };
  for (const Case& c : cases) {
    LocationGuess g = GuessLocation(c.file, "", "", "");
    EXPECT_EQ(g.country, c.country) << c.file;
    EXPECT_EQ(g.city, c.city) << c.file;
    EXPECT_EQ(g.name, c.name) << c.file;
  }
}

TEST(VpnLocation, HintsAndEndpoint) {
  EXPECT_EQ(GuessLocation("wg0.conf", "", "", "se-got-wg-001.relays.mullvad.net").country, "SE");
  EXPECT_EQ(GuessLocation("wg0.conf", "", "", "se-got-wg-001.relays.mullvad.net").city, "Gothenburg");
  EXPECT_EQ(GuessLocation("wg0.conf", "", "", "nl1.wg.ivpn.net").country, "NL");
  EXPECT_EQ(GuessLocation("wg0.conf", "", "", "185.65.134.66").country, "");
  EXPECT_EQ(GuessLocation("wg0.conf", "Switzerland", "Zurich", "").country, "CH");
  EXPECT_EQ(GuessLocation("wg0.conf", "Switzerland", "Zurich", "").city, "Zurich");
  EXPECT_EQ(GuessLocation("wg0.conf", "jp", "", "").country, "JP");
  EXPECT_EQ(GuessLocation("wg0.conf", "UK", "", "").country, "GB");
  EXPECT_EQ(GuessLocation("wg0.conf", "Atlantis", "", "").country, "");
  // The file name wins over a comment.
  EXPECT_EQ(GuessLocation("se-sto-wg-001.conf", "Germany", "", "").country, "SE");
}

TEST(VpnLocation, Countries) {
  EXPECT_TRUE(IsCountryCode("de"));
  EXPECT_TRUE(IsCountryCode("XK"));
  EXPECT_FALSE(IsCountryCode("UK"));
  EXPECT_FALSE(IsCountryCode("ZZ"));
  EXPECT_EQ(CountryFromName("United States of America"), "US");
  EXPECT_EQ(CountryFromName("the Netherlands"), "NL");
  EXPECT_EQ(CountryFromName("Türkiye"), "");  // ASCII names only; "Turkey" works
  EXPECT_EQ(CountryFromName("Turkey"), "TR");
  EXPECT_EQ(CountryName("se"), "sweden");
}

TEST(VpnBypass, Entries) {
  EXPECT_EQ(NormalizeBypassEntry(" Example.COM "), "example.com");
  EXPECT_EQ(NormalizeBypassEntry("*.corp.example"), "*.corp.example");
  EXPECT_EQ(NormalizeBypassEntry(".corp.example"), "*.corp.example");
  EXPECT_EQ(NormalizeBypassEntry("192.0.2.10"), "192.0.2.10");
  EXPECT_EQ(NormalizeBypassEntry("[2001:db8::1]"), "2001:db8::1");
  EXPECT_EQ(NormalizeBypassEntry("198.51.100.0/24"), "198.51.100.0/24");
  std::string why;
  EXPECT_FALSE(NormalizeBypassEntry("https://example.com/", &why));
  EXPECT_FALSE(why.empty());
  EXPECT_FALSE(NormalizeBypassEntry("example.com:8080"));
  EXPECT_FALSE(NormalizeBypassEntry("10.0.0.0/40"));
  EXPECT_FALSE(NormalizeBypassEntry(""));
  int dropped = 0;
  std::vector<std::string> list = ParseBypassText("a.example\nbad entry\n\nb.example, a.example", &dropped);
  ASSERT_EQ(list.size(), 2u);
  EXPECT_EQ(dropped, 1);
  EXPECT_EQ(BypassText(list), "a.example\nb.example");
}

TEST(VpnBypass, MatchesLikeChromium) {
  const std::vector<std::string> own = {"intranet.example", "*.corp.example", "203.0.113.0/24"};
  for (const char* direct : {"localhost", "app.localhost", "127.0.0.1", "::1", "[::1]", "10.1.2.3", "172.20.0.1",
                             "192.168.1.1", "169.254.10.10", "fe80::1", "fd12::1", "100.74.232.97",
                             "thelostminipc.tail139b43.ts.net", "nas", "printer.local", "router.home.arpa",
                             "intranet.example", "a.corp.example", "203.0.113.9"}) {
    EXPECT_TRUE(BypassMatches(direct, own)) << direct;
  }
  for (const char* tunneled : {"example.com", "corp.example", "172.32.0.1", "100.128.0.1", "8.8.8.8",
                               "2001:db8::1", "ts.net.evil.example", "localhost.evil.example", "203.0.114.1"}) {
    EXPECT_FALSE(BypassMatches(tunneled, own)) << tunneled;
  }
  const std::string list = BypassList(own);
  EXPECT_EQ(list.find("localhost;*.localhost;127.0.0.0/8"), 0u);
  EXPECT_NE(list.find(";100.64.0.0/10;*.ts.net;"), std::string::npos);
  EXPECT_NE(list.find(";intranet.example;*.corp.example;203.0.113.0/24"), std::string::npos);
}

TEST(VpnBypass, SocksAndErrors) {
  EXPECT_EQ(SocksServer(1080), "socks5://127.0.0.1:1080");
  EXPECT_EQ(ParseLoopbackSocks("127.0.0.1:41000"), 41000);
  EXPECT_FALSE(ParseLoopbackSocks("0.0.0.0:41000"));
  EXPECT_FALSE(ParseLoopbackSocks("192.168.1.2:1080"));
  EXPECT_FALSE(ParseLoopbackSocks("127.0.0.1:0"));
  EXPECT_FALSE(ParseLoopbackSocks("127.0.0.1:x"));
  EXPECT_TRUE(IsProxyNetError(-130));
  EXPECT_TRUE(IsProxyNetError(-120));
  EXPECT_FALSE(IsProxyNetError(-105));  // A site that does not exist stays a DNS error.
  EXPECT_FALSE(IsProxyNetError(-200));  // Certificate errors keep Chromium's page.
}
