// Covers: PWD-002 (origin matching: exact, same-site, never https into http, frames)

#include "app/features/passwords/core/origin_match.h"

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::passwords;

TEST(PasswordsOrigin, WebOriginOfUrl) {
  EXPECT_EQ(WebOriginOfUrl("https://Example.COM/login?x=1#y").value_or(""), "https://example.com");
  EXPECT_EQ(WebOriginOfUrl("https://example.com:443/").value_or(""), "https://example.com");
  EXPECT_EQ(WebOriginOfUrl("http://127.0.0.1:8080/a").value_or(""), "http://127.0.0.1:8080");
  EXPECT_EQ(WebOriginOfUrl("https://user:pw@bank.example/").value_or(""), "https://bank.example");
  EXPECT_FALSE(WebOriginOfUrl("example.com"));  // Frame URLs always have a scheme.
  EXPECT_FALSE(WebOriginOfUrl("file:///C:/x.html"));
  EXPECT_FALSE(WebOriginOfUrl("about:blank"));
  EXPECT_FALSE(WebOriginOfUrl("veyra://settings/"));
  EXPECT_FALSE(WebOriginOfUrl("javascript:alert(1)"));
}

TEST(PasswordsOrigin, UserInput) {
  EXPECT_EQ(OriginFromUserInput("example.com").value_or(""), "https://example.com");
  EXPECT_EQ(OriginFromUserInput(" http://a.example:81/x ").value_or(""), "http://a.example:81");
  EXPECT_FALSE(OriginFromUserInput("ftp://a.example"));
  EXPECT_FALSE(OriginFromUserInput(""));
}

TEST(PasswordsOrigin, HostAndScheme) {
  EXPECT_EQ(OriginHost("https://a.example:8443"), "a.example:8443");
  EXPECT_EQ(OriginScheme("http://a.example"), "http");
  EXPECT_EQ(OriginHost("android://x"), "");
}

TEST(PasswordsOrigin, RegistrableDomain) {
  EXPECT_EQ(RegistrableDomain("login.example.com"), "example.com");
  EXPECT_EQ(RegistrableDomain("example.com"), "example.com");
  EXPECT_EQ(RegistrableDomain("a.b.example.co.uk"), "example.co.uk");
  EXPECT_EQ(RegistrableDomain("co.uk"), "");
  EXPECT_EQ(RegistrableDomain("alice.github.io"), "alice.github.io");
  EXPECT_EQ(RegistrableDomain("shop.example.com.br"), "example.com.br");
  EXPECT_EQ(RegistrableDomain("x.example.co.zz"),
            "co.zz");  // Unlisted TLD: one label (no guessing).
  EXPECT_EQ(RegistrableDomain("app.pages.dev"), "app.pages.dev");  // Private section (hosting).
  EXPECT_EQ(RegistrableDomain("pages.dev"), "");
  EXPECT_EQ(RegistrableDomain("localhost"), "");
  EXPECT_EQ(RegistrableDomain("127.0.0.1"), "");
  EXPECT_EQ(RegistrableDomain("[::1]"), "");
}

TEST(PasswordsOrigin, Match) {
  EXPECT_EQ(MatchOrigin("https://example.com", "https://example.com"), MatchKind::kExact);
  // Same site, another host: listed with its host.
  EXPECT_EQ(MatchOrigin("https://login.example.com", "https://www.example.com"), MatchKind::kSameSite);
  // Never an https login on an http page, not even the same host.
  EXPECT_EQ(MatchOrigin("https://example.com", "http://example.com"), MatchKind::kNone);
  EXPECT_EQ(MatchOrigin("https://login.example.com", "http://www.example.com"), MatchKind::kNone);
  // An http login on the https page of the same host: the site moved to HTTPS.
  EXPECT_EQ(MatchOrigin("http://example.com", "https://example.com"), MatchKind::kExact);
  EXPECT_EQ(MatchOrigin("http://login.example.com", "https://www.example.com"), MatchKind::kSameSite);
  // Other sites, look-alikes and public suffixes.
  EXPECT_EQ(MatchOrigin("https://example.com", "https://example.com.evil.net"), MatchKind::kNone);
  EXPECT_EQ(MatchOrigin("https://example.com", "https://notexample.com"), MatchKind::kNone);
  EXPECT_EQ(MatchOrigin("https://alice.github.io", "https://bob.github.io"), MatchKind::kNone);
  EXPECT_EQ(MatchOrigin("https://a.co.uk", "https://b.co.uk"), MatchKind::kNone);
  // Ports must match; IP addresses have no subdomains.
  EXPECT_EQ(MatchOrigin("https://a.example.com:8443", "https://b.example.com"), MatchKind::kNone);
  EXPECT_EQ(MatchOrigin("http://127.0.0.1:1", "http://127.0.0.1:2"), MatchKind::kNone);
  EXPECT_EQ(MatchOrigin("http://127.0.0.1:1", "http://127.0.0.1:1"), MatchKind::kExact);
  EXPECT_EQ(MatchOrigin("http://localhost:1", "http://127.0.0.1:1"), MatchKind::kNone);
  // App realms never match web pages.
  EXPECT_EQ(MatchOrigin("android://hash@com.example/", "https://example.com"), MatchKind::kNone);
}

TEST(PasswordsOrigin, FrameAllowed) {
  EXPECT_TRUE(FrameAllowed("https://example.com", "https://example.com"));
  EXPECT_TRUE(FrameAllowed("https://login.example.com", "https://www.example.com"));
  EXPECT_FALSE(FrameAllowed("https://evil.net", "https://example.com"));
  EXPECT_FALSE(FrameAllowed("http://login.example.com", "https://www.example.com"));
  EXPECT_FALSE(FrameAllowed("http://localhost:5", "http://127.0.0.1:5"));
  EXPECT_FALSE(FrameAllowed("", "https://example.com"));
}
