// Covers: DL-002 ("Save link / image / video as" always asks where to save)

#include "app/features/downloads/core/save_as.h"

#include <string>

#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::downloads {
namespace {

constexpr char kLink[] = "https://example.com/files/report.pdf";

TEST(DownloadsSaveAsTest, UrlHelpers) {
  EXPECT_EQ(WithoutFragment("https://a.test/x#y"), "https://a.test/x");
  EXPECT_EQ(WithoutFragment("https://a.test/x"), "https://a.test/x");
  EXPECT_TRUE(IsUnmatchableUrl(""));
  EXPECT_TRUE(IsUnmatchableUrl("data:image/png;base64,AAAA"));
  EXPECT_TRUE(IsUnmatchableUrl("DATA:image/png;base64,AAAA"));
  EXPECT_TRUE(IsUnmatchableUrl("blob:https://a.test/1234"));
  EXPECT_TRUE(IsUnmatchableUrl("filesystem:https://a.test/temporary/x"));
  EXPECT_FALSE(IsUnmatchableUrl(kLink));
  EXPECT_FALSE(IsUnmatchableUrl("http://127.0.0.1:8080/image.png"));
}

TEST(DownloadsSaveAsTest, MatchesTheSameBrowserAndUrlOnce) {
  SaveAsRequests r;
  r.Note(7, kLink, 1000);
  EXPECT_FALSE(r.Take(8, kLink, kLink, 1100)) << "another tab";
  EXPECT_FALSE(r.Take(7, "https://example.com/other.pdf", "https://example.com/other.pdf", 1100))
      << "an ordinary download of the same tab";
  EXPECT_TRUE(r.Take(7, kLink, kLink, 1200));
  EXPECT_FALSE(r.Take(7, kLink, kLink, 1300)) << "used up";
  EXPECT_EQ(r.size(), 0u);
}

TEST(DownloadsSaveAsTest, RedirectsAndFragments) {
  SaveAsRequests r;
  // The server redirected: the first URL of the chain is the link.
  r.Note(1, std::string(kLink) + "#page=2", 0);
  EXPECT_TRUE(r.Take(1, kLink, "https://cdn.example.net/abc/report.pdf", 500));
  // The final URL is the remembered one (e.g. CEF reported only that).
  r.Note(1, "https://cdn.example.net/x.zip", 0);
  EXPECT_TRUE(r.Take(1, "", "https://cdn.example.net/x.zip#frag", 500));
}

TEST(DownloadsSaveAsTest, ExpiresAfterTheLifetime) {
  SaveAsRequests r;
  r.Note(1, kLink, 10'000);
  EXPECT_FALSE(r.Take(1, kLink, kLink, 10'000 + kSaveAsLifetimeMs + 1));
  EXPECT_EQ(r.size(), 0u);
  r.Note(1, kLink, 10'000);
  EXPECT_TRUE(r.Take(1, kLink, kLink, 10'000 + kSaveAsLifetimeMs));
  // A clock step back ends a request too.
  r.Note(1, kLink, 10'000);
  EXPECT_FALSE(r.Take(1, kLink, kLink, 9'000));
}

TEST(DownloadsSaveAsTest, UnmatchableRequestTakesTheNextDownloadOfThatTab) {
  SaveAsRequests r;
  r.Note(3, "", 0);  // A canvas: Chromium saves its pixels.
  EXPECT_FALSE(r.Take(4, "data:image/png;base64,AA", "", 10));
  EXPECT_TRUE(r.Take(3, "data:image/png;base64,AA", "", 10));
  EXPECT_FALSE(r.Take(3, "data:image/png;base64,AA", "", 20));
}

TEST(DownloadsSaveAsTest, ExactMatchesWinOverUnmatchable) {
  SaveAsRequests r;
  r.Note(1, "", 0);
  r.Note(1, kLink, 1);
  EXPECT_TRUE(r.Take(1, kLink, kLink, 2));
  EXPECT_EQ(r.size(), 1u) << "the unmatchable request is still there";
  EXPECT_TRUE(r.Take(1, "https://example.com/x", "https://example.com/x", 3));
  EXPECT_EQ(r.size(), 0u);
}

TEST(DownloadsSaveAsTest, KeepsABoundedNumber) {
  SaveAsRequests r;
  for (int i = 0; i < static_cast<int>(kMaxSaveAsRequests) + 5; ++i) {
    r.Note(1, "https://example.com/" + std::to_string(i), i);
  }
  EXPECT_EQ(r.size(), kMaxSaveAsRequests);
  EXPECT_FALSE(r.Take(1, "https://example.com/0", "https://example.com/0", 100)) << "oldest dropped";
  EXPECT_TRUE(r.Take(1, "https://example.com/20", "https://example.com/20", 100));
}

TEST(DownloadsSaveAsTest, DataUrlsAreNotKept) {
  SaveAsRequests r;
  r.Note(1, "data:image/png;base64," + std::string(100000, 'A'), 0);
  EXPECT_EQ(r.size(), 1u);
  EXPECT_TRUE(r.Take(1, "data:x", "", 1));
}

}  // namespace
}  // namespace veyra::downloads
