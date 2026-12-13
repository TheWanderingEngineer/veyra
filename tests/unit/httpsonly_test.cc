// Covers: SEC-020 (HTTPS-Only: "Always use secure connections"; security audit 2026-12-12 S8(c)):
// app/features/httpsonly/core/https_only.h.

#include "app/features/httpsonly/core/https_only.h"

#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::httpsonly {
namespace {

constexpr int64_t kNow = 1'800'000'000'000;

TEST(HttpsOnly, ParseUrl) {
  UrlParts p;
  ASSERT_TRUE(ParseUrl("http://Example.COM/a?b=1#c", &p));
  EXPECT_EQ(p.scheme, "http");
  EXPECT_EQ(p.host, "example.com");
  EXPECT_EQ(p.port, -1);
  EXPECT_EQ(p.rest, "/a?b=1#c");
  ASSERT_TRUE(ParseUrl("http://user:pw@example.com:8080", &p));
  EXPECT_EQ(p.host, "example.com");
  EXPECT_EQ(p.port, 8080);
  EXPECT_EQ(p.rest, "/");
  ASSERT_TRUE(ParseUrl("http://[fd7a:115c:a1e0::1]:8787/x", &p));
  EXPECT_EQ(p.host, "fd7a:115c:a1e0::1");
  EXPECT_EQ(p.port, 8787);
  ASSERT_TRUE(ParseUrl("https://example.com./", &p));
  EXPECT_EQ(p.scheme, "https");
  EXPECT_EQ(p.host, "example.com");
  EXPECT_FALSE(ParseUrl("ftp://example.com/", &p));
  EXPECT_FALSE(ParseUrl("veyra://settings/", &p));
  EXPECT_FALSE(ParseUrl("http:///path", &p));
  EXPECT_FALSE(ParseUrl("http://example.com:99999/", &p));
  EXPECT_FALSE(ParseUrl("http://example.com:8a/", &p));
  EXPECT_FALSE(ParseUrl("http://[::1/", &p));
  EXPECT_FALSE(ParseUrl("about:blank", &p));
}

TEST(HttpsOnly, ExemptHosts) {
  // Loopback and the local machine.
  for (const char* h : {"localhost", "app.localhost", "127.0.0.1", "127.1.2.3", "::1", "0.0.0.0", "::ffff:127.0.0.1"}) {
    EXPECT_TRUE(IsExemptHost(h)) << h;
  }
  // Private and link-local networks.
  for (const char* h : {"10.0.0.1", "172.16.0.1", "172.31.255.255", "192.168.100.98", "169.254.1.1",
                        "fd00::1", "fc00::1", "fe80::1", "::ffff:192.168.1.1"}) {
    EXPECT_TRUE(IsExemptHost(h)) << h;
  }
  // Tailscale: the CGNAT range 100.64.0.0/10, its IPv6 range and MagicDNS names.
  for (const char* h : {"100.64.0.1", "100.74.232.97", "100.111.185.32", "100.127.255.255", "fd7a:115c:a1e0::1",
                        "thelostminipc.tail139b43.ts.net"}) {
    EXPECT_TRUE(IsExemptHost(h)) << h;
  }
  // Names that only exist on a local network.
  for (const char* h : {"router", "nas", "printer.local", "db.internal", "site.test", "box.lan", "x.home.arpa",
                        "host.localdomain"}) {
    EXPECT_TRUE(IsExemptHost(h)) << h;
  }
  // Public hosts and addresses.
  for (const char* h : {"example.com", "neverssl.com", "www.example.org", "1.1.1.1", "8.8.8.8", "172.32.0.1",
                        "172.15.0.1", "100.63.255.255", "100.128.0.1", "192.169.0.1", "2001:db8::1",
                        "2606:4700:4700::1111", "ts.net.example.com", "localhost.example.com", "mytest.com"}) {
    EXPECT_FALSE(IsExemptHost(h)) << h;
  }
  EXPECT_TRUE(IsExemptHost(""));
}

TEST(HttpsOnly, UpgradeUrl) {
  EXPECT_EQ(UpgradeUrl("http://example.com/"), "https://example.com/");
  EXPECT_EQ(UpgradeUrl("http://example.com"), "https://example.com/");
  EXPECT_EQ(UpgradeUrl("http://example.com:80/a?b#c"), "https://example.com/a?b#c");
  EXPECT_EQ(UpgradeUrl("http://example.com:8080/x"), "https://example.com:8080/x");
  EXPECT_EQ(UpgradeUrl("http://example.com:443/x"), "https://example.com/x");
  EXPECT_EQ(UpgradeUrl("http://user:pw@example.com/x"), "https://example.com/x");
  EXPECT_EQ(UpgradeUrl("http://[2001:db8::1]:81/"), "https://[2001:db8::1]:81/");
  EXPECT_EQ(UpgradeUrl("https://example.com/"), "");
  EXPECT_EQ(UpgradeUrl("data:text/html,x"), "");
  // Test builds: the local test server's http port maps to its https port; other ports stay.
  EXPECT_EQ(UpgradeUrl("http://a.example:5000/p", 5000, 5001), "https://a.example:5001/p");
  EXPECT_EQ(UpgradeUrl("http://a.example:6000/p", 5000, 5001), "https://a.example:6000/p");
}

TEST(HttpsOnly, WarningPageUrlRoundTrip) {
  const std::string url = "http://example.com/a b?x=1&y=\"<>\"#frag";
  const std::string page = WarningPageUrl(url);
  EXPECT_EQ(page.rfind("veyra://insecure-site/?url=http%3A%2F%2Fexample.com%2Fa%20b%3Fx%3D1%26y%3D%22%3C%3E%22%23frag", 0), 0u)
      << page;
  std::string back;
  ASSERT_TRUE(ParseWarningPageUrl(page, &back));
  EXPECT_EQ(back, url);
  // Only http:// targets; malformed escapes and other pages are refused.
  EXPECT_FALSE(ParseWarningPageUrl(WarningPageUrl("https://example.com/"), &back));
  EXPECT_FALSE(ParseWarningPageUrl(WarningPageUrl("javascript:alert(1)"), &back));
  EXPECT_FALSE(ParseWarningPageUrl("veyra://insecure-site/?url=http%3A%2F%2Fa.com%2", &back));
  EXPECT_FALSE(ParseWarningPageUrl("veyra://insecure-site/?u=x", &back));
  EXPECT_FALSE(ParseWarningPageUrl("veyra://error/?url=http%3A%2F%2Fa.com%2F", &back));
  EXPECT_FALSE(ParseWarningPageUrl("veyra://insecure-site/", &back));
  EXPECT_FALSE(ParseWarningPageUrl(WarningPageUrl("http://e.com/" + std::string(kMaxWarnUrl, 'a')), &back));
}

TEST(HttpsOnly, AllowlistIsPerWindowKindAndExpires) {
  Allowlist a;
  EXPECT_FALSE(a.IsAllowed("example.com", false, kNow));
  a.Allow("example.com", false, kNow);
  EXPECT_TRUE(a.IsAllowed("example.com", false, kNow));
  EXPECT_TRUE(a.IsAllowed("example.com", false, kNow + kAllowMs - 1));
  EXPECT_FALSE(a.IsAllowed("example.com", false, kNow + kAllowMs));
  EXPECT_FALSE(a.IsAllowed("www.example.com", false, kNow));  // Per host, not per site.
  EXPECT_FALSE(a.IsAllowed("example.com", true, kNow));       // Normal windows' choice is not a private one's.
  a.Allow("private.example", true, kNow);
  EXPECT_TRUE(a.IsAllowed("private.example", true, kNow));
  EXPECT_FALSE(a.IsAllowed("private.example", false, kNow));
  a.ClearPrivate();
  EXPECT_FALSE(a.IsAllowed("private.example", true, kNow));
  EXPECT_TRUE(a.IsAllowed("example.com", false, kNow));
  // Expired entries go when another host is allowed.
  a.Allow("other.example", false, kNow + kAllowMs + 1);
  EXPECT_EQ(a.size(), 1u);
  a.Clear();
  EXPECT_EQ(a.size(), 0u);
}

TEST(HttpsOnly, Decide) {
  Allowlist allowed;
  const TabUpgrade none;
  auto decide = [&](const std::string& url, bool redirect = false, const std::string& method = "GET",
                    const TabUpgrade& last = TabUpgrade{}, bool priv = false) {
    Navigation n;
    n.url = url;
    n.is_redirect = redirect;
    n.method = method;
    n.is_private = priv;
    return Decide(n, allowed, last, kNow);
  };
  EXPECT_EQ(decide("https://example.com/"), Action::kAllow);
  EXPECT_EQ(decide("veyra://newtab/"), Action::kAllow);
  EXPECT_EQ(decide("about:blank"), Action::kAllow);
  EXPECT_EQ(decide("http://localhost:3000/"), Action::kAllow);
  EXPECT_EQ(decide("http://192.168.1.1/"), Action::kAllow);
  EXPECT_EQ(decide("http://100.74.232.97:8787/"), Action::kAllow);
  EXPECT_EQ(decide("http://thelostminipc.tail139b43.ts.net:8788/"), Action::kAllow);
  EXPECT_EQ(decide("http://example.com/"), Action::kUpgrade);
  EXPECT_EQ(decide("http://example.com/", /*redirect=*/true), Action::kUpgrade);
  EXPECT_EQ(decide("http://example.com:8080/x"), Action::kUpgrade);
  // A form sent over http cannot be sent again to https.
  EXPECT_EQ(decide("http://example.com/login", false, "POST"), Action::kWarn);
  // https://example.com sent the tab back to http://example.com: a downgrade, warn (no loop).
  const TabUpgrade just{"example.com", kNow - 1000};
  EXPECT_EQ(decide("http://example.com/", true, "GET", just), Action::kWarn);
  EXPECT_EQ(decide("http://example.com/", false, "GET", just), Action::kUpgrade);  // A new navigation tries again.
  EXPECT_EQ(decide("http://other.example/", true, "GET", just), Action::kUpgrade);
  const TabUpgrade old{"example.com", kNow - kDowngradeWindowMs - 1};
  EXPECT_EQ(decide("http://example.com/", true, "GET", old), Action::kUpgrade);
  // A script / meta-refresh redirect back to http: also a downgrade; a page that keeps going back: a loop.
  {
    Navigation n;
    n.url = "http://example.com/";
    n.client_redirect = true;
    EXPECT_EQ(Decide(n, allowed, just, kNow), Action::kWarn);
    n.client_redirect = false;
    EXPECT_EQ(Decide(n, allowed, TabUpgrade{"example.com", kNow - 1000, kMaxUpgradesInRow}, kNow), Action::kWarn);
    EXPECT_EQ(Decide(n, allowed, TabUpgrade{"example.com", kNow - 1000, kMaxUpgradesInRow - 1}, kNow), Action::kUpgrade);
    // Someone clicking http:// links on an old site is slower than a loop: upgraded again.
    EXPECT_EQ(Decide(n, allowed, TabUpgrade{"example.com", kNow - kLoopWindowMs - 1, kMaxUpgradesInRow}, kNow),
              Action::kUpgrade);
  }
  // "Continue to site": the host loads over http, in that kind of window only.
  allowed.Allow("example.com", false, kNow);
  EXPECT_EQ(decide("http://example.com/any"), Action::kAllow);
  EXPECT_EQ(decide("http://example.com/login", false, "POST"), Action::kAllow);
  EXPECT_EQ(decide("http://example.com/", false, "GET", none, /*priv=*/true), Action::kUpgrade);
  EXPECT_STREQ(ActionName(Action::kWarn), "warn");
}

}  // namespace
}  // namespace veyra::httpsonly
