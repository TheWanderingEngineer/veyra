// Covers: UI-040 (error page kinds, URL building/parsing, ignored errors),
// UI-041 / SEC-005 (certificate errors keep Chromium's interstitial),
// SEC-006 (veyra://error is an internal page; values are validated).

#include "app/core/error_pages.h"

#include "app/core/internal_pages.h"
#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra;

TEST(ErrorPages, KindForNetError) {
  EXPECT_EQ(ErrorKindForNetError(-106), ErrorPageKind::kOffline);     // INTERNET_DISCONNECTED
  EXPECT_EQ(ErrorKindForNetError(-105), ErrorPageKind::kDns);         // NAME_NOT_RESOLVED
  EXPECT_EQ(ErrorKindForNetError(-137), ErrorPageKind::kDns);         // NAME_RESOLUTION_FAILED
  EXPECT_EQ(ErrorKindForNetError(-802), ErrorPageKind::kDns);         // DNS_SERVER_FAILED
  EXPECT_EQ(ErrorKindForNetError(-102), ErrorPageKind::kConnection);  // CONNECTION_REFUSED
  EXPECT_EQ(ErrorKindForNetError(-101), ErrorPageKind::kConnection);  // CONNECTION_RESET
  EXPECT_EQ(ErrorKindForNetError(-100), ErrorPageKind::kConnection);  // CONNECTION_CLOSED
  EXPECT_EQ(ErrorKindForNetError(-324), ErrorPageKind::kConnection);  // EMPTY_RESPONSE
  EXPECT_EQ(ErrorKindForNetError(-7), ErrorPageKind::kTimeout);       // TIMED_OUT
  EXPECT_EQ(ErrorKindForNetError(-118), ErrorPageKind::kTimeout);     // CONNECTION_TIMED_OUT
  EXPECT_EQ(ErrorKindForNetError(-107), ErrorPageKind::kSsl);         // SSL_PROTOCOL_ERROR
  EXPECT_EQ(ErrorKindForNetError(-113), ErrorPageKind::kSsl);         // VERSION_OR_CIPHER_MISMATCH
  EXPECT_EQ(ErrorKindForNetError(-312), ErrorPageKind::kGeneric);     // UNSAFE_PORT
  EXPECT_EQ(ErrorKindForNetError(-6), ErrorPageKind::kGeneric);       // FILE_NOT_FOUND
  EXPECT_EQ(ErrorKindForNetError(-379), ErrorPageKind::kGeneric);     // HTTP_RESPONSE_CODE_FAILURE
}

TEST(ErrorPages, IgnoredErrors) {
  EXPECT_FALSE(ShouldShowErrorPage(0));     // OK
  EXPECT_FALSE(ShouldShowErrorPage(-3));    // ABORTED: stop, downloads
  EXPECT_FALSE(ShouldShowErrorPage(-20));   // BLOCKED_BY_CLIENT
  EXPECT_FALSE(ShouldShowErrorPage(-22));   // BLOCKED_BY_ADMINISTRATOR
  EXPECT_FALSE(ShouldShowErrorPage(-110));  // SSL_CLIENT_AUTH_CERT_NEEDED
  EXPECT_FALSE(ShouldShowErrorPage(-150));  // SSL_PINNED_KEY_NOT_IN_CERT_CHAIN
  EXPECT_FALSE(ShouldShowErrorPage(-400));  // CACHE_MISS (form resubmission)
  // Every certificate error keeps Chromium's interstitial (SEC-005, UI-041).
  for (int code = -200; code >= -299; --code) {
    EXPECT_FALSE(ShouldShowErrorPage(code)) << code;
  }
  EXPECT_TRUE(ShouldShowErrorPage(-102));
  EXPECT_TRUE(ShouldShowErrorPage(-105));
  EXPECT_TRUE(ShouldShowErrorPage(-106));
  EXPECT_TRUE(ShouldShowErrorPage(-107));
  EXPECT_TRUE(ShouldShowErrorPage(-118));
  EXPECT_TRUE(ShouldShowErrorPage(-312));
}

TEST(ErrorPages, KindNames) {
  for (ErrorPageKind kind :
       {ErrorPageKind::kOffline, ErrorPageKind::kDns, ErrorPageKind::kConnection,
        ErrorPageKind::kTimeout, ErrorPageKind::kSsl, ErrorPageKind::kGeneric,
        ErrorPageKind::kCrashed}) {
    ErrorPageKind parsed = ErrorPageKind::kGeneric;
    ASSERT_TRUE(ParseErrorPageKind(ErrorPageKindName(kind), &parsed));
    EXPECT_EQ(parsed, kind);
  }
  ErrorPageKind parsed;
  EXPECT_FALSE(ParseErrorPageKind("Offline", &parsed));
  EXPECT_FALSE(ParseErrorPageKind("", &parsed));
}

