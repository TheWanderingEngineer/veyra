// Covers: PERM-003, PERM-006, PERM-007, PRIV-010 (site / origin keys, cookie exception patterns,
// content-settings pattern matching of the privacy feature)

#include "app/features/privacy/core/site_keys.h"

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::privacy;

TEST(PrivacySiteKeys, NormalizeSite) {
  EXPECT_EQ(NormalizeSite("Example.COM"), "example.com");
  EXPECT_EQ(NormalizeSite("  https://www.example.com/path?q#x "), "example.com");
  EXPECT_EQ(NormalizeSite("www.example.com", /*strip_www=*/false), "www.example.com");
  EXPECT_EQ(NormalizeSite("example.com:8080"), "example.com");
  EXPECT_EQ(NormalizeSite("http://user:pw@a.example.com/"), "a.example.com");
  EXPECT_EQ(NormalizeSite("example.com."), "example.com");
  EXPECT_EQ(NormalizeSite("127.0.0.1"), "127.0.0.1");
  EXPECT_EQ(NormalizeSite("http://[::1]:8080/"), "[::1]");
  EXPECT_EQ(NormalizeSite("localhost"), "localhost");
  EXPECT_FALSE(NormalizeSite(""));
  EXPECT_FALSE(NormalizeSite("ftp://example.com"));
  EXPECT_FALSE(NormalizeSite("exa mple.com"));
  EXPECT_FALSE(NormalizeSite("a..b"));
  EXPECT_FALSE(NormalizeSite("[*.]example.com"));
  EXPECT_FALSE(NormalizeSite("example.com:99999"));
  EXPECT_FALSE(NormalizeSite(std::string(64, 'a') + ".com"));
}

TEST(PrivacySiteKeys, NormalizeOrigin) {
  EXPECT_EQ(NormalizeOrigin("example.com"), "https://example.com");
  EXPECT_EQ(NormalizeOrigin("HTTPS://Example.com:443/x"), "https://example.com");
  EXPECT_EQ(NormalizeOrigin("http://example.com:80"), "http://example.com");
  EXPECT_EQ(NormalizeOrigin("http://127.0.0.1:8080/privacy/top.html"), "http://127.0.0.1:8080");
  EXPECT_EQ(NormalizeOrigin("https://www.example.com"), "https://www.example.com");
  EXPECT_FALSE(NormalizeOrigin("javascript:alert(1)"));
  EXPECT_FALSE(NormalizeOrigin("file:///C:/x"));
  EXPECT_FALSE(NormalizeOrigin("https://"));
}

TEST(PrivacySiteKeys, CookieSiteKey) {
  EXPECT_EQ(CookieSiteKey(".example.com"), "example.com");
  EXPECT_EQ(CookieSiteKey("www.Example.com"), "example.com");
  EXPECT_EQ(CookieSiteKey(".www.example.com"), "example.com");
  EXPECT_EQ(CookieSiteKey("accounts.example.com"), "accounts.example.com");
  EXPECT_EQ(CookieSiteKey("localhost"), "localhost");
  EXPECT_EQ(CookieSiteKey("."), "");
}

TEST(PrivacySiteKeys, CookieExceptionKeys) {
  EXPECT_EQ(SitePattern("example.com"), "[*.]example.com");
  EXPECT_EQ(SitePattern("127.0.0.1"), "127.0.0.1");
  EXPECT_EQ(CookieExceptionKey(CookieRule::kAllowThirdParty, "example.com"), "*,[*.]example.com");
  EXPECT_EQ(CookieExceptionKey(CookieRule::kBlock, "example.com"), "[*.]example.com,*");
  EXPECT_EQ(CookieExceptionKey(CookieRule::kSessionOnly, "127.0.0.1"), "127.0.0.1,*");
  EXPECT_EQ(CookieExceptionKey(CookieRule::kDefault, "example.com"), "");
  EXPECT_TRUE(IsCookieExceptionKeyFor("*,[*.]example.com", "example.com"));
  EXPECT_TRUE(IsCookieExceptionKeyFor("[*.]example.com,*", "example.com"));
  EXPECT_FALSE(IsCookieExceptionKeyFor("*,[*.]sub.example.com", "example.com"));
  EXPECT_FALSE(IsCookieExceptionKeyFor("https://example.com:443,*", "example.com"));
}

