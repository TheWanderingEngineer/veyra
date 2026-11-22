// Covers: UPD-002 (signed manifests; unsigned, tampered or foreign-key
// manifests rejected), UPD-006 (channels), UPD-007 (release notes, CEF and
// Chromium version in the manifest), UPD-008 (version format and ordering),
// UPD-005 (feed URL rules).

#include "app/services/update/json.h"
#include "app/services/update/manifest.h"
#include "app/services/update/package.h"
#include "app/services/update/version.h"

#include <string>

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::update;

namespace {

SecretSeed TestSeed(uint8_t fill) {
  SecretSeed s;
  s.fill(fill);
  return s;
}

Manifest SampleManifest() {
  Manifest m;
  m.platform = std::string(kPlatformWindowsX64);
  m.channel = Channel::kStable;
  m.version = *ParseVersion("0.2.0");
  m.cef = "158.0.3+g8c29be2+chromium-158.0.8127.18";
  m.chromium = "158.0.8127.18";
  m.published = "2026-11-22T10:00:00Z";
  m.critical = true;
  m.notes = "Fixes \"quotes\", tabs\tand\nnew lines. Ünïcödé.";
  m.package.file = "veyra-0.2.0-windows-x64.zip";
  m.package.size = 123456789;
  m.package.sha256 = std::string(64, 'a');
  m.package.signature = SignPackage(TestSeed(1), m.platform, "0.2.0", m.package.size,
                                    m.package.sha256);
  return m;
}

std::vector<PublicKey> Keys(uint8_t fill = 1) { return {Ed25519PublicKey(TestSeed(fill))}; }

std::string Signed(const Manifest& m, uint8_t fill = 1) {
  return SignManifestJson(ManifestToJson(m), TestSeed(fill));
}

std::string SignedJson(const std::string& json) { return SignManifestJson(json, TestSeed(1)); }

}  // namespace

TEST(UpdateVersion, ParseAndCompare) {
  EXPECT_EQ(ParseVersion("0.1.0")->ToString(), "0.1.0");
  EXPECT_EQ(ParseVersion("10.20.99999")->patch, 99999u);
  for (const char* bad : {"", "1", "1.2", "1.2.3.4", "v1.2.3", "1.2.3-beta", "01.2.3", "1.02.3",
                          "1..3", ".1.2", "1.2.", " 1.2.3", "1.2.3 ", "1.2.100000", "-1.2.3",
                          "1.2.3\n", "1.2.a", "1/2/3", "..\\.."}) {
    EXPECT_FALSE(ParseVersion(bad).has_value()) << bad;
  }
  EXPECT_LT(*ParseVersion("0.9.9"), *ParseVersion("0.10.0"));
  EXPECT_LT(*ParseVersion("1.2.3"), *ParseVersion("1.2.10"));
  EXPECT_LT(*ParseVersion("1.9.0"), *ParseVersion("2.0.0"));
  EXPECT_EQ(*ParseVersion("1.2.3"), *ParseVersion("1.2.3"));
}

TEST(UpdateManifest, RoundTripVerifies) {
  const Manifest m = SampleManifest();
  const ManifestResult r = VerifyManifest(Signed(m), Keys(), kPlatformWindowsX64, Channel::kStable);
  ASSERT_TRUE(r.manifest.has_value()) << r.error;
  EXPECT_EQ(r.manifest->version.ToString(), "0.2.0");
  EXPECT_EQ(r.manifest->notes, m.notes);
  EXPECT_EQ(r.manifest->cef, m.cef);
  EXPECT_EQ(r.manifest->chromium, m.chromium);
  EXPECT_TRUE(r.manifest->critical);
  EXPECT_EQ(r.manifest->package.size, m.package.size);
  EXPECT_EQ(r.manifest->package.file, m.package.file);
  EXPECT_TRUE(VerifyPackageSignature(Keys(), kPlatformWindowsX64, "0.2.0", m.package.size,
                                     m.package.sha256, r.manifest->package.signature));
}

