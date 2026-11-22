// Covers: TB-004 (bookmarks bar overflow, labels, favicons, glyphs), BMK-002

#include "app/core/bookmarks_bar.h"

#include "tests/gtest/include/gtest/gtest.h"

using veyra::bookmarks_bar::CountNodes;
using veyra::bookmarks_bar::DrawGlyph;
using veyra::bookmarks_bar::FitCount;
using veyra::bookmarks_bar::Glyph;
using veyra::bookmarks_bar::HostOf;
using veyra::bookmarks_bar::Item;
using veyra::bookmarks_bar::Label;
using veyra::bookmarks_bar::PngFromDataUrl;
using veyra::bookmarks_bar::PngWidth;

namespace {

Item Bookmark(const std::string& title, const std::string& url) {
  Item i;
  i.id = 1;
  i.title = title;
  i.url = url;
  return i;
}

}  // namespace

TEST(BookmarksBar, FitCountAllFit) {
  // 3 x 100 + 2 x 2 spacing = 304.
  EXPECT_EQ(FitCount({100, 100, 100}, 304, 2, 26), 3u);
  EXPECT_EQ(FitCount({}, 0, 2, 26), 0u);
}

TEST(BookmarksBar, FitCountKeepsRoomForChevron) {
  // Two items fit in 250 (202), but the third does not: the chevron needs
  // 2 + 26 more, which still fits after two items (230 <= 250).
  EXPECT_EQ(FitCount({100, 100, 100}, 250, 2, 26), 2u);
  // 210: two items (202) + chevron (28) = 230 > 210, so only one item.
  EXPECT_EQ(FitCount({100, 100, 100}, 210, 2, 26), 1u);
  // Too narrow for anything but the chevron.
  EXPECT_EQ(FitCount({100, 100}, 60, 2, 26), 0u);
  EXPECT_EQ(FitCount({100}, 0, 2, 26), 0u);
}

TEST(BookmarksBar, FitCountNegativeWidthsCountAsZero) {
  EXPECT_EQ(FitCount({-5, 10}, 12, 2, 26), 2u);
}

TEST(BookmarksBar, HostOf) {
  EXPECT_EQ(HostOf("https://www.Example.com/path?q=1"), "example.com");
  EXPECT_EQ(HostOf("http://user:pw@host.test:8080/x"), "host.test");
  EXPECT_EQ(HostOf("http://[::1]:8000/"), "[::1]");
  EXPECT_EQ(HostOf("file:///C:/x.html"), "");
  EXPECT_EQ(HostOf("not a url"), "");
  EXPECT_EQ(HostOf("https://www."), "www.");
}

TEST(BookmarksBar, LabelUsesTitleThenHostThenUrl) {
  EXPECT_EQ(Label(Bookmark("  Hello \t\n world  ", "https://a.test/")), "Hello world");
  EXPECT_EQ(Label(Bookmark("", "https://www.a.test/x")), "a.test");
  EXPECT_EQ(Label(Bookmark("", "file:///C:/x.html")), "file:///C:/x.html");
  EXPECT_EQ(Label(Bookmark("", "")), "(untitled)");
  // Control characters are dropped.
  EXPECT_EQ(Label(Bookmark("a\x01" "b\x7f" "c", "")), "abc");
}

TEST(BookmarksBar, LabelCutsAtCharacterBoundary) {
  EXPECT_EQ(Label(Bookmark("abcdef", ""), 3), "abc\xE2\x80\xA6");
  EXPECT_EQ(Label(Bookmark("abc", ""), 3), "abc");
  // "é" is two bytes; three characters fit.
  EXPECT_EQ(Label(Bookmark("\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9", ""), 3), "\xC3\xA9\xC3\xA9\xC3\xA9\xE2\x80\xA6");
  // A cut right after a space drops the space.
  EXPECT_EQ(Label(Bookmark("ab cd", ""), 3), "ab\xE2\x80\xA6");
}

TEST(BookmarksBar, CountNodes) {
  Item folder;
  folder.folder = true;
  folder.children = {Bookmark("a", "https://a.test/"), Bookmark("b", "https://b.test/")};
  EXPECT_EQ(CountNodes({folder, Bookmark("c", "https://c.test/")}), 4u);
}

TEST(BookmarksBar, PngFromDataUrl) {
  // A 1x1 PNG.
  const std::string url =
      "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNk"
      "YPhfDwAChwGA60e6kgAAAABJRU5ErkJggg==";
  const auto png = PngFromDataUrl(url);
  ASSERT_TRUE(png.has_value());
  EXPECT_EQ(PngWidth(*png), 1);
  EXPECT_FALSE(PngFromDataUrl("data:image/gif;base64,R0lGODlh").has_value());
  EXPECT_FALSE(PngFromDataUrl("data:image/png;base64,!!!").has_value());
  EXPECT_FALSE(PngFromDataUrl("data:image/png;base64,aGVsbG8=").has_value());  // "hello"
  EXPECT_FALSE(PngFromDataUrl("").has_value());
}

TEST(BookmarksBar, PngWidthReadsIhdr) {
  std::string png = "\x89PNG\r\n\x1a\n";
  png += std::string("\0\0\0\x0d", 4) + "IHDR" + std::string("\0\0\0\x20", 4) + std::string("\0\0\0\x20", 4);
  EXPECT_EQ(PngWidth(png), 32);
  EXPECT_EQ(PngWidth(png.substr(0, 10)), 0);
  EXPECT_EQ(PngWidth("GIF89a........................."), 0);
}

TEST(BookmarksBar, GlyphsAreDrawnInTheTint) {
  for (Glyph g : {Glyph::kFolder, Glyph::kPage, Glyph::kChevron}) {
    const std::vector<uint32_t> px = DrawGlyph(g, 16, 0xFF102030);
    ASSERT_EQ(px.size(), 256u);
    size_t painted = 0;
    for (uint32_t p : px) {
      if (!p) continue;
      ++painted;
      // Premultiplied: no channel exceeds alpha.
      const uint32_t a = p >> 24;
      EXPECT_LE((p >> 16) & 0xFF, a);
      EXPECT_LE(p & 0xFF, a);
    }
    // A visible stroke, not a filled square.
    EXPECT_GT(painted, 20u);
    EXPECT_LT(painted, 200u);
  }
  EXPECT_TRUE(DrawGlyph(Glyph::kFolder, 0, 0xFF000000).empty());
  EXPECT_EQ(DrawGlyph(Glyph::kChevron, 32, 0xFF000000).size(), 1024u);
}
