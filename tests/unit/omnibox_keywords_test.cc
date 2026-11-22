// Covers: OMN-006 (keyword search shortcuts, bookmark keywords), OMN-015
// (keywords never shadow local navigations), OMN-001 (Enter-time resolution)

#include <string>
#include <vector>

#include "app/core/url_input.h"
#include "tests/gtest/include/gtest/gtest.h"

using veyra::FillSearchTemplate;
using veyra::IsNavigationInput;
using veyra::IsValidKeyword;
using veyra::MatchKeyword;
using veyra::NormalizeKeyword;
using veyra::ResolveNavigationInput;
using veyra::ResolveSearchInput;
using veyra::SearchKeyword;
using veyra::SearchSettings;

namespace {

SearchSettings Settings() {
  SearchSettings s;
  s.default_template = "https://search.brave.com/search?q={q}";
  s.keywords = {
      {"yt", "YouTube", "https://www.youtube.com/results?search_query={q}", "engine:youtube"},
      {"w", "Wikipedia", "https://en.wikipedia.org/wiki/Special:Search?search={q}",
       "engine:wikipedia"},
      {"gh", "GitHub", "https://github.com/search?q=%s", "engine:github"},
      // Bookmark keywords: a %s search and a plain bookmark.
      {"mdn", "MDN", "https://developer.mozilla.org/search?q=%s", "bookmark:7"},
      {"news", "News", "https://news.example/", "bookmark:8"},
      // Same keyword twice: the earlier (engine) entry wins.
      {"yt", "Shadow", "https://shadow.example/?q=%s", "bookmark:9"},
  };
  return s;
}

}  // namespace

TEST(OmniboxKeywords, KeywordValidation) {
  EXPECT_TRUE(IsValidKeyword("yt"));
  EXPECT_TRUE(IsValidKeyword("g"));
  EXPECT_TRUE(IsValidKeyword("youtube.com"));
  EXPECT_TRUE(IsValidKeyword("my-wiki_2"));
  EXPECT_FALSE(IsValidKeyword(""));
  EXPECT_FALSE(IsValidKeyword("YT"));  // Not normalized.
  EXPECT_FALSE(IsValidKeyword("a b"));
  EXPECT_FALSE(IsValidKeyword(std::string(33, 'a')));
  EXPECT_TRUE(IsValidKeyword(std::string(32, 'a')));
  // OMN-015 names and numbers are never keywords.
  EXPECT_FALSE(IsValidKeyword("localhost"));
  EXPECT_FALSE(IsValidKeyword("app.localhost"));
  EXPECT_FALSE(IsValidKeyword("printer.local"));
  EXPECT_FALSE(IsValidKeyword("myapp.test"));
  EXPECT_FALSE(IsValidKeyword("corp.internal"));
  EXPECT_FALSE(IsValidKeyword("192.168.1.1"));
  EXPECT_FALSE(IsValidKeyword("1"));
  EXPECT_FALSE(IsValidKeyword("10.5"));
  // Schemes, ports, paths, palette prefixes (KEY-004).
  EXPECT_FALSE(IsValidKeyword("http:"));
  EXPECT_FALSE(IsValidKeyword("a:3000"));
  EXPECT_FALSE(IsValidKeyword("a/b"));
  for (const char* p : {">", "@x", "*", "#h", "?", "/s"}) EXPECT_FALSE(IsValidKeyword(p)) << p;
  EXPECT_FALSE(IsValidKeyword(".yt"));
  EXPECT_FALSE(IsValidKeyword("yt."));
  EXPECT_FALSE(IsValidKeyword("a..b"));
  EXPECT_FALSE(IsValidKeyword("caf\xC3\xA9"));  // ASCII only.

  EXPECT_EQ(NormalizeKeyword("  YT "), "yt");
  EXPECT_EQ(NormalizeKeyword("LocalHost"), "");
  EXPECT_EQ(NormalizeKeyword("a b"), "");
}

TEST(OmniboxKeywords, FillTemplate) {
  EXPECT_EQ(FillSearchTemplate("https://e.example/?q={q}", "a b&c"),
            "https://e.example/?q=a+b%26c");
  EXPECT_EQ(FillSearchTemplate("https://e.example/?q=%s&x=%s", "r"),
            "https://e.example/?q=r&x=r");
  EXPECT_EQ(FillSearchTemplate("https://e.example/?q=", "r"), "https://e.example/?q=r");
  EXPECT_EQ(FillSearchTemplate("https://e.example/?q={q}", "\xC3\xA9"),
            "https://e.example/?q=%C3%A9");
}

TEST(OmniboxKeywords, KeywordSearches) {
  const SearchSettings s = Settings();
  EXPECT_EQ(ResolveNavigationInput("yt cats", s),
            "https://www.youtube.com/results?search_query=cats");
  EXPECT_EQ(ResolveNavigationInput("  YT   funny cats  ", s),
            "https://www.youtube.com/results?search_query=funny+cats");
  EXPECT_EQ(ResolveNavigationInput("w rust", s),
            "https://en.wikipedia.org/wiki/Special:Search?search=rust");
  EXPECT_EQ(ResolveNavigationInput("gh veyra", s), "https://github.com/search?q=veyra");
  EXPECT_EQ(ResolveNavigationInput("yt\tcats", s),
            "https://www.youtube.com/results?search_query=cats");
  // The query may itself look like a URL: still a keyword search.
  EXPECT_EQ(ResolveNavigationInput("gh localhost:3000", s),
            "https://github.com/search?q=localhost%3A3000");
  // Bookmark %s keyword.
  EXPECT_EQ(ResolveNavigationInput("mdn flexbox", s),
            "https://developer.mozilla.org/search?q=flexbox");
}

