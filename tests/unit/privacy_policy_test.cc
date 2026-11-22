// Covers: PRIV-010, PRIV-014, PRIV-015, SEC-024, PERM-003 (privacy feature: pref value mapping,
// referrer capping, external-protocol policy, permission names)

#include "app/features/privacy/core/privacy_policy.h"

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::privacy;

TEST(PrivacyPolicy, CookieControlsMode) {
  EXPECT_EQ(CookieControlsModeFor(true), 1);   // Block third-party cookies.
  EXPECT_EQ(CookieControlsModeFor(false), 2);  // Off still blocks them in private windows.
}

TEST(PrivacyPolicy, WebRtcMapping) {
  EXPECT_EQ(ChromiumWebRtcPolicy("default"), "default");
  EXPECT_EQ(ChromiumWebRtcPolicy("public-only"), "default_public_interface_only");
  EXPECT_EQ(ChromiumWebRtcPolicy("proxy-only"), "disable_non_proxied_udp");
  EXPECT_EQ(ChromiumWebRtcPolicy("bogus"), "default_public_interface_only");
  EXPECT_EQ(ChromiumWebRtcPolicy(kDefaultWebRtcPolicy), "default_public_interface_only");
  EXPECT_EQ(WebRtcPolicyNames().size(), 3u);
}

TEST(PrivacyPolicy, OriginOf) {
  EXPECT_EQ(OriginOf("https://Example.com:443/a?b#c"), "https://example.com");
  EXPECT_EQ(OriginOf("http://example.com:8080/"), "http://example.com:8080");
  EXPECT_EQ(OriginOf("http://user:pw@example.com/x"), "http://example.com");
  EXPECT_EQ(OriginOf("wss://example.com:443/s"), "wss://example.com");
  EXPECT_EQ(OriginOf("http://[::1]:80/"), "http://[::1]");
  EXPECT_EQ(OriginOf("data:text/html,x"), "");
  EXPECT_EQ(OriginOf("veyra://settings/"), "");
}

TEST(PrivacyPolicy, ReferrerTrimCrossOrigin) {
  const auto d = CapReferrer(ReferrerMode::kTrim, "https://a.example/page?secret=1",
                             RefPolicy::kUnsafeUrl, "https://b.example/img.png");
  EXPECT_TRUE(d.change);
  EXPECT_EQ(d.referrer, "https://a.example/");
  EXPECT_EQ(d.policy, RefPolicy::kStrictOriginWhenCrossOrigin);
}

TEST(PrivacyPolicy, ReferrerTrimKeepsSameOrigin) {
  const auto d = CapReferrer(ReferrerMode::kTrim, "https://a.example/page?x=1",
                             RefPolicy::kStrictOriginWhenCrossOrigin, "https://a.example/api");
  EXPECT_FALSE(d.change);
  EXPECT_EQ(d.referrer, "https://a.example/page?x=1");
  // A lax page policy is tightened even when the first hop is same-origin
  // (a cross-origin redirect must not get the full URL).
  const auto lax = CapReferrer(ReferrerMode::kTrim, "https://a.example/page", RefPolicy::kUnsafeUrl,
                               "https://a.example/redirector");
  EXPECT_TRUE(lax.change);
  EXPECT_EQ(lax.referrer, "https://a.example/page");
  EXPECT_EQ(lax.policy, RefPolicy::kStrictOriginWhenCrossOrigin);
}

TEST(PrivacyPolicy, ReferrerTrimDowngradeAndOrigin) {
  const auto down = CapReferrer(ReferrerMode::kTrim, "https://a.example/p", RefPolicy::kUnsafeUrl,
                                "http://b.example/");
  EXPECT_TRUE(down.change);
  EXPECT_EQ(down.referrer, "");
  // Already the origin (Chromium's default for cross-origin): nothing to do.
  const auto already = CapReferrer(ReferrerMode::kTrim, "https://a.example/",
                                   RefPolicy::kStrictOriginWhenCrossOrigin, "https://b.example/");
  EXPECT_FALSE(already.change);
  // Ports make origins different.
  const auto port = CapReferrer(ReferrerMode::kTrim, "http://127.0.0.1:8080/x?y",
                                RefPolicy::kStrictOriginWhenCrossOrigin, "http://127.0.0.1:9090/");
  EXPECT_EQ(port.referrer, "http://127.0.0.1:8080/");
  // "origin" becomes "strict-origin" (no referrer on downgrades).
  const auto origin = CapReferrer(ReferrerMode::kTrim, "https://a.example/", RefPolicy::kOrigin,
                                  "https://a.example/x");
  EXPECT_EQ(origin.policy, RefPolicy::kStrictOrigin);
}

