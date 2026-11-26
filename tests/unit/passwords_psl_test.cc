// Covers: PWD-002 (same-site rule: registrable domains from the Public Suffix List, ICANN and
// private sections, wildcards, exceptions, IDN rules)
//
// The checkPublicSuffix cases are those of the list's own test file
// (https://github.com/publicsuffix/list/blob/main/tests/test_psl.txt, MPL-2.0), with null as "".
// Non-ASCII hosts are written as UTF-8 escapes (the sources are not compiled as UTF-8):
//   \xe9\xa3\x9f\xe7\x8b\xae = U+98DF U+72EE ("shishi"), \xe5\x85\xac\xe5\x8f\xb8 = U+516C U+53F8
//   ("company"), \xe4\xb8\xad\xe5\x9b\xbd = U+4E2D U+56FD ("China").

#include "app/features/passwords/core/origin_match.h"
#include "app/features/passwords/core/public_suffix.h"

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::passwords;

namespace {

#define SHISHI "\xe9\xa3\x9f\xe7\x8b\xae"
#define GONGSI "\xe5\x85\xac\xe5\x8f\xb8"
#define ZHONGGUO "\xe4\xb8\xad\xe5\x9b\xbd"

void CheckPublicSuffix(const char* host, const char* expected) {
  EXPECT_EQ(PslRegistrableDomain(host ? host : ""), expected ? expected : "")
      << (host ? host : "(null)");
}

}  // namespace

TEST(PasswordsPsl, Punycode) {
  // RFC 3492 sample and the list's IDN labels.
  EXPECT_EQ(PunycodeLabel(SHISHI).value_or("?"), "xn--85x722f");
  EXPECT_EQ(PunycodeLabel(GONGSI).value_or("?"), "xn--55qx5d");
  EXPECT_EQ(PunycodeLabel(ZHONGGUO).value_or("?"), "xn--fiqs8s");
  EXPECT_EQ(PunycodeLabel("b\xc3\xbc"
                          "cher")
                .value_or("?"),
            "xn--bcher-kva");  // "bucher" with u-umlaut
  EXPECT_EQ(PunycodeLabel("m\xc3\xbcnchen").value_or("?"),
            "xn--mnchen-3ya");  // "munchen" with u-umlaut
  EXPECT_EQ(PunycodeLabel("\xd0\xbf\xd1\x80\xd0\xb8\xd0\xbc\xd0\xb5\xd1\x80")
                .value_or("?"),  // Russian "example"
            "xn--e1afmkfd");
  EXPECT_EQ(PunycodeLabel("example").value_or("?"), "example");
  EXPECT_FALSE(PunycodeLabel("\xff"));          // Not UTF-8.
  EXPECT_FALSE(PunycodeLabel("\xc0\xaf"));      // Overlong.
  EXPECT_FALSE(PunycodeLabel("\xed\xa0\x80"));  // Surrogate.
}

TEST(PasswordsPsl, ListLoaded) {
  // About 10 300 rules in the pinned copy (names with several kinds are merged).
  EXPECT_GT(PslRuleCount(), 9000u);
  EXPECT_LT(PslRuleCount(), 20000u);
}

