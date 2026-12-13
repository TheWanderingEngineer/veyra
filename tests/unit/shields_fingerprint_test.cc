// Covers: PRIV-018 (fingerprint protection): session keys, per-site seeds,
// the PRNG, canvas / audio / analyser noise, hardwareConcurrency and
// deviceMemory caps, WebGL renderer generalization and where the protection
// applies (app/features/shields/core/fingerprint.h).

#include "app/features/shields/core/fingerprint.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <set>
#include <string>
#include <vector>

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::fingerprint;

namespace {

SessionKey KeyOf(uint8_t start) {
  SessionKey k{};
  for (size_t i = 0; i < k.size(); ++i) k[i] = static_cast<uint8_t>(start + i);
  return k;
}

// A 300x150 "fingerprint" drawing: opaque background, a gradient, some
// transparent pixels.
std::vector<uint8_t> Drawing(size_t w = 300, size_t h = 150) {
  std::vector<uint8_t> px(w * h * 4);
  for (size_t y = 0; y < h; ++y) {
    for (size_t x = 0; x < w; ++x) {
      uint8_t* p = &px[(y * w + x) * 4];
      p[0] = static_cast<uint8_t>(x * 7 + y);
      p[1] = static_cast<uint8_t>(y * 3);
      p[2] = static_cast<uint8_t>((x ^ y) & 0xff);
      p[3] = x < 20 ? 0 : 255;
    }
  }
  return px;
}

size_t Differences(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
  size_t n = 0;
  for (size_t i = 0; i < a.size(); ++i) n += a[i] != b[i];
  return n;
}

}  // namespace

TEST(FingerprintKey, HexRoundTrip) {
  const SessionKey k = KeyOf(0xf0);
  const std::string hex = KeyToHex(k);
  EXPECT_EQ(hex.size(), 64u);
  EXPECT_EQ(hex.substr(0, 4), "f0f1");
  ASSERT_TRUE(KeyFromHex(hex));
  EXPECT_EQ(*KeyFromHex(hex), k);
  EXPECT_FALSE(KeyFromHex(""));
  EXPECT_FALSE(KeyFromHex(hex.substr(1)));
  EXPECT_FALSE(KeyFromHex(std::string(64, 'g')));
  EXPECT_FALSE(KeyFromHex(std::string(64, 'A')));  // lowercase only
}

TEST(FingerprintSeed, SipHashReferenceVectors) {
  // The SipHash paper's test key 00..0f.
  uint8_t key[16];
  for (int i = 0; i < 16; ++i) key[i] = static_cast<uint8_t>(i);
  uint8_t msg[64];
  for (int i = 0; i < 64; ++i) msg[i] = static_cast<uint8_t>(i);
  EXPECT_EQ(SipHash24(key, msg, 0), 0x726fdb47dd0e0e31ull);
  EXPECT_EQ(SipHash24(key, msg, 1), 0x74f839c593dc67fdull);
  EXPECT_EQ(SipHash24(key, msg, 15), 0xa129ca6149be45e5ull);  // the paper's example
}

TEST(FingerprintSeed, SiteAndSession) {
  const SessionKey a = KeyOf(1), b = KeyOf(2);
  EXPECT_EQ(SiteSeed(a, "example.com"), SiteSeed(a, "example.com"));
  EXPECT_NE(SiteSeed(a, "example.com"), SiteSeed(a, "example.org"));
  EXPECT_NE(SiteSeed(a, "example.com"), SiteSeed(b, "example.com"));
  EXPECT_NE(SiteSeed(a, ""), SiteSeed(a, "example.com"));
}

TEST(FingerprintSeed, SiteIsTheRegistrableDomain) {
  EXPECT_EQ(SiteForHost("www.example.com"), "example.com");
  EXPECT_EQ(SiteForHost("a.b.example.co.uk"), "example.co.uk");
  EXPECT_EQ(SiteForHost("Maps.Google.COM"), "google.com");
  EXPECT_EQ(SiteForHost("alice.github.io"), "alice.github.io");  // private section: separate sites
  EXPECT_EQ(SiteForHost("127.0.0.1"), "127.0.0.1");
  EXPECT_EQ(SiteForHost("localhost"), "localhost");
  EXPECT_EQ(SiteForHost("[::1]"), "[::1]");
  EXPECT_EQ(SiteForHost("example.com."), "example.com");
  EXPECT_EQ(SiteForHost(""), "");
  EXPECT_EQ(SiteForUrl("https://news.example.com:8443/path?q"), "example.com");
  EXPECT_EQ(SiteForUrl("http://127.0.0.1:5000/"), "127.0.0.1");
  EXPECT_EQ(SiteForUrl("about:blank"), "");
  // Same seed for every host of one site (cross-site iframes use the top site; a
  // subdomain of the top site is the same site).
  const SessionKey k = KeyOf(9);
  EXPECT_EQ(SiteSeed(k, SiteForUrl("https://a.example.com/")), SiteSeed(k, SiteForUrl("https://www.example.com/x")));
}

