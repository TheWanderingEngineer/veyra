// Covers: HIS-001 (recorded schemes), HIS-007 (host matching), OMN-002

#include "app/features/history/core/history_url.h"

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::history;

TEST(HistoryUrl, RecordsOnlyWebAndFileUrls) {
  EXPECT_TRUE(ShouldRecordUrl("https://example.com/"));
  EXPECT_TRUE(ShouldRecordUrl("http://localhost:3000/app?x=1#y"));
  EXPECT_TRUE(ShouldRecordUrl("HTTPS://Example.com/"));
  EXPECT_TRUE(ShouldRecordUrl("file:///C:/Users/me/notes.html"));
  for (const char* url :
       {"veyra://history/", "veyra://newtab/", "about:blank", "chrome://settings", "devtools://devtools/x",
        "data:text/html,hi", "blob:https://example.com/1234", "chrome-extension://abc/popup.html",
        "javascript:alert(1)", "view-source:https://example.com/", "ftp://example.com/", "", "https://",
        "https:///path", "not a url", "mailto:a@b.c"}) {
    EXPECT_FALSE(ShouldRecordUrl(url)) << url;
  }
  // Embedded credentials are never stored.
  EXPECT_FALSE(ShouldRecordUrl("https://user:secret@example.com/"));
  EXPECT_FALSE(ShouldRecordUrl("https://" + std::string(kMaxUrlBytes, 'a') + ".com/"));
  // WRK-001: a workspace document is kept (with its title); other addresses on those hosts are not.
  EXPECT_TRUE(ShouldRecordUrl("veyra://kanban/?id=0123456789abcdef"));
  EXPECT_FALSE(ShouldRecordUrl("veyra://kanban/"));
  EXPECT_FALSE(ShouldRecordUrl("veyra://pomodoro/?id=nothex"));
}

TEST(HistoryUrl, LiveTitlesOfWorkspaceDocsAreNotStored) {
  const std::string doc = "veyra://pomodoro/?id=0123456789abcdef";
  EXPECT_TRUE(IsLiveTitle(doc, "12:34 \xC2\xB7 Focus"));
  EXPECT_TRUE(IsLiveTitle(doc, "0:05 \xC2\xB7 Short break"));
  EXPECT_TRUE(IsLiveTitle(doc, "1:30:00 \xC2\xB7 Paused"));
  EXPECT_FALSE(IsLiveTitle(doc, "Pomodoro"));
  EXPECT_FALSE(IsLiveTitle(doc, "12:34 Focus"));
  EXPECT_FALSE(IsLiveTitle(doc, "12 \xC2\xB7 Focus"));
  EXPECT_FALSE(IsLiveTitle(doc, "123:45 \xC2\xB7 Focus"));
  EXPECT_FALSE(IsLiveTitle("https://example.com/", "12:34 \xC2\xB7 Focus"));
}

TEST(HistoryUrl, SchemeAndHost) {
  EXPECT_EQ(SchemeOf("HTTPS://x"), "https");
  EXPECT_EQ(SchemeOf("chrome-extension://abc"), "chrome-extension");
  EXPECT_EQ(SchemeOf("example.com"), "");
  EXPECT_EQ(HostOf("https://WWW.Example.com:8443/a?b#c"), "www.example.com");
  EXPECT_EQ(HostOf("https://u:p@example.com/"), "example.com");
  EXPECT_EQ(HostOf("http://[::1]:8080/"), "[::1]");
  EXPECT_EQ(HostOf("file:///C:/x"), "");
  EXPECT_EQ(HostOf("about:blank"), "");
}

TEST(HistoryUrl, UrlKeyStripsSchemeAndWww) {
  EXPECT_EQ(UrlKey("https://www.github.com/User/Repo"), "github.com/User/Repo");
  EXPECT_EQ(UrlKey("http://example.com/"), "example.com/");
  EXPECT_EQ(UrlKey("https://wwwx.com/"), "wwwx.com/");
  EXPECT_EQ(UrlKey("file:///C:/a.html"), "/C:/a.html");
  EXPECT_EQ(NormalizeTypedText("  HTTPS://www.Git"), "Git");
  EXPECT_EQ(NormalizeTypedText("http://"), "");
  EXPECT_EQ(NormalizeTypedText("mdn csp "), "mdn csp ");
}

TEST(HistoryUrl, HostMatchesSubdomainsOnly) {
  EXPECT_TRUE(HostMatches("example.com", "example.com"));
  EXPECT_TRUE(HostMatches("a.b.example.com", "example.com"));
  EXPECT_FALSE(HostMatches("badexample.com", "example.com"));
  EXPECT_FALSE(HostMatches("example.com", "a.example.com"));
  EXPECT_FALSE(HostMatches("example.com", ""));
}

TEST(HistoryUrl, NormalizeHostInput) {
  EXPECT_EQ(NormalizeHostInput(" Example.COM "), "example.com");
  EXPECT_EQ(NormalizeHostInput("https://www.example.com/path?q"), "www.example.com");
  EXPECT_EQ(NormalizeHostInput("localhost:3000/x"), "localhost");
  EXPECT_EQ(NormalizeHostInput("[::1]:80"), "[::1]");
  EXPECT_EQ(NormalizeHostInput("example.com."), "example.com");
  EXPECT_EQ(NormalizeHostInput(""), "");
  EXPECT_EQ(NormalizeHostInput("exa mple.com"), "");
  EXPECT_EQ(NormalizeHostInput("ex'ample.com"), "");
  EXPECT_EQ(NormalizeHostInput("a..b"), "");
  EXPECT_EQ(NormalizeHostInput(".example.com"), "");
  EXPECT_EQ(NormalizeHostInput(std::string(300, 'a')), "");
}

TEST(HistoryUrl, FtsQueryIsQuotedAndInert) {
  EXPECT_EQ(BuildFtsQuery("mdn csp"), "\"mdn\"* \"csp\"*");
  EXPECT_EQ(BuildFtsQuery("github.com/user"), "\"github\"* \"com\"* \"user\"*");
  // FTS syntax becomes plain words.
  EXPECT_EQ(BuildFtsQuery("a\" OR title:* NEAR(x"), "\"a\"* \"OR\"* \"title\"* \"NEAR\"* \"x\"*");
  EXPECT_EQ(BuildFtsQuery("  ...  "), "");
  EXPECT_EQ(BuildFtsQuery("\xC3\xA9t\xC3\xA9"), "\"\xC3\xA9t\xC3\xA9\"*");
  EXPECT_EQ(BuildFtsQuery("1 2 3 4 5 6 7 8 9 10"), "\"1\"* \"2\"* \"3\"* \"4\"* \"5\"* \"6\"* \"7\"* \"8\"*");
}

TEST(HistoryUrl, Utf8Helpers) {
  EXPECT_EQ(TruncateUtf8("abc", 10), "abc");
  EXPECT_EQ(TruncateUtf8("a\xC3\xA9", 2), "a");  // Does not split é.
  EXPECT_EQ(TruncateUtf8("a\xC3\xA9", 3), "a\xC3\xA9");
  EXPECT_TRUE(IsValidUtf8("plain \xD9\x85 \xF0\x9F\x98\x80"));
  EXPECT_FALSE(IsValidUtf8("\xC3"));
  EXPECT_FALSE(IsValidUtf8("\xC0\xAF"));        // Overlong.
  EXPECT_FALSE(IsValidUtf8("\xED\xA0\x80"));    // Surrogate.
}
