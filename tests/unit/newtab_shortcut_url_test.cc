// Covers: NTP-003 (pinned tiles), bridge argument validation

#include "app/features/newtab/core/shortcut_url.h"

#include <string>

#include "tests/gtest/include/gtest/gtest.h"

using veyra::newtab::CleanShortcutTitle;
using veyra::newtab::NormalizeShortcutUrl;

TEST(NewtabShortcutUrl, AcceptsHttpAndHttps) {
  EXPECT_EQ(NormalizeShortcutUrl("https://example.com"), "https://example.com/");
  EXPECT_EQ(NormalizeShortcutUrl("http://example.com/a?b=c#d"), "http://example.com/a?b=c#d");
  EXPECT_EQ(NormalizeShortcutUrl("  HTTPS://Example.COM/Path  "), "https://example.com/Path");
  EXPECT_EQ(NormalizeShortcutUrl("https://localhost:3000/x"), "https://localhost:3000/x");
  EXPECT_EQ(NormalizeShortcutUrl("http://[::1]:8080/"), "http://[::1]:8080/");
  EXPECT_EQ(NormalizeShortcutUrl("https://example.com?q=1"), "https://example.com/?q=1");
  EXPECT_EQ(NormalizeShortcutUrl("https://b\xC3\xBC" "cher.de/"), "https://b\xC3\xBC" "cher.de/");
}

TEST(NewtabShortcutUrl, AddsHttpsWithoutScheme) {
  EXPECT_EQ(NormalizeShortcutUrl("github.com"), "https://github.com/");
  EXPECT_EQ(NormalizeShortcutUrl("github.com/veyra"), "https://github.com/veyra");
  // Local dev servers default to http; an explicit scheme is kept.
  EXPECT_EQ(NormalizeShortcutUrl("localhost:5173"), "http://localhost:5173/");
  EXPECT_EQ(NormalizeShortcutUrl("127.0.0.1:8080/x"), "http://127.0.0.1:8080/x");
  EXPECT_EQ(NormalizeShortcutUrl("app.localhost"), "http://app.localhost/");
  EXPECT_EQ(NormalizeShortcutUrl("https://localhost:8443"), "https://localhost:8443/");
  EXPECT_EQ(NormalizeShortcutUrl("notlocalhost.com"), "https://notlocalhost.com/");
}

TEST(NewtabShortcutUrl, RejectsOtherSchemes) {
  EXPECT_EQ(NormalizeShortcutUrl("javascript:alert(1)"), "");
  EXPECT_EQ(NormalizeShortcutUrl("JavaScript://example.com/%0Aalert(1)"), "");
  EXPECT_EQ(NormalizeShortcutUrl("data:text/html,<b>x</b>"), "");
  EXPECT_EQ(NormalizeShortcutUrl("file:///C:/Windows"), "");
  EXPECT_EQ(NormalizeShortcutUrl("veyra://settings/"), "");
  EXPECT_EQ(NormalizeShortcutUrl("chrome://settings/"), "");
  EXPECT_EQ(NormalizeShortcutUrl("ftp://example.com/"), "");
  EXPECT_EQ(NormalizeShortcutUrl("mailto:someone@example.com"), "");
}

TEST(NewtabShortcutUrl, RejectsMalformed) {
  EXPECT_EQ(NormalizeShortcutUrl(""), "");
  EXPECT_EQ(NormalizeShortcutUrl("   "), "");
  EXPECT_EQ(NormalizeShortcutUrl("https://"), "");
  EXPECT_EQ(NormalizeShortcutUrl("https:///path"), "");
  EXPECT_EQ(NormalizeShortcutUrl("https://user:pw@example.com/"), "");
  EXPECT_EQ(NormalizeShortcutUrl("https://exa mple.com/"), "");
  EXPECT_EQ(NormalizeShortcutUrl("https://example.com/a b"), "");
  EXPECT_EQ(NormalizeShortcutUrl("https://example.com/\x01"), "");
  EXPECT_EQ(NormalizeShortcutUrl("https://example.com:0/"), "");
  EXPECT_EQ(NormalizeShortcutUrl("https://example.com:65536/"), "");
  EXPECT_EQ(NormalizeShortcutUrl("https://example.com:/"), "");
  EXPECT_EQ(NormalizeShortcutUrl("https://example.com:12ab/"), "");
  EXPECT_EQ(NormalizeShortcutUrl("https://.example.com/"), "");
  EXPECT_EQ(NormalizeShortcutUrl("https://exa..mple.com/"), "");
  EXPECT_EQ(NormalizeShortcutUrl("https://ex<ample.com/"), "");
  EXPECT_EQ(NormalizeShortcutUrl("https://example.com\\@evil.com/"), "");
  EXPECT_EQ(NormalizeShortcutUrl("https://[::1/"), "");
  EXPECT_EQ(NormalizeShortcutUrl("https://[zz::1]/"), "");
  EXPECT_EQ(NormalizeShortcutUrl("https://example.com/" + std::string(2100, 'a')), "");
}

TEST(NewtabShortcutUrl, CleansTitles) {
  EXPECT_EQ(CleanShortcutTitle("  GitHub \n "), "GitHub");
  EXPECT_EQ(CleanShortcutTitle(std::string(200, 'x')).size(), 80u);
  EXPECT_EQ(CleanShortcutTitle(""), "");
}
