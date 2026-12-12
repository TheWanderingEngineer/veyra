// Covers: WRK-005 (the Dashboard's web requests: allowed addresses, redirects resolved and checked, local hosts,
// reply types and picture sniffing, text as UTF-8, the per-dashboard rate limit, the answer cache, the document id
// of a tab address, notification text)

#include <string>

#include "app/features/dashboard/core/dashboard_fetch.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::dashboard {
namespace {

TEST(DashboardFetch, Kinds) {
  for (const char* k : {"text", "json", "feed", "image"}) {
    ASSERT_TRUE(ParseFetchKind(k));
    EXPECT_EQ(FetchKindName(*ParseFetchKind(k)), k);
  }
  EXPECT_FALSE(ParseFetchKind("html"));
  EXPECT_FALSE(ParseFetchKind(""));
}

TEST(DashboardFetch, OnlyWebAddresses) {
  EXPECT_TRUE(CheckFetchUrl("https://example.com/a?b=1").ok);
  EXPECT_TRUE(CheckFetchUrl("http://127.0.0.1:8080/x").ok);
  EXPECT_TRUE(CheckFetchUrl("  https://example.com  ").ok);
  for (const char* bad : {"file:///C:/Windows/win.ini", "veyra://settings/", "veyra://dashboard/?id=0123456789abcdef",
                          "data:text/html,hi", "javascript:alert(1)", "ftp://example.com/", "about:blank",
                          "chrome://version", "example.com", "//example.com/", "https://", "https:///path",
                          "https://exa mple.com/", "https://example.com/a b", "https://user:pw@example.com/",
                          "https://user@example.com/", "https://example.com:99999/", "https://example.com:x/",
                          "https://ex<ample.com/", "https://[zz::1]/", ""}) {
    EXPECT_FALSE(CheckFetchUrl(bad).ok) << bad;
  }
  EXPECT_FALSE(CheckFetchUrl("https://example.com/" + std::string(kMaxUrlBytes, 'a')).ok);
  EXPECT_FALSE(CheckFetchUrl("https://example.com/\x01").ok);
  EXPECT_EQ(CheckFetchUrl("file:///x").error, "only web addresses (http, https) can be fetched");
}

TEST(DashboardFetch, NormalizesTheAddress) {
  const UrlCheck u = CheckFetchUrl("HTTPS://Example.COM:8443?q=A#frag");
  ASSERT_TRUE(u.ok);
  EXPECT_EQ(u.url, "https://example.com:8443/?q=A");
  EXPECT_EQ(u.host, "example.com");
  EXPECT_EQ(CheckFetchUrl("http://[::1]:9000/p").host, "::1");
  EXPECT_EQ(CheckFetchUrl("https://example.com/Path/X").url, "https://example.com/Path/X");
}

TEST(DashboardFetch, LocalHosts) {
  for (const char* h : {"localhost", "app.localhost", "127.0.0.1", "127.9.9.9", "10.1.2.3", "172.16.0.1",
                        "172.31.255.255", "192.168.1.1", "169.254.1.1", "0.0.0.0", "100.74.232.97", "::1", "[::1]",
                        "fd00::1", "fe80::1", "::ffff:192.168.0.1", "router", "nas.local", "printer.lan",
                        "box.home.arpa", "LOCALHOST", "localhost."}) {
    EXPECT_TRUE(IsLocalHost(h)) << h;
  }
  for (const char* h : {"example.com", "8.8.8.8", "172.32.0.1", "192.169.0.1", "1.1.1.1", "2606:4700::1111",
                        "::ffff:8.8.8.8", "api.open-meteo.com", "100.128.0.1"}) {
    EXPECT_FALSE(IsLocalHost(h)) << h;
  }
}

// 2026-12-12 security audit S3: every spelling Chromium reads as a local address is local here too.
TEST(DashboardFetch, LocalHostsInEverySpelling) {
  for (const char* h : {"127.1", "127.0.1", "2130706433", "0x7f000001", "0x7f.0.0.1", "0177.0.0.1", "0177.1",
                        "0x7F.1", "0", "0x0", "10.1", "167772161", "192.168.257", "3232235777",
                        "0300.0250.1.1", "[::ffff:7f00:1]", "::ffff:7f00:1", "0:0:0:0:0:0:0:1",
                        "[0:0:0:0:0:0:0:1]", "0000::0001", "::", "::127.0.0.1", "::ffff:c0a8:101",
                        "64:ff9b::7f00:1", "64:ff9b::10.0.0.1", "FC00::1", "febf::1", "fec0::1", "fe80::1%eth0",
                        "::ffff:0a00:0001", "1::2::3", ":::", "1:2:3:4:5:6:7:8:9", "[::1]"}) {
    EXPECT_TRUE(IsLocalHost(h)) << h;
  }
  for (const char* h : {"8.8.8.8", "134744072", "0x08080808", "8.8.2056", "010.010.010.010",
                        "::ffff:808:808", "[::ffff:8.8.8.8]", "2001:4860:4860::8888", "64:ff9b::808:808",
                        "2606:4700:4700:0:0:0:0:1111", "example.123x", "1.1.1.1.example"}) {
    EXPECT_FALSE(IsLocalHost(h)) << h;
  }
}

TEST(DashboardFetch, ResolvesRedirects) {
  const std::string base = "https://a.example/dir/page.html?x=1";
  EXPECT_EQ(ResolveUrl(base, "https://b.example/z"), "https://b.example/z");
  EXPECT_EQ(ResolveUrl(base, "//c.example/y"), "https://c.example/y");
  EXPECT_EQ(ResolveUrl(base, "/root?q=2"), "https://a.example/root?q=2");
  EXPECT_EQ(ResolveUrl(base, "other.html"), "https://a.example/dir/other.html");
  EXPECT_EQ(ResolveUrl(base, "../up/x"), "https://a.example/up/x");
  EXPECT_EQ(ResolveUrl(base, "./same#frag"), "https://a.example/dir/same");
  EXPECT_EQ(ResolveUrl(base, "?only=1"), "https://a.example/dir/page.html?only=1");
  EXPECT_EQ(ResolveUrl(base, "/a/b/../../../c"), "https://a.example/c");
  EXPECT_EQ(ResolveUrl("https://a.example", "next"), "https://a.example/next");
  // Another scheme is returned as it is; CheckFetchUrl refuses it.
  EXPECT_EQ(ResolveUrl(base, "file:///etc/passwd"), "file:///etc/passwd");
  EXPECT_FALSE(CheckFetchUrl(ResolveUrl(base, "file:///etc/passwd")).ok);
  EXPECT_FALSE(CheckFetchUrl(ResolveUrl(base, "veyra://settings/")).ok);
  EXPECT_EQ(ResolveUrl(base, ""), "");
  EXPECT_EQ(ResolveUrl("not a url", "x"), "");
}

TEST(DashboardFetch, ContentTypes) {
  EXPECT_EQ(MimeType("Text/HTML; charset=ISO-8859-1"), "text/html");
  EXPECT_EQ(Charset("text/html; Charset=\"ISO-8859-1\""), "iso-8859-1");
  EXPECT_EQ(Charset("application/json"), "");
  for (const char* t : {"text/html", "application/xhtml+xml", "text/plain", ""}) {
    EXPECT_TRUE(IsAcceptedType(FetchKind::kText, t)) << t;
  }
  for (const char* t : {"application/rss+xml", "application/atom+xml", "text/xml", "application/feed+json"}) {
    EXPECT_TRUE(IsAcceptedType(FetchKind::kFeed, t)) << t;
  }
  EXPECT_TRUE(IsAcceptedType(FetchKind::kJson, "application/json"));
  EXPECT_TRUE(IsAcceptedType(FetchKind::kJson, "application/vnd.api+json"));
  for (const char* t : {"image/png", "video/mp4", "audio/mpeg", "application/pdf", "application/zip",
                        "application/octet-stream", "font/woff2"}) {
    EXPECT_FALSE(IsAcceptedType(FetchKind::kText, t)) << t;
    EXPECT_FALSE(IsAcceptedType(FetchKind::kJson, t)) << t;
  }
  EXPECT_TRUE(IsAcceptedType(FetchKind::kImage, "image/png"));
  EXPECT_FALSE(IsAcceptedType(FetchKind::kImage, "image/svg+xml"));
  EXPECT_FALSE(IsAcceptedType(FetchKind::kImage, "text/html"));
  EXPECT_FALSE(IsAcceptedType(FetchKind::kImage, ""));
}

TEST(DashboardFetch, SniffsPictures) {
  EXPECT_EQ(SniffImage(std::string("\x89PNG\r\n\x1a\n....", 12)), "image/png");
  EXPECT_EQ(SniffImage("\xFF\xD8\xFF\xE0rest"), "image/jpeg");
  EXPECT_EQ(SniffImage("GIF89a...."), "image/gif");
  EXPECT_EQ(SniffImage("RIFF\x10\x00\x00\x00WEBPVP8 "), "");  // NUL in the literal: cut short
  EXPECT_EQ(SniffImage(std::string("RIFF\x10\x00\x00\x00WEBPVP8 ", 16)), "image/webp");
  EXPECT_EQ(SniffImage(std::string("\x00\x00\x01\x00\x01\x00", 6)), "image/x-icon");
  EXPECT_EQ(SniffImage(std::string("\x00\x00\x00\x1c" "ftypavif", 12)), "image/avif");
  EXPECT_EQ(SniffImage("<svg xmlns=\"http://www.w3.org/2000/svg\"/>"), "");
  EXPECT_EQ(SniffImage("<html>"), "");
  EXPECT_EQ(SniffImage(""), "");
}

TEST(DashboardFetch, TextAsUtf8) {
  EXPECT_EQ(ToUtf8("caf\xC3\xA9", ""), "caf\xC3\xA9");
  EXPECT_EQ(ToUtf8("\xEF\xBB\xBFhi", ""), "hi");
  // Latin-1 / windows-1252 by header or by the document's own declaration.
  EXPECT_EQ(ToUtf8("caf\xE9 \x80", "iso-8859-1"), "caf\xC3\xA9 \xE2\x82\xAC");
  EXPECT_EQ(ToUtf8("<meta charset=\"windows-1252\">\x93x\x94", ""), "<meta charset=\"windows-1252\">\xE2\x80\x9Cx\xE2\x80\x9D");
  EXPECT_EQ(ToUtf8("<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?><a>\xE9</a>", ""),
            "<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?><a>\xC3\xA9</a>");
  // UTF-16 with a byte order mark.
  EXPECT_EQ(ToUtf8(std::string("\xFF\xFEh\x00i\x00", 6), ""), "hi");
  EXPECT_EQ(ToUtf8(std::string("\xFE\xFF\x00h\x00i", 6), ""), "hi");
  // Invalid UTF-8: replaced, never passed on.
  EXPECT_EQ(ToUtf8("a\xFF" "b", "utf-8"), "a\xEF\xBF\xBD" "b");
  EXPECT_EQ(ToUtf8("\xC0\xAF", ""), "\xEF\xBF\xBD\xEF\xBF\xBD");     // overlong
  EXPECT_EQ(ToUtf8("\xED\xA0\x80", ""), "\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD");  // surrogate
  EXPECT_EQ(ToUtf8("\xF0\x9F\x98\x80", ""), "\xF0\x9F\x98\x80");
  EXPECT_EQ(ToUtf8(std::string("a\0b", 3), ""), "ab");
  EXPECT_TRUE(LooksBinary(std::string("PK\x03\x04\x00\x00", 6)));
  EXPECT_FALSE(LooksBinary("<html><body>ok</body></html>"));
  EXPECT_FALSE(LooksBinary(std::string("\xFF\xFEh\x00", 4)));
}

TEST(DashboardFetch, RateLimitPerDashboard) {
  RateLimiter limit(3, 60000);
  EXPECT_TRUE(limit.Allow("a", 1000));
  EXPECT_TRUE(limit.Allow("a", 2000));
  EXPECT_TRUE(limit.Allow("a", 3000));
  EXPECT_FALSE(limit.Allow("a", 4000));
  EXPECT_TRUE(limit.Allow("b", 4000));  // another dashboard has its own budget
  EXPECT_EQ(limit.RetryAfterMs("a", 4000), 57000);
  EXPECT_EQ(limit.RetryAfterMs("b", 4000), 0);
  EXPECT_FALSE(limit.Allow("a", 60999));
  EXPECT_TRUE(limit.Allow("a", 61000));  // the first one left the window
  EXPECT_EQ(kMaxFetchesPerMinute, 30);
  EXPECT_EQ(kMinRefreshMs, 60000);
}

TEST(DashboardFetch, AnswerCache) {
  ReplyCache cache(3, 100);
  const std::string k1 = ReplyCache::Key(FetchKind::kText, "https://a/");
  EXPECT_NE(k1, ReplyCache::Key(FetchKind::kJson, "https://a/"));
  cache.Put(k1, {200, "https://a/", "text/html", "hello", 1000});
  ASSERT_TRUE(cache.Get(k1, 1500, kMinRefreshMs));
  EXPECT_EQ(cache.Get(k1, 1500, kMinRefreshMs)->body, "hello");
  EXPECT_FALSE(cache.Get(k1, 1000 + kMinRefreshMs, kMinRefreshMs));  // too old: fetched again
  EXPECT_FALSE(cache.Get(k1, 500, kMinRefreshMs));                    // clock went back
  cache.Put("b", {200, "", "", "bb", 1000});
  cache.Put("c", {200, "", "", "cc", 1000});
  ASSERT_TRUE(cache.Get(k1, 1100, kMinRefreshMs));  // k1 is the most recent now
  cache.Put("d", {200, "", "", "dd", 1000});        // 4 > 3 entries: "b" (least recent) goes
  EXPECT_EQ(cache.size(), 3u);
  EXPECT_FALSE(cache.Get("b", 1100, kMinRefreshMs));
  EXPECT_TRUE(cache.Get(k1, 1100, kMinRefreshMs));
  cache.Put("big", {200, "", "", std::string(90, 'x'), 1000});  // bytes cap: older ones go
  EXPECT_LE(cache.bytes(), 100u);
  EXPECT_TRUE(cache.Get("big", 1100, kMinRefreshMs));
  cache.Put("huge", {200, "", "", std::string(101, 'x'), 1000});  // larger than the cache: not kept
  EXPECT_FALSE(cache.Get("huge", 1100, kMinRefreshMs));
  cache.Clear();
  EXPECT_EQ(cache.size(), 0u);
  EXPECT_EQ(cache.bytes(), 0u);
}

TEST(DashboardFetch, DocumentIdOfTheTab) {
  EXPECT_EQ(DashboardIdFromUrl("veyra://dashboard/?id=0123456789abcdef"), "0123456789abcdef");
  EXPECT_EQ(DashboardIdFromUrl("veyra://dashboard/?x=1&id=0123456789abcdef#a"), "0123456789abcdef");
  EXPECT_EQ(DashboardIdFromUrl("veyra://dashboard/?id=0123456789ABCDEF"), "");
  EXPECT_EQ(DashboardIdFromUrl("veyra://kanban/?id=0123456789abcdef"), "");
  EXPECT_EQ(DashboardIdFromUrl("veyra://dashboard/"), "");
  EXPECT_EQ(DashboardIdFromUrl("https://dashboard/?id=0123456789abcdef"), "");
}

TEST(DashboardFetch, NotificationText) {
  EXPECT_EQ(OneLine("  Price\n dropped\t to  18.99 ", 100), "Price dropped to 18.99");
  EXPECT_EQ(OneLine("abcdefghij", 8), "abcde\xE2\x80\xA6");
  // Cut on a character boundary: "é" is two bytes.
  EXPECT_EQ(OneLine("\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9", 6), "\xC3\xA9\xE2\x80\xA6");
  EXPECT_EQ(OneLine("bad \xFF byte", 100), "bad \xEF\xBF\xBD byte");
  EXPECT_EQ(OneLine("", 10), "");
}

}  // namespace
}  // namespace veyra::dashboard
