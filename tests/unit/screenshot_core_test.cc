// Covers: PG-007 (screenshot file names, region maths, full-page plan)

#include "app/features/screenshot/core/screenshot_core.h"

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::screenshot;

TEST(ScreenshotCore, FileNames) {
  const LocalTime t{2026, 12, 16, 10, 42, 7};
  EXPECT_EQ(FileName(t, "example.com", "png"), "Screenshot 2026-12-16 at 10.42 \xE2\x80\x93 example.com.png");
  EXPECT_EQ(FileName(t, "", "jpg"), "Screenshot 2026-12-16 at 10.42.jpg");
  EXPECT_EQ(FileName({2027, 1, 2, 3, 4, 5}, "a.test", "jpeg"), "Screenshot 2027-01-02 at 03.04 \xE2\x80\x93 a.test.jpg");
  EXPECT_EQ(FileName(t, "x", "exe"), "Screenshot 2026-12-16 at 10.42 \xE2\x80\x93 x.png");  // Only png / jpg.
  // A very long site keeps the name under the limit.
  const std::string longName = FileName(t, std::string(200, 'a') + ".test", "png");
  EXPECT_LE(longName.size(), 120u);
  EXPECT_EQ(longName.substr(longName.size() - 4), ".png");
}

TEST(ScreenshotCore, SiteForFileName) {
  EXPECT_EQ(SiteForFileName("https://www.Example.com/path?q=1"), "example.com");
  EXPECT_EQ(SiteForFileName("http://user:pw@host.test:8080/x"), "host.test");
  EXPECT_EQ(SiteForFileName("https://xn--mgbh0fb.xn--kgbechtv/"), "xn--mgbh0fb.xn--kgbechtv");
  EXPECT_EQ(SiteForFileName("https://www./"), "www.");
  EXPECT_EQ(SiteForFileName("veyra://settings/"), "");
  EXPECT_EQ(SiteForFileName("file:///C:/x.html"), "");
  EXPECT_EQ(SiteForFileName("data:text/html,hi"), "");
  EXPECT_EQ(SiteForFileName("https://[::1]:8080/"), "");
  EXPECT_EQ(SiteForFileName("https://a\"b.test/"), "");
}

TEST(ScreenshotCore, SafeFileName) {
  EXPECT_EQ(SafeFileName("a/b\\c:d*e?f\"g<h>i|j"), "a_b_c_d_e_f_g_h_i_j");
  EXPECT_EQ(SafeFileName("  ..name.. "), "name");
  EXPECT_EQ(SafeFileName(""), "Screenshot");
  EXPECT_EQ(SafeFileName("..."), "Screenshot");
  EXPECT_EQ(SafeFileName("tab\there"), "tab_here");
  // Arabic and emoji kept; invalid UTF-8 replaced; a cut never splits a sequence.
  EXPECT_EQ(SafeFileName("\xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8\xD8\xA7 \xF0\x9F\x98\x80"),
            "\xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8\xD8\xA7 \xF0\x9F\x98\x80");
  EXPECT_EQ(SafeFileName("a\xFF" "b"), "a_b");
  EXPECT_EQ(SafeFileName("ab\xD9\x85", 3), "ab");
}

TEST(ScreenshotCore, RegionMaths) {
  const Rect r = FromPoints(300, 200, 100, 50);
  EXPECT_DOUBLE_EQ(r.x, 100);
  EXPECT_DOUBLE_EQ(r.y, 50);
  EXPECT_DOUBLE_EQ(r.width, 200);
  EXPECT_DOUBLE_EQ(r.height, 150);
  // 1:1.
  PixelRect p = ToImagePixels(r, 800, 600, 800, 600);
  EXPECT_EQ(p.x, 100);
  EXPECT_EQ(p.y, 50);
  EXPECT_EQ(p.width, 200);
  EXPECT_EQ(p.height, 150);
  EXPECT_EQ(SizeLabel(p), "200 \xC3\x97 150");
  // HiDPI 2x and 1.5x: picture pixels.
  p = ToImagePixels(r, 800, 600, 1600, 1200);
  EXPECT_EQ(p.x, 200);
  EXPECT_EQ(p.width, 400);
  p = ToImagePixels({10.5, 10.5, 1, 1}, 800, 600, 1200, 900);  // 15.75 .. 17.25 -> 15 .. 18
  EXPECT_EQ(p.x, 15);
  EXPECT_EQ(p.width, 3);
  // Clipped to the picture; outside or empty gives nothing.
  p = ToImagePixels({-50, -50, 100, 100}, 800, 600, 800, 600);
  EXPECT_EQ(p.x, 0);
  EXPECT_EQ(p.width, 50);
  EXPECT_TRUE(ToImagePixels({900, 10, 50, 50}, 800, 600, 800, 600).empty());
  EXPECT_TRUE(ToImagePixels({10, 10, 0, 50}, 800, 600, 800, 600).empty());
  EXPECT_TRUE(ToImagePixels({10, 10, 5, 5}, 0, 600, 800, 600).empty());
}

TEST(ScreenshotCore, PageZoom) {
  const Rect o = PageToOverlay({10, 20, 100, 50}, 1.25);
  EXPECT_DOUBLE_EQ(o.x, 12.5);
  EXPECT_DOUBLE_EQ(o.width, 125);
  double x = 0, y = 0;
  OverlayToPage(125, 250, 1.25, &x, &y);
  EXPECT_DOUBLE_EQ(x, 100);
  EXPECT_DOUBLE_EQ(y, 200);
  OverlayToPage(10, 10, 0, &x, &y);  // A bad zoom counts as 1.
  EXPECT_DOUBLE_EQ(x, 10);
}

TEST(ScreenshotCore, FullPagePlan) {
  FullPagePlan p = PlanFullPage(1280, 5000, 1);
  ASSERT_TRUE(p.ok);
  EXPECT_FALSE(p.truncated);
  EXPECT_EQ(p.image_width, 1280);
  EXPECT_EQ(p.image_height, 5000);
  p = PlanFullPage(1280, 5000, 2);
  EXPECT_EQ(p.image_height, 10000);
  // Longer than the limit: the top kMaxSidePx picture pixels.
  p = PlanFullPage(1280, 50000, 2);
  EXPECT_TRUE(p.truncated);
  EXPECT_LE(p.image_height, kMaxSidePx);
  EXPECT_EQ(p.clip_height, kMaxSidePx / 2);
  // A very wide page: the area limit applies.
  p = PlanFullPage(16000, 16000, 1);
  EXPECT_TRUE(p.ok);
  EXPECT_LE(static_cast<int64_t>(p.image_width) * p.image_height, kMaxAreaPx);
  EXPECT_FALSE(PlanFullPage(0, 100, 1).ok);
  EXPECT_FALSE(PlanFullPage(100, 100, 0).ok);
}

TEST(ScreenshotCore, PngSize) {
  const unsigned char png[] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n', 0, 0, 0, 13, 'I', 'H', 'D', 'R',
                               0, 0, 0x0A, 0x00, 0, 0, 0x05, 0xA0, 8, 6, 0, 0, 0};
  int w = 0, h = 0;
  ASSERT_TRUE(PngSize(png, sizeof png, &w, &h));
  EXPECT_EQ(w, 2560);
  EXPECT_EQ(h, 1440);
  EXPECT_FALSE(PngSize(png, 20, &w, &h));
  unsigned char jpeg[24] = {0xFF, 0xD8, 0xFF};
  EXPECT_FALSE(PngSize(jpeg, sizeof jpeg, &w, &h));
}