TEST(UpdateManifest, RejectsUnsignedTamperedAndForeign) {
  const Manifest m = SampleManifest();
  const std::string good = Signed(m);
  const std::string json = ManifestToJson(m);
  auto verify = [](const std::string& text, std::vector<PublicKey> keys = Keys()) {
    return VerifyManifest(text, keys, kPlatformWindowsX64, Channel::kStable);
  };
  // Plain JSON without a signature line.
  EXPECT_FALSE(verify(json).manifest);
  EXPECT_EQ(verify(json).error, "manifest is not signed");
  // One byte of the signed content changed (version bump without re-signing).
  std::string tampered = good;
  const size_t pos = tampered.find("0.2.0");
  ASSERT_NE(pos, std::string::npos);
  tampered.replace(pos, 5, "9.2.0");
  EXPECT_EQ(verify(tampered).error, "manifest signature is invalid");
  // Trailing bytes appended after signing.
  EXPECT_FALSE(verify(good + " ").manifest);
  // Signed with a key this build does not trust.
  EXPECT_FALSE(verify(Signed(m, 2)).manifest);
  EXPECT_NE(verify(Signed(m, 2)).error.find("unknown key"), std::string::npos);
  // No trusted key at all (placeholder build): fail closed.
  EXPECT_EQ(verify(good, {}).error, "no update signing key in this build");
  // Signature of the right key but a different domain (a package statement).
  const Signature pkg_sig = Ed25519Sign(TestSeed(1), json);
  const std::string no_domain = std::string(kManifestHeader) + " " +
                                KeyId(Keys()[0]) + " " +
                                Base64Encode(pkg_sig.data(), pkg_sig.size()) + "\n" + json;
  EXPECT_FALSE(verify(no_domain).manifest);
  // Malformed envelopes.
  for (const std::string& bad :
       {std::string(""), std::string("\n"), std::string("veyra-signed-manifest-v1\n{}"),
        std::string("veyra-signed-manifest-v1 0011223344556677\n{}"),
        std::string("veyra-signed-manifest-v1 00112233 AAAA\n{}"),
        std::string("veyra-signed-manifest-v2 ") + good.substr(25),
        good.substr(0, good.find('\n')) + "\r\n" + good.substr(good.find('\n') + 1)}) {
    EXPECT_FALSE(verify(bad).manifest) << bad;
  }
  // Oversized input is refused before any work.
  EXPECT_EQ(verify(good + std::string(kMaxManifestBytes, ' ')).error, "manifest too large");
}

TEST(UpdateManifest, ChecksPlatformAndChannel) {
  Manifest m = SampleManifest();
  EXPECT_FALSE(VerifyManifest(Signed(m), Keys(), kPlatformWindowsX64, Channel::kDev).manifest);
  EXPECT_FALSE(VerifyManifest(Signed(m), Keys(), kPlatformMacArm64, Channel::kStable).manifest);
  m.channel = Channel::kDev;
  EXPECT_TRUE(VerifyManifest(Signed(m), Keys(), kPlatformWindowsX64, Channel::kDev).manifest);
}

TEST(UpdateManifest, ValidatesEverySignedField) {
  // Each document is correctly signed; the content itself is invalid.
  const std::string base = ManifestToJson(SampleManifest());
  auto with = [&](const std::string& from, const std::string& to) {
    std::string j = base;
    const size_t p = j.find(from);
    EXPECT_NE(p, std::string::npos) << from;
    j.replace(p, from.size(), to);
    return VerifyManifest(SignedJson(j), Keys(), kPlatformWindowsX64, Channel::kStable);
  };
  EXPECT_FALSE(with("\"format\": 1", "\"format\": 2").manifest);
  EXPECT_FALSE(with("\"format\": 1", "\"format\": \"1\"").manifest);
  EXPECT_FALSE(with("\"product\": \"veyra\"", "\"product\": \"other\"").manifest);
  EXPECT_FALSE(with("\"version\": \"0.2.0\"", "\"version\": \"0.2\"").manifest);
  EXPECT_FALSE(with("\"version\": \"0.2.0\"", "\"version\": 2").manifest);
  EXPECT_FALSE(with("\"critical\": true", "\"critical\": 1").manifest);
  EXPECT_FALSE(with("veyra-0.2.0-windows-x64.zip", "../../evil.zip").manifest);
  EXPECT_FALSE(with("veyra-0.2.0-windows-x64.zip", "evil.exe").manifest);
  EXPECT_FALSE(with("veyra-0.2.0-windows-x64.zip", "C:\\\\x.zip").manifest);
  EXPECT_FALSE(with("veyra-0.2.0-windows-x64.zip", "http://evil/x.zip").manifest);
  EXPECT_FALSE(with("\"size\": 123456789", "\"size\": -1").manifest);
  EXPECT_FALSE(with("\"size\": 123456789", "\"size\": 0").manifest);
  EXPECT_FALSE(with("\"size\": 123456789", "\"size\": 1.5").manifest);
  EXPECT_FALSE(with("\"size\": 123456789", "\"size\": 99999999999999999999").manifest);
  EXPECT_FALSE(with("\"size\": 123456789", "\"size\": 3000000000").manifest);
  EXPECT_FALSE(with(std::string(64, 'a'), std::string(64, 'A')).manifest);
  EXPECT_FALSE(with(std::string(64, 'a'), std::string(63, 'a')).manifest);
  EXPECT_FALSE(with("\"cef\": \"", "\"cef\": \"\\u0001").manifest);
  EXPECT_FALSE(with("\"notes\": \"", "\"notes\": \"" + std::string(kMaxNotesBytes, 'x')).manifest);
  // Duplicate member (could make two parsers disagree).
  EXPECT_FALSE(with("\"critical\": true", "\"critical\": true, \"critical\": false").manifest);
  // Unknown extra members are fine (forward compatible).
  EXPECT_TRUE(with("\"critical\": true", "\"critical\": true, \"x\": [1, {\"y\": null}]").manifest);
}