TEST(PrivacySiteKeys, ParseCookieException) {
  auto allow = ParseCookieException("*,[*.]example.com", kContentSettingAllow);
  ASSERT_TRUE(allow);
  EXPECT_EQ(allow->site, "example.com");
  EXPECT_EQ(allow->rule, CookieRule::kAllowThirdParty);
  auto block = ParseCookieException("[*.]tracker.test,*", kContentSettingBlock);
  ASSERT_TRUE(block);
  EXPECT_EQ(block->rule, CookieRule::kBlock);
  auto session = ParseCookieException("127.0.0.1,*", kContentSettingSessionOnly);
  ASSERT_TRUE(session);
  EXPECT_EQ(session->site, "127.0.0.1");
  EXPECT_EQ(session->rule, CookieRule::kSessionOnly);
  // Shapes and values Veyra never writes are left to Chromium.
  EXPECT_FALSE(ParseCookieException("*,[*.]example.com", kContentSettingBlock));
  EXPECT_FALSE(ParseCookieException("[*.]example.com,*", kContentSettingAllow));
  EXPECT_FALSE(ParseCookieException("https://example.com:443,*", kContentSettingBlock));
  EXPECT_FALSE(ParseCookieException("*,*", kContentSettingAllow));
  EXPECT_FALSE(ParseCookieException("[*.]127.0.0.1,*", kContentSettingBlock));
  EXPECT_FALSE(ParseCookieException("example.com,*", kContentSettingBlock));
  EXPECT_FALSE(ParseCookieException("[*.]Example.com,*", kContentSettingBlock));
  EXPECT_FALSE(ParseCookieException("a,b,c", kContentSettingBlock));
}

TEST(PrivacySiteKeys, CookieRuleNames) {
  for (CookieRule r : {CookieRule::kDefault, CookieRule::kAllowThirdParty, CookieRule::kSessionOnly,
                       CookieRule::kBlock}) {
    EXPECT_EQ(ParseCookieRule(CookieRuleName(r)), r);
  }
  EXPECT_FALSE(ParseCookieRule("Allow"));
  EXPECT_FALSE(ParseCookieRule(""));
}

TEST(PrivacySiteKeys, PatternMatchesOrigin) {
  EXPECT_TRUE(PatternMatchesOrigin("https://example.com:443", "https://example.com"));
  EXPECT_TRUE(PatternMatchesOrigin("https://example.com", "https://example.com"));
  EXPECT_FALSE(PatternMatchesOrigin("https://example.com:443", "http://example.com"));
  EXPECT_TRUE(PatternMatchesOrigin("http://127.0.0.1:8080", "http://127.0.0.1:8080"));
  EXPECT_FALSE(PatternMatchesOrigin("http://127.0.0.1:8080", "http://127.0.0.1:8081"));
  EXPECT_TRUE(PatternMatchesOrigin("[*.]example.com", "https://a.b.example.com"));
  EXPECT_TRUE(PatternMatchesOrigin("[*.]example.com", "http://example.com:81"));
  EXPECT_FALSE(PatternMatchesOrigin("[*.]example.com", "https://badexample.com"));
  EXPECT_TRUE(PatternMatchesOrigin("https://[*.]example.com:*", "https://x.example.com:8443"));
  EXPECT_TRUE(PatternMatchesOrigin("example.com", "http://example.com"));
  EXPECT_FALSE(PatternMatchesOrigin("example.com", "http://a.example.com"));
  EXPECT_FALSE(PatternMatchesOrigin("*", "https://example.com"));  // Not site-specific.
  EXPECT_FALSE(PatternMatchesOrigin("file:///C:/x", "https://example.com"));
}

TEST(PrivacySiteKeys, PatternSiteAndOrigin) {
  EXPECT_EQ(PatternSiteKey("https://www.example.com:443"), "example.com");
  EXPECT_EQ(PatternSiteKey("[*.]example.com"), "example.com");
  EXPECT_EQ(PatternSiteKey("*"), "");
  EXPECT_EQ(PatternOrigin("https://example.com:443"), "https://example.com");
  EXPECT_EQ(PatternOrigin("http://127.0.0.1:8080"), "http://127.0.0.1:8080");
  EXPECT_EQ(PatternOrigin("[*.]example.com"), "");
  EXPECT_EQ(PatternOrigin("example.com"), "");
  EXPECT_EQ(PatternOrigin("https://example.com:*"), "");
}