TEST(ErrorPages, TargetUrls) {
  EXPECT_TRUE(IsErrorPageTargetUrl("http://127.0.0.1:1/"));
  EXPECT_TRUE(IsErrorPageTargetUrl("HTTPS://example.com/a?b#c"));
  EXPECT_TRUE(IsErrorPageTargetUrl("file:///C:/missing.html"));
  EXPECT_FALSE(IsErrorPageTargetUrl("veyra://newtab/"));
  EXPECT_FALSE(IsErrorPageTargetUrl("chrome://settings/"));
  EXPECT_FALSE(IsErrorPageTargetUrl("javascript:alert(1)"));
  EXPECT_FALSE(IsErrorPageTargetUrl("data:text/html,x"));
  EXPECT_FALSE(IsErrorPageTargetUrl(""));
  EXPECT_FALSE(IsErrorPageTargetUrl("http://a/\nb"));
  EXPECT_FALSE(IsErrorPageTargetUrl("http://a/" + std::string(kMaxErrorPageTargetUrl, 'x')));

  EXPECT_TRUE(IsCrashPageTargetUrl("https://example.com/"));
  EXPECT_TRUE(IsCrashPageTargetUrl("data:text/html,crashtest"));
  EXPECT_FALSE(IsCrashPageTargetUrl("veyra://error/?kind=crashed"));
  EXPECT_FALSE(IsCrashPageTargetUrl("javascript:alert(1)"));
  EXPECT_FALSE(IsCrashPageTargetUrl("no-scheme"));
}

TEST(ErrorPages, IsInternalPage) {
  EXPECT_EQ(InternalPageHost("veyra://error/?kind=dns"), "error");
  EXPECT_EQ(InternalPageFile("error", "/"), "error.html");
  EXPECT_TRUE(IsErrorPageUrl("veyra://error/"));
  EXPECT_FALSE(IsErrorPageUrl("veyra://errors/"));
  EXPECT_FALSE(IsErrorPageUrl("https://error/"));
}

TEST(ErrorPages, BuildAndParseRoundTrip) {
  ErrorPageParams in;
  in.kind = ErrorPageKind::kConnection;
  in.code = -102;
  in.code_name = "ERR_CONNECTION_REFUSED";
  in.url = "http://127.0.0.1:1/a b?x=1&y=<script>\"'#frag";
  in.nonce = "0123456789abcdef";
  const std::string url = BuildErrorPageUrl(in);
  EXPECT_EQ(url.rfind("veyra://error/?kind=connection&code=-102&name=ERR_CONNECTION_REFUSED&url=", 0), 0u);
  // Nothing from the failed URL survives unescaped.
  EXPECT_EQ(url.find('<'), std::string::npos);
  EXPECT_EQ(url.find('"'), std::string::npos);
  EXPECT_EQ(url.find(' '), std::string::npos);
  EXPECT_EQ(url.find('#'), std::string::npos);
  EXPECT_NE(url.find("url=http%3A%2F%2F127.0.0.1%3A1%2Fa%20b%3Fx%3D1%26y%3D%3Cscript%3E"),
            std::string::npos);

  ErrorPageParams out;
  ASSERT_TRUE(ParseErrorPageUrl(url, &out));
  EXPECT_EQ(out.kind, in.kind);
  EXPECT_EQ(out.code, in.code);
  EXPECT_EQ(out.code_name, in.code_name);
  EXPECT_EQ(out.url, in.url);
  EXPECT_EQ(out.nonce, in.nonce);
  EXPECT_EQ(ErrorPageDisplayUrl(url), in.url);
}

TEST(ErrorPages, BuildDropsUnsafeNameAndNonce) {
  ErrorPageParams in;
  in.kind = ErrorPageKind::kGeneric;
  in.code = -2;
  in.code_name = "<b>bold</b>";
  in.url = "https://example.com/";
  in.nonce = "not hex!";
  const std::string url = BuildErrorPageUrl(in);
  EXPECT_EQ(url, "veyra://error/?kind=generic&code=-2&url=https%3A%2F%2Fexample.com%2F");
  EXPECT_EQ(SanitizeErrorCodeName("ERR_NAME_NOT_RESOLVED"), "ERR_NAME_NOT_RESOLVED");
  EXPECT_EQ(SanitizeErrorCodeName("err_lower"), "");
  EXPECT_EQ(SanitizeErrorCodeName(std::string(65, 'A')), "");
}