TEST(UpdateJson, StrictParser) {
  EXPECT_TRUE(json::Parse("{\"a\": [1, -2.5e3, true, false, null, \"\\u00e9\\ud83d\\ude00\"]}"));
  for (const char* bad : {"", "{", "}", "[1,]", "{\"a\":1,}", "{'a':1}", "{\"a\" 1}", "01", "1.",
                          ".5", "-", "+1", "1e", "NaN", "Infinity", "tru", "nul", "\"abc",
                          "\"\\x\"", "\"\\ud800\"", "\"\\udc00\"", "\"\\u0000\"", "\"a\nb\"",
                          "{} {}", "[1] x", "\"\xff\"", "\"\xc0\xaf\"", "\"\xed\xa0\x80\"",
                          "1e999"}) {
    EXPECT_FALSE(json::Parse(bad)) << bad;
  }
  // Depth limit.
  std::string deep;
  for (size_t i = 0; i <= json::kMaxDepth + 1; ++i) deep += "[";
  for (size_t i = 0; i <= json::kMaxDepth + 1; ++i) deep += "]";
  EXPECT_FALSE(json::Parse(deep));
  const auto v = json::Parse("{\"n\": 9007199254740993, \"f\": 1.25}");
  ASSERT_TRUE(v);
  EXPECT_EQ(*v->Find("n")->integer, 9007199254740993LL);
  EXPECT_FALSE(v->Find("f")->integer.has_value());
  EXPECT_EQ(json::Quote("a\"\\\n\x01"), "\"a\\\"\\\\\\n\\u0001\"");
}

TEST(UpdateManifest, FeedUrls) {
  EXPECT_TRUE(IsValidFeedUrl(""));
  EXPECT_TRUE(IsValidFeedUrl("http://127.0.0.1:8080/feed/"));
  EXPECT_TRUE(IsValidFeedUrl("https://veyra-mini.tail1234.ts.net/veyra"));
  EXPECT_TRUE(IsValidFeedUrl("http://[fd7a:115c:a1e0::1]:8080/"));
  for (const char* bad : {"ftp://x/", "file:///C:/feed", "http://", "http:///x", "http://u:p@host/",
                          "http://host/?q=1", "http://host/#f", "http://host:/", "http://host:99999999/",
                          "http://ho st/", "javascript:alert(1)", "HTTP//host", "http://host\\x",
                          "veyra://settings"}) {
    EXPECT_FALSE(IsValidFeedUrl(bad)) << bad;
  }
  EXPECT_FALSE(IsValidFeedUrl("http://h/" + std::string(600, 'a')));
  EXPECT_EQ(ManifestUrl("http://h:1/feed/", kPlatformWindowsX64, Channel::kDev),
            "http://h:1/feed/windows-x64/dev.json");
  EXPECT_EQ(ManifestUrl("http://h:1", kPlatformWindowsX64, Channel::kStable),
            "http://h:1/windows-x64/stable.json");
  EXPECT_EQ(PackageUrl("http://h:1/feed/windows-x64/dev.json", "veyra-1.0.0.zip"),
            "http://h:1/feed/windows-x64/veyra-1.0.0.zip");
}