TEST(OmniboxKeywords, NoQueryIsNotAKeywordSearch) {
  const SearchSettings s = Settings();
  // A search keyword alone searches for the word with the default engine.
  EXPECT_EQ(ResolveNavigationInput("yt", s), "https://search.brave.com/search?q=yt");
  EXPECT_EQ(ResolveNavigationInput("yt   ", s), "https://search.brave.com/search?q=yt");
  // Unknown first words are ordinary searches.
  EXPECT_EQ(ResolveNavigationInput("ytx cats", s),
            "https://search.brave.com/search?q=ytx+cats");
}

TEST(OmniboxKeywords, PlainBookmarkKeyword) {
  const SearchSettings s = Settings();
  EXPECT_EQ(ResolveNavigationInput("news", s), "https://news.example/");
  EXPECT_EQ(ResolveNavigationInput("NEWS", s), "https://news.example/");
  // With a query, a plain bookmark keyword does not apply.
  EXPECT_EQ(ResolveNavigationInput("news today", s),
            "https://search.brave.com/search?q=news+today");
}

TEST(OmniboxKeywords, PlainBookmarkNeverShadowsANavigation) {
  SearchSettings s = Settings();
  // A (valid) keyword that is also a public host name: typing it alone stays
  // a navigation to that host.
  s.keywords.push_back({"example.com", "Ex", "https://bookmark.example/", "bookmark:10"});
  EXPECT_EQ(ResolveNavigationInput("example.com", s), "https://example.com");
}

TEST(OmniboxKeywords, LocalNavigationsStayNavigations) {
  // Covers: OMN-015
  const SearchSettings s = Settings();
  EXPECT_EQ(ResolveNavigationInput("localhost:3000", s), "http://localhost:3000");
  EXPECT_EQ(ResolveNavigationInput("localhost", s), "http://localhost");
  EXPECT_EQ(ResolveNavigationInput("192.168.1.10:8080/x", s), "http://192.168.1.10:8080/x");
  EXPECT_EQ(ResolveNavigationInput("myapp.test", s), "http://myapp.test");
  EXPECT_EQ(ResolveNavigationInput("printer.local/status", s), "http://printer.local/status");
  EXPECT_EQ(ResolveNavigationInput("[::1]:8000", s), "http://[::1]:8000");
  // A typed URL with a scheme always navigates.
  EXPECT_EQ(ResolveNavigationInput("https://yt.example/x", s), "https://yt.example/x");
  EXPECT_EQ(ResolveNavigationInput("http://w", s), "http://w");
  EXPECT_EQ(ResolveNavigationInput("yt.com", s), "https://yt.com");
}

TEST(OmniboxKeywords, MatchKeywordDetails) {
  const SearchSettings s = Settings();
  auto m = MatchKeyword("yt cats", s.keywords);
  ASSERT_NE(m.keyword, nullptr);
  EXPECT_EQ(m.keyword->name, "YouTube");  // Engine entry wins over the duplicate.
  EXPECT_EQ(m.query, "cats");
  EXPECT_EQ(MatchKeyword("yt", s.keywords).keyword, nullptr);
  EXPECT_EQ(MatchKeyword("", s.keywords).keyword, nullptr);
  EXPECT_EQ(MatchKeyword("https://x y", s.keywords).keyword, nullptr);
  EXPECT_EQ(MatchKeyword("yt cats", {}).keyword, nullptr);
  m = MatchKeyword("news", s.keywords);
  ASSERT_NE(m.keyword, nullptr);
  EXPECT_EQ(m.keyword->source, "bookmark:8");
  EXPECT_TRUE(m.query.empty());
}

TEST(OmniboxKeywords, WithoutKeywordsResolutionIsUnchanged) {
  SearchSettings s;
  EXPECT_EQ(ResolveNavigationInput("two words", s), "https://search.brave.com/search?q=two+words");
  s.default_template = "https://duckduckgo.com/?q={q}";
  EXPECT_EQ(ResolveNavigationInput("two words", s), "https://duckduckgo.com/?q=two+words");
  EXPECT_EQ(ResolveNavigationInput("example.com", s), "https://example.com");
}

TEST(OmniboxKeywords, ForcedSearch) {
  SearchSettings s = Settings();
  EXPECT_EQ(ResolveSearchInput("example.com", s), "https://search.brave.com/search?q=example.com");
  EXPECT_EQ(ResolveSearchInput("  yt cats ", s), "https://search.brave.com/search?q=yt+cats");
  EXPECT_EQ(ResolveSearchInput("   ", s), "");
}

TEST(OmniboxKeywords, NavigationInputClassification) {
  EXPECT_TRUE(IsNavigationInput("example.com"));
  EXPECT_TRUE(IsNavigationInput("localhost:3000"));
  EXPECT_TRUE(IsNavigationInput("10.0.0.1"));
  EXPECT_TRUE(IsNavigationInput("https://example.com/a"));
  EXPECT_FALSE(IsNavigationInput("https://a b"));  // Whitespace: a search.
  EXPECT_FALSE(IsNavigationInput("cats"));
  EXPECT_FALSE(IsNavigationInput("two words"));
  EXPECT_FALSE(IsNavigationInput(""));
}