// tests/test_psl.txt of the Public Suffix List.
TEST(PasswordsPsl, OfficialTestCases) {
  // null input.
  CheckPublicSuffix(nullptr, nullptr);
  // Mixed case.
  CheckPublicSuffix("COM", nullptr);
  CheckPublicSuffix("example.COM", "example.com");
  CheckPublicSuffix("WwW.example.COM", "example.com");
  // Leading dot.
  CheckPublicSuffix(".com", nullptr);
  CheckPublicSuffix(".example", nullptr);
  CheckPublicSuffix(".example.com", nullptr);
  CheckPublicSuffix(".example.example", nullptr);
  // Unlisted TLD.
  CheckPublicSuffix("example", nullptr);
  CheckPublicSuffix("example.example", "example.example");
  CheckPublicSuffix("b.example.example", "example.example");
  CheckPublicSuffix("a.b.example.example", "example.example");
  // TLD with only 1 rule.
  CheckPublicSuffix("biz", nullptr);
  CheckPublicSuffix("domain.biz", "domain.biz");
  CheckPublicSuffix("b.domain.biz", "domain.biz");
  CheckPublicSuffix("a.b.domain.biz", "domain.biz");
  // TLD with some 2-level rules.
  CheckPublicSuffix("com", nullptr);
  CheckPublicSuffix("example.com", "example.com");
  CheckPublicSuffix("b.example.com", "example.com");
  CheckPublicSuffix("a.b.example.com", "example.com");
  CheckPublicSuffix("uk.com", nullptr);
  CheckPublicSuffix("example.uk.com", "example.uk.com");
  CheckPublicSuffix("b.example.uk.com", "example.uk.com");
  CheckPublicSuffix("a.b.example.uk.com", "example.uk.com");
  CheckPublicSuffix("test.ac", "test.ac");
  // TLD with only 1 (wildcard) rule.
  CheckPublicSuffix("mm", nullptr);
  CheckPublicSuffix("c.mm", nullptr);
  CheckPublicSuffix("b.c.mm", "b.c.mm");
  CheckPublicSuffix("a.b.c.mm", "b.c.mm");
  // More complex TLD.
  CheckPublicSuffix("jp", nullptr);
  CheckPublicSuffix("test.jp", "test.jp");
  CheckPublicSuffix("www.test.jp", "test.jp");
  CheckPublicSuffix("ac.jp", nullptr);
  CheckPublicSuffix("test.ac.jp", "test.ac.jp");
  CheckPublicSuffix("www.test.ac.jp", "test.ac.jp");
  CheckPublicSuffix("kyoto.jp", nullptr);
  CheckPublicSuffix("test.kyoto.jp", "test.kyoto.jp");
  CheckPublicSuffix("ide.kyoto.jp", nullptr);
  CheckPublicSuffix("b.ide.kyoto.jp", "b.ide.kyoto.jp");
  CheckPublicSuffix("a.b.ide.kyoto.jp", "b.ide.kyoto.jp");
  CheckPublicSuffix("c.kobe.jp", nullptr);
  CheckPublicSuffix("b.c.kobe.jp", "b.c.kobe.jp");
  CheckPublicSuffix("a.b.c.kobe.jp", "b.c.kobe.jp");
  CheckPublicSuffix("city.kobe.jp", "city.kobe.jp");
  CheckPublicSuffix("www.city.kobe.jp", "city.kobe.jp");
  // TLD with a wildcard rule and exceptions.
  CheckPublicSuffix("ck", nullptr);
  CheckPublicSuffix("test.ck", nullptr);
  CheckPublicSuffix("b.test.ck", "b.test.ck");
  CheckPublicSuffix("a.b.test.ck", "b.test.ck");
  CheckPublicSuffix("www.ck", "www.ck");
  CheckPublicSuffix("www.www.ck", "www.ck");
  // US K12.
  CheckPublicSuffix("us", nullptr);
  CheckPublicSuffix("test.us", "test.us");
  CheckPublicSuffix("www.test.us", "test.us");
  CheckPublicSuffix("ak.us", nullptr);
  CheckPublicSuffix("test.ak.us", "test.ak.us");
  CheckPublicSuffix("www.test.ak.us", "test.ak.us");
  CheckPublicSuffix("k12.ak.us", nullptr);
  CheckPublicSuffix("test.k12.ak.us", "test.k12.ak.us");
  CheckPublicSuffix("www.test.k12.ak.us", "test.k12.ak.us");
  // IDN labels.
  CheckPublicSuffix(SHISHI ".com.cn", SHISHI ".com.cn");
  CheckPublicSuffix(SHISHI "." GONGSI ".cn", SHISHI "." GONGSI ".cn");
  CheckPublicSuffix("www." SHISHI "." GONGSI ".cn", SHISHI "." GONGSI ".cn");
  CheckPublicSuffix("shishi." GONGSI ".cn", "shishi." GONGSI ".cn");
  CheckPublicSuffix(GONGSI ".cn", nullptr);
  CheckPublicSuffix(SHISHI "." ZHONGGUO, SHISHI "." ZHONGGUO);
  CheckPublicSuffix("www." SHISHI "." ZHONGGUO, SHISHI "." ZHONGGUO);
  CheckPublicSuffix("shishi." ZHONGGUO, "shishi." ZHONGGUO);
  CheckPublicSuffix(ZHONGGUO, nullptr);
  // Same as above, but punycoded.
  CheckPublicSuffix("xn--85x722f.com.cn", "xn--85x722f.com.cn");
  CheckPublicSuffix("xn--85x722f.xn--55qx5d.cn", "xn--85x722f.xn--55qx5d.cn");
  CheckPublicSuffix("www.xn--85x722f.xn--55qx5d.cn", "xn--85x722f.xn--55qx5d.cn");
  CheckPublicSuffix("shishi.xn--55qx5d.cn", "shishi.xn--55qx5d.cn");
  CheckPublicSuffix("xn--55qx5d.cn", nullptr);
  CheckPublicSuffix("xn--85x722f.xn--fiqs8s", "xn--85x722f.xn--fiqs8s");
  CheckPublicSuffix("www.xn--85x722f.xn--fiqs8s", "xn--85x722f.xn--fiqs8s");
  CheckPublicSuffix("shishi.xn--fiqs8s", "shishi.xn--fiqs8s");
  CheckPublicSuffix("xn--fiqs8s", nullptr);
}