TEST(FingerprintPrng, DeterministicAndSpread) {
  Prng a(42), b(42), c(43);
  for (int i = 0; i < 100; ++i) {
    const uint64_t x = a.Next();
    EXPECT_EQ(x, b.Next());
    EXPECT_NE(x, c.Next());
  }
  Prng d(7);
  int buckets[10] = {};
  for (int i = 0; i < 10000; ++i) ++buckets[d.Below(10)];
  for (int n : buckets) {
    EXPECT_GT(n, 850);
    EXPECT_LT(n, 1150);
  }
  EXPECT_EQ(Prng(1).Below(0), 0u);
}

TEST(FingerprintCanvas, TinyDeterministicNoise) {
  const std::vector<uint8_t> original = Drawing();
  std::vector<uint8_t> a = original, b = original, c = original;
  const size_t changed = FarblePixels(a.data(), a.size(), 1234);
  EXPECT_EQ(changed, 8u + 45000u / 2048u);
  FarblePixels(b.data(), b.size(), 1234);
  EXPECT_EQ(a, b) << "same seed + same content = same readout";
  FarblePixels(c.data(), c.size(), 5678);
  EXPECT_NE(a, c) << "another site or session = another readout";
  // Invisible: only the lowest bit of a few color channels, never alpha, never a
  // transparent pixel.
  const size_t diffs = Differences(a, original);
  EXPECT_GT(diffs, 0u);
  EXPECT_LE(diffs, changed);
  for (size_t i = 0; i < a.size(); ++i) {
    if (a[i] == original[i]) continue;
    EXPECT_EQ(a[i] ^ original[i], 1);
    EXPECT_NE(i % 4, 3u) << "alpha changed";
    EXPECT_EQ(original[i - i % 4 + 3], 255) << "a non-opaque pixel changed";
  }
}

TEST(FingerprintCanvas, ContentDependent) {
  // Two drawings that differ in one pixel get different noise positions: the
  // mask learned from one canvas does not undo another.
  std::vector<uint8_t> a = Drawing(), b = Drawing();
  b[4 * 1000] ^= 0x80;
  const std::vector<uint8_t> a0 = a, b0 = b;
  FarblePixels(a.data(), a.size(), 99);
  FarblePixels(b.data(), b.size(), 99);
  size_t same_positions = 0, total = 0;
  for (size_t i = 0; i < a.size(); ++i) {
    const bool ca = a[i] != a0[i], cb = b[i] != b0[i];
    total += ca;
    same_positions += ca && cb;
  }
  EXPECT_LT(same_positions, total);
}

TEST(FingerprintCanvas, BlankStaysBlankAndEdgeCases) {
  std::vector<uint8_t> blank(64 * 64 * 4, 0);
  EXPECT_EQ(FarblePixels(blank.data(), blank.size(), 1), 0u);
  EXPECT_EQ(blank, std::vector<uint8_t>(64 * 64 * 4, 0));
  EXPECT_EQ(FarblePixels(nullptr, 100, 1), 0u);
  uint8_t three[3] = {1, 2, 3};
  EXPECT_EQ(FarblePixels(three, 3, 1), 0u);  // not even one pixel
  // Only semi-transparent pixels: still some noise (second pass).
  std::vector<uint8_t> soft(32 * 32 * 4, 0);
  for (size_t i = 0; i < soft.size(); i += 4) {
    soft[i] = 200;
    soft[i + 3] = 128;
  }
  EXPECT_GT(FarblePixels(soft.data(), soft.size(), 3), 0u);
  // A 1x1 opaque pixel: exactly one channel bit.
  uint8_t one[4] = {10, 20, 30, 255};
  EXPECT_EQ(FarblePixels(one, 4, 5), 1u);
  EXPECT_EQ(one[3], 255);
  EXPECT_EQ(std::abs(one[0] - 10) + std::abs(one[1] - 20) + std::abs(one[2] - 30), 1);
}