TEST(PrivacyPolicy, ReferrerStrict) {
  const auto cross = CapReferrer(ReferrerMode::kStrict, "https://a.example/p",
                                 RefPolicy::kStrictOriginWhenCrossOrigin, "https://b.example/");
  EXPECT_TRUE(cross.change);
  EXPECT_EQ(cross.referrer, "");
  EXPECT_EQ(cross.policy, RefPolicy::kSameOrigin);
  const auto same = CapReferrer(ReferrerMode::kStrict, "https://a.example/p",
                                RefPolicy::kStrictOriginWhenCrossOrigin, "https://a.example/q");
  EXPECT_EQ(same.referrer, "https://a.example/p");
  EXPECT_EQ(same.policy, RefPolicy::kSameOrigin);
  const auto none = CapReferrer(ReferrerMode::kStrict, "https://a.example/p", RefPolicy::kNoReferrer,
                                "https://a.example/q");
  EXPECT_EQ(none.policy, RefPolicy::kNoReferrer);
}

TEST(PrivacyPolicy, ReferrerChromiumAndNonWeb) {
  EXPECT_FALSE(CapReferrer(ReferrerMode::kChromium, "https://a.example/p", RefPolicy::kUnsafeUrl,
                           "https://b.example/")
                   .change);
  EXPECT_FALSE(CapReferrer(ReferrerMode::kTrim, "", RefPolicy::kUnsafeUrl, "https://b.example/").change);
  EXPECT_FALSE(
      CapReferrer(ReferrerMode::kTrim, "veyra://newtab/", RefPolicy::kUnsafeUrl, "https://b.example/")
          .change);
  EXPECT_EQ(ParseReferrerMode("chromium"), ReferrerMode::kChromium);
  EXPECT_EQ(ParseReferrerMode("strict"), ReferrerMode::kStrict);
  EXPECT_EQ(ParseReferrerMode("x"), ReferrerMode::kTrim);
  EXPECT_EQ(ParseReferrerMode(kDefaultReferrerPolicy), ReferrerMode::kTrim);
}

TEST(PrivacyPolicy, ExternalProtocols) {
  EXPECT_EQ(SchemeOf("MailTo:x@example.com"), "mailto");
  EXPECT_EQ(SchemeOf("zoommtg://zoom.us/join"), "zoommtg");
  EXPECT_EQ(SchemeOf("1abc:x"), "");
  EXPECT_EQ(SchemeOf("no-colon"), "");
  EXPECT_EQ(ClassifyExternalProtocol("mailto:x@example.com"), ProtocolAction::kVeyraPrompt);
  EXPECT_EQ(ClassifyExternalProtocol("news:comp.lang"), ProtocolAction::kVeyraPrompt);
  EXPECT_EQ(ClassifyExternalProtocol("zoommtg://zoom.us/join?x"), ProtocolAction::kChromiumPrompt);
  EXPECT_EQ(ClassifyExternalProtocol("vscode://file/x"), ProtocolAction::kChromiumPrompt);
  EXPECT_EQ(ClassifyExternalProtocol("ms-settings:privacy"), ProtocolAction::kChromiumPrompt);
  for (const char* blocked : {"search-ms:query=x", "ms-msdt:/id", "file:///C:/x", "javascript:1",
                              "C:\\Windows\\x.exe", "vbscript:x", "ms-officecmd:x", "veyra://settings/",
                              "shell:startup", "", ":x", "ms-appinstaller:?source=x"}) {
    EXPECT_EQ(ClassifyExternalProtocol(blocked), ProtocolAction::kBlock) << blocked;
  }
}

TEST(PrivacyPolicy, LaunchableUrls) {
  EXPECT_TRUE(IsLaunchableUrl("mailto:someone@example.com?subject=Hi%20there"));
  EXPECT_FALSE(IsLaunchableUrl("mailto:a@b.c\" --evil"));
  EXPECT_FALSE(IsLaunchableUrl("mailto:a@b.c x"));
  EXPECT_FALSE(IsLaunchableUrl("mailto:a@b.c\n"));
  EXPECT_FALSE(IsLaunchableUrl("zoommtg://x"));  // Chromium's prompt, not Veyra's.
  EXPECT_FALSE(IsLaunchableUrl("mailto:" + std::string(3000, 'a')));
}

TEST(PrivacyPolicy, Permissions) {
  const PermissionSpec* camera = FindPermission("camera");
  ASSERT_TRUE(camera);
  EXPECT_TRUE(IsValidPermissionValue(*camera, "ask"));
  EXPECT_TRUE(IsValidPermissionValue(*camera, "default"));
  EXPECT_FALSE(IsValidPermissionValue(*camera, "session"));
  const PermissionSpec* popups = FindPermission("popups");
  ASSERT_TRUE(popups);
  EXPECT_FALSE(IsValidPermissionValue(*popups, "ask"));
  EXPECT_TRUE(IsValidPermissionValue(*popups, "allow"));
  EXPECT_FALSE(FindPermission("cookies"));  // Cookies have their own rules.
  EXPECT_FALSE(FindPermission(""));
}