TEST(ErrorPages, ParseRejectsInvalid) {
  ErrorPageParams out;
  const std::string ok_url = "url=https%3A%2F%2Fexample.com%2F";
  EXPECT_TRUE(ParseErrorPageUrl("veyra://error/?kind=dns&code=-105&" + ok_url, &out));
  EXPECT_TRUE(ParseErrorPageUrl("veyra://error/?" + ok_url + "&code=-105&kind=dns#x", &out));
  EXPECT_EQ(out.kind, ErrorPageKind::kDns);
  // Not an error page / wrong path.
  EXPECT_FALSE(ParseErrorPageUrl("veyra://newtab/?kind=dns&code=-105&" + ok_url, &out));
  EXPECT_FALSE(ParseErrorPageUrl("veyra://error/x?kind=dns&code=-105&" + ok_url, &out));
  EXPECT_FALSE(ParseErrorPageUrl("veyra://error/", &out));
  // Missing or invalid values.
  EXPECT_FALSE(ParseErrorPageUrl("veyra://error/?code=-105&" + ok_url, &out));
  EXPECT_FALSE(ParseErrorPageUrl("veyra://error/?kind=dns&" + ok_url, &out));
  EXPECT_FALSE(ParseErrorPageUrl("veyra://error/?kind=dns&code=-105", &out));
  EXPECT_FALSE(ParseErrorPageUrl("veyra://error/?kind=evil&code=-105&" + ok_url, &out));
  EXPECT_FALSE(ParseErrorPageUrl("veyra://error/?kind=dns&code=12x&" + ok_url, &out));
  EXPECT_FALSE(ParseErrorPageUrl("veyra://error/?kind=dns&code=-105&name=a%3Cb&" + ok_url, &out));
  EXPECT_FALSE(ParseErrorPageUrl("veyra://error/?kind=dns&code=-105&url=%ZZ", &out));
  EXPECT_FALSE(ParseErrorPageUrl("veyra://error/?kind=dns&code=-105&url=http%3A%2F%2Fa%2F%00", &out));
  EXPECT_FALSE(ParseErrorPageUrl("veyra://error/?kind=dns&code=-105&url=http%3A%2F%2Fa%2F%0A", &out));
  // Network kinds only carry http(s)/file URLs; crashed pages any non-veyra URL.
  EXPECT_FALSE(ParseErrorPageUrl("veyra://error/?kind=dns&code=-105&url=javascript%3Aalert(1)", &out));
  EXPECT_FALSE(ParseErrorPageUrl("veyra://error/?kind=dns&code=-105&url=data%3Atext%2Fhtml%2Cx", &out));
  EXPECT_TRUE(ParseErrorPageUrl("veyra://error/?kind=crashed&code=1&url=data%3Atext%2Fhtml%2Cx", &out));
  EXPECT_FALSE(ParseErrorPageUrl("veyra://error/?kind=crashed&code=1&url=veyra%3A%2F%2Fnewtab%2F", &out));
  // Duplicate keys are rejected (no ambiguity about which value is shown).
  EXPECT_FALSE(ParseErrorPageUrl("veyra://error/?kind=dns&kind=ssl&code=-105&" + ok_url, &out));
  EXPECT_FALSE(ParseErrorPageUrl("veyra://error/?kind=dns&code=-105&" + ok_url + "&" + ok_url, &out));
  // Display URL falls back to the URL itself.
  EXPECT_EQ(ErrorPageDisplayUrl("https://example.com/"), "https://example.com/");
  EXPECT_EQ(ErrorPageDisplayUrl("veyra://error/?kind=evil"), "veyra://error/?kind=evil");
}

TEST(ErrorPages, JsStringLiteral) {
  EXPECT_EQ(JsStringLiteral("veyra://error/?a=1&b=2"), "\"veyra://error/?a=1\\u0026b=2\"");
  EXPECT_EQ(JsStringLiteral("\"</script>\\'"), "\"\\\"\\u003C/script\\u003E\\\\\\u0027\"");
  EXPECT_EQ(JsStringLiteral("a\nb\x01"), "\"a\\nb\\u0001\"");
  EXPECT_EQ(JsStringLiteral("x\xE2\x80\xA8y"), "\"x\\u2028y\"");
}