TEST(FingerprintAudio, InaudibleDeterministicNoise) {
  std::vector<float> original(5000);
  for (size_t i = 0; i < original.size(); ++i) {
    original[i] = i % 100 == 0 ? 0.0f : static_cast<float>(std::sin(i * 0.37) * 0.8);
  }
  original[17] = std::numeric_limits<float>::infinity();
  std::vector<float> a = original, b = original, c = original;
  const size_t changed = FarbleFloats(a.data(), a.size(), 77);
  FarbleFloats(b.data(), b.size(), 77);
  FarbleFloats(c.data(), c.size(), 78);
  EXPECT_EQ(a, b);
  EXPECT_NE(a, c);
  EXPECT_GT(changed, 4000u);
  double sum_a = 0, sum_o = 0;
  for (size_t i = 0; i < a.size(); ++i) {
    if (original[i] == 0.0f) EXPECT_EQ(a[i], 0.0f) << "silence stays silent";
    if (std::isinf(original[i])) {
      EXPECT_TRUE(std::isinf(a[i]));
      continue;
    }
    // At most 2^-20 relative (plus float rounding).
    EXPECT_LE(std::fabs(a[i] - original[i]), std::fabs(original[i]) * 1.2e-6 + 1e-12);
    sum_a += std::fabs(a[i]);
    sum_o += std::fabs(original[i]);
  }
  EXPECT_NE(sum_a, sum_o) << "the classic OfflineAudioContext sum changes";
  EXPECT_EQ(FarbleFloats(nullptr, 3, 1), 0u);
}

TEST(FingerprintAudio, AnalyserBytes) {
  std::vector<uint8_t> original(1024);
  for (size_t i = 0; i < original.size(); ++i) original[i] = static_cast<uint8_t>(i < 512 ? 0 : 128 + i % 50);
  std::vector<uint8_t> a = original, b = original;
  const size_t changed = FarbleBytes(a.data(), a.size(), 5);
  FarbleBytes(b.data(), b.size(), 5);
  EXPECT_EQ(a, b);
  EXPECT_EQ(changed, 1u + 1024u / 64u);
  for (size_t i = 0; i < a.size(); ++i) {
    if (original[i] == 0) EXPECT_EQ(a[i], 0);
    EXPECT_LE(std::abs(a[i] - original[i]), 1);
  }
  std::vector<uint8_t> zeros(100, 0);
  EXPECT_EQ(FarbleBytes(zeros.data(), zeros.size(), 5), 0u);
}

TEST(FingerprintNavigator, HardwareConcurrency) {
  std::set<int> seen;
  for (uint64_t s = 0; s < 200; ++s) {
    const int v = FarbledHardwareConcurrency(16, s);
    EXPECT_TRUE(v == 4 || v == 6 || v == 8) << v;
    seen.insert(v);
    EXPECT_EQ(FarbledHardwareConcurrency(16, s), v);  // deterministic
    const int six = FarbledHardwareConcurrency(6, s);
    EXPECT_TRUE(six == 4 || six == 6) << six;
    EXPECT_EQ(FarbledHardwareConcurrency(4, s), 4);
    EXPECT_EQ(FarbledHardwareConcurrency(3, s), 2);
    EXPECT_EQ(FarbledHardwareConcurrency(2, s), 2);
    EXPECT_EQ(FarbledHardwareConcurrency(1, s), 1);
  }
  EXPECT_EQ(seen.size(), 3u);
}

TEST(FingerprintNavigator, DeviceMemory) {
  std::set<double> seen;
  for (uint64_t s = 0; s < 200; ++s) {
    const double v = FarbledDeviceMemory(32, s);
    EXPECT_TRUE(v == 4 || v == 8) << v;
    seen.insert(v);
    EXPECT_EQ(FarbledDeviceMemory(8, s) <= 8, true);
    EXPECT_EQ(FarbledDeviceMemory(6, s), 4);
    EXPECT_EQ(FarbledDeviceMemory(2, s), 2);
    EXPECT_EQ(FarbledDeviceMemory(0.5, s), 0.5);
  }
  EXPECT_EQ(seen.size(), 2u);
  EXPECT_TRUE(std::isnan(FarbledDeviceMemory(std::nan(""), 1)));
}

