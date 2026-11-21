// Covers: BMK-001 (URL rules), SEC (no javascript:/data: bookmarks)

#include "app/features/bookmarks/core/bookmark_url.h"

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::bookmarks;

TEST(BookmarksUrl, AllowsWebFileFtpAndInternalPages) {
  EXPECT_TRUE(IsBookmarkableUrl("https://example.com/"));
  EXPECT_TRUE(IsBookmarkableUrl("http://localhost:8080/a?b#c"));
  EXPECT_TRUE(IsBookmarkableUrl("HTTPS://EXAMPLE.COM/"));
  EXPECT_TRUE(IsBookmarkableUrl("file:///C:/Users/me/notes.txt"));
  EXPECT_TRUE(IsBookmarkableUrl("ftp://ftp.example.org/pub/"));
  EXPECT_TRUE(IsBookmarkableUrl("veyra://bookmarks/"));
  EXPECT_TRUE(IsBookmarkableUrl("veyra://history/?q=x"));
}

TEST(BookmarksUrl, RejectsDangerousAndInvalid) {
  EXPECT_FALSE(IsBookmarkableUrl(""));
  EXPECT_FALSE(IsBookmarkableUrl("javascript:alert(1)"));
  EXPECT_FALSE(IsBookmarkableUrl("JavaScript:alert(1)"));
  EXPECT_FALSE(IsBookmarkableUrl("data:text/html,<b>x</b>"));
  EXPECT_FALSE(IsBookmarkableUrl("blob:https://example.com/uuid"));
  EXPECT_FALSE(IsBookmarkableUrl("chrome://settings/"));
  EXPECT_FALSE(IsBookmarkableUrl("about:blank"));
  EXPECT_FALSE(IsBookmarkableUrl("veyra://ui/"));        // The sidebar.
  EXPECT_FALSE(IsBookmarkableUrl("veyra://unknown/"));
  EXPECT_FALSE(IsBookmarkableUrl("https:"));
  EXPECT_FALSE(IsBookmarkableUrl("example.com"));        // No scheme.
  EXPECT_FALSE(IsBookmarkableUrl(" https://example.com/"));
  EXPECT_FALSE(IsBookmarkableUrl("https://exa mple.com/"));
  EXPECT_FALSE(IsBookmarkableUrl("https://example.com/\n"));
  EXPECT_FALSE(IsBookmarkableUrl("https://example.com/" + std::string(kMaxUrlBytes, 'a')));
}

TEST(BookmarksUrl, FixupAddsHttpsOnlyWithoutScheme) {
  EXPECT_EQ(FixupTypedUrl("  example.com/a "), "https://example.com/a");
  EXPECT_EQ(FixupTypedUrl("example.com:8080/x"), "https://example.com:8080/x");
  EXPECT_EQ(FixupTypedUrl("localhost:3000"), "https://localhost:3000");
  EXPECT_EQ(FixupTypedUrl("http://example.com"), "http://example.com");
  EXPECT_EQ(FixupTypedUrl("file:///tmp/x"), "file:///tmp/x");
  // Opaque schemes are kept so validation rejects them.
  EXPECT_EQ(FixupTypedUrl("javascript:alert(1)"), "javascript:alert(1)");
  EXPECT_EQ(FixupTypedUrl("data:text/plain,x"), "data:text/plain,x");
  EXPECT_EQ(FixupTypedUrl("   "), "");
}

TEST(BookmarksUrl, CleanTitle) {
  EXPECT_EQ(CleanTitle("  Hello\tworld\n "), "Hello world");
  EXPECT_EQ(CleanTitle("a\x01" "b"), "a b");
  // Long titles are cut on a UTF-8 boundary.
  std::string long_title;
  for (size_t i = 0; i < kMaxTitleBytes; ++i) long_title += "\xC3\xA9";  // é
  const std::string cut = CleanTitle(long_title);
  EXPECT_LE(cut.size(), kMaxTitleBytes);
  EXPECT_EQ(cut.size() % 2, 0u);
}