TEST(PasswordsPsl, PrivateSection) {
  // Hosting suffixes: every subdomain is another owner when the private section is used.
  EXPECT_EQ(PslRegistrableDomain("alice.github.io"), "alice.github.io");
  EXPECT_EQ(PslRegistrableDomain("www.alice.github.io"), "alice.github.io");
  EXPECT_EQ(PslRegistrableDomain("github.io"), "");
  EXPECT_EQ(PslRegistrableDomain("my-app.herokuapp.com"), "my-app.herokuapp.com");
  EXPECT_EQ(PslRegistrableDomain("foo.blogspot.com"), "foo.blogspot.com");
  EXPECT_EQ(PslPublicSuffix("a.b.github.io"), "github.io");
  // ICANN only: github.io is an ordinary domain under io.
  EXPECT_EQ(PslRegistrableDomain("alice.github.io", false), "github.io");
  EXPECT_EQ(PslRegistrableDomain("example.uk.com", false), "uk.com");
  EXPECT_EQ(PslPublicSuffix("a.b.github.io", false), "io");
  // ICANN rules apply in both modes.
  EXPECT_EQ(PslRegistrableDomain("a.b.example.co.uk", false), "example.co.uk");
  EXPECT_EQ(PslRegistrableDomain("www.city.kobe.jp", false), "city.kobe.jp");
}

TEST(PasswordsPsl, HostForms) {
  EXPECT_EQ(PslRegistrableDomain("www.example.com."), "example.com");  // Trailing dot.
  EXPECT_EQ(PslRegistrableDomain("a..example.com"), "");               // Empty label.
  EXPECT_EQ(PslRegistrableDomain("example.com.."), "");
  EXPECT_EQ(PslRegistrableDomain("127.0.0.1"), "");  // IP literals.
  EXPECT_EQ(PslRegistrableDomain("[::1]"), "");
  EXPECT_EQ(PslRegistrableDomain("example.com:443"), "");  // Not a host.
  EXPECT_EQ(PslRegistrableDomain("localhost"), "");
  EXPECT_EQ(PslPublicSuffix("www.example.co.uk"), "co.uk");
  EXPECT_EQ(PslPublicSuffix("example.unknowntld"), "unknowntld");
}

// The password manager's rule (origin_match.h) on top of the list.
TEST(PasswordsPsl, SameSiteForPasswords) {
  EXPECT_EQ(MatchOrigin("https://alice.github.io", "https://bob.github.io"), MatchKind::kNone);
  EXPECT_EQ(MatchOrigin("https://a.alice.github.io", "https://b.alice.github.io"),
            MatchKind::kSameSite);
  EXPECT_EQ(MatchOrigin("https://a.example.com.br", "https://b.example.com.br"),
            MatchKind::kSameSite);
  EXPECT_EQ(MatchOrigin("https://x.com.br", "https://y.com.br"), MatchKind::kNone);
  // Private hosting suffixes the old built-in list did not know.
  EXPECT_EQ(MatchOrigin("https://one.s3.amazonaws.com", "https://two.s3.amazonaws.com"),
            MatchKind::kNone);
  EXPECT_EQ(MatchOrigin("https://one.pages.dev", "https://two.pages.dev"), MatchKind::kNone);
  // Wildcard + exception: city.kobe.jp is a registrable domain, x.kobe.jp a suffix.
  EXPECT_EQ(MatchOrigin("https://www.city.kobe.jp", "https://mail.city.kobe.jp"),
            MatchKind::kSameSite);
  EXPECT_EQ(MatchOrigin("https://a.x.kobe.jp", "https://b.x.kobe.jp"), MatchKind::kNone);
  EXPECT_TRUE(FrameAllowed("https://login.city.kobe.jp", "https://www.city.kobe.jp"));
  EXPECT_FALSE(FrameAllowed("https://alice.github.io", "https://bob.github.io"));
}