TEST(FingerprintWebGl, RendererGeneralized) {
  EXPECT_EQ(GeneralizeWebGlRenderer(
                "ANGLE (NVIDIA, NVIDIA GeForce GTX 1080 Ti (0x00001B06) Direct3D11 vs_5_0 ps_5_0, D3D11)"),
            "ANGLE (NVIDIA, NVIDIA Graphics Direct3D11 vs_5_0 ps_5_0, D3D11)");
  EXPECT_EQ(GeneralizeWebGlRenderer("ANGLE (Intel, Intel(R) UHD Graphics 620 (0x00005917) Direct3D11 vs_5_0 ps_5_0, D3D11)"),
            "ANGLE (Intel, Intel Graphics Direct3D11 vs_5_0 ps_5_0, D3D11)");
  EXPECT_EQ(GeneralizeWebGlRenderer("ANGLE (AMD, AMD Radeon RX 580 Series Direct3D11 vs_5_0 ps_5_0, D3D11)"),
            "ANGLE (AMD, AMD Graphics Direct3D11 vs_5_0 ps_5_0, D3D11)");
  EXPECT_EQ(GeneralizeWebGlRenderer("ANGLE (Apple, ANGLE Metal Renderer: Apple M2, Unspecified Version)"),
            "ANGLE (Apple, ANGLE Metal Renderer: Apple GPU, Unspecified Version)");
  EXPECT_EQ(GeneralizeWebGlRenderer(
                "ANGLE (Intel Inc., ANGLE Metal Renderer: Intel(R) Iris(TM) Plus Graphics, Unspecified Version)"),
            "ANGLE (Intel Inc., ANGLE Metal Renderer: Intel Graphics, Unspecified Version)");
  EXPECT_EQ(GeneralizeWebGlRenderer("ANGLE (Intel, Mesa Intel(R) UHD Graphics 620 (KBL GT2), OpenGL 4.6 (Core Profile) Mesa 23.0.4)"),
            "ANGLE (Intel, Intel Graphics, OpenGL)");
  const std::string swift = "ANGLE (Google, Vulkan 1.3.0 (SwiftShader Device (Subzero) (0x0000C0DE)), SwiftShader driver)";
  EXPECT_EQ(GeneralizeWebGlRenderer(swift), swift);
  EXPECT_EQ(GeneralizeWebGlRenderer("Mali-G78"), "ANGLE (Unknown, Generic Renderer, Unknown)");
  EXPECT_EQ(GeneralizeWebGlRenderer("ANGLE (x)"), "ANGLE (Unknown, Generic Renderer, Unknown)");
  EXPECT_EQ(GeneralizeWebGlRenderer(""), "ANGLE (Unknown, Generic Renderer, Unknown)");
  EXPECT_EQ(GeneralizeWebGlRenderer("ANGLE (<script>, x, y)"), "ANGLE (Unknown, Unknown Graphics, y)");
}

TEST(FingerprintWebGl, VendorGeneralized) {
  EXPECT_EQ(GeneralizeWebGlVendor("Google Inc. (NVIDIA)"), "Google Inc. (NVIDIA)");
  EXPECT_EQ(GeneralizeWebGlVendor("Google Inc. (Apple)"), "Google Inc. (Apple)");
  EXPECT_EQ(GeneralizeWebGlVendor("Google Inc. (NVIDIA Corporation 0x1B06 <x>)"), "Google Inc.");
  EXPECT_EQ(GeneralizeWebGlVendor("NVIDIA Corporation"), "Google Inc.");
}

TEST(FingerprintPolicy, WhereProtectionApplies) {
  veyra::shields::SiteSettings sites;
  sites.allow.insert("broken.example");  // Shields off for the site
  std::set<std::string, std::less<>> exceptions = {"maps.example", "art.test"};
  EXPECT_TRUE(ProtectionApplies(true, sites, exceptions, "news.example"));
  EXPECT_TRUE(ProtectionApplies(true, sites, exceptions, ""));
  EXPECT_FALSE(ProtectionApplies(false, sites, exceptions, "news.example"));
  EXPECT_FALSE(ProtectionApplies(true, sites, exceptions, "broken.example"));
  EXPECT_FALSE(ProtectionApplies(true, sites, exceptions, "maps.example"));
  EXPECT_FALSE(ProtectionApplies(true, sites, exceptions, "draw.art.test"));  // parent covers subdomains
  EXPECT_TRUE(ProtectionApplies(true, sites, exceptions, "art.test.evil"));
}

TEST(FingerprintPerf, MegapixelReadout) {
  // The cost the renderer adds to getImageData on a 1000x1000 canvas.
  std::vector<uint8_t> px = Drawing(1000, 1000);
  const auto start = std::chrono::steady_clock::now();
  constexpr int kRuns = 20;
  for (int i = 0; i < kRuns; ++i) FarblePixels(px.data(), px.size(), static_cast<uint64_t>(i));
  const double ms =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / kRuns;
  std::printf("[ perf ] FarblePixels 1000x1000: %.3f ms\n", ms);
  EXPECT_LT(ms, 50.0);
  // The first registrable-domain lookup builds the Public Suffix table (once per
  // renderer process).
  const auto psl = std::chrono::steady_clock::now();
  (void)SiteForHost("first.lookup.example.co.uk");
  std::printf("[ perf ] first SiteForHost: %.3f ms\n",
              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - psl).count());
}
