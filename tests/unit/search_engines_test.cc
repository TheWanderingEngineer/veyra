// Covers: OMN-005 (built-in and custom engines), OMN-006 (engine keywords,
// validation, storage)

#include <set>
#include <string>

#include "app/core/url_input.h"
#include "app/features/search/core/search_engines.h"
#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::search;

TEST(SearchEngines, BuiltinCatalog) {
  const auto& engines = BuiltinEngines();
  std::set<std::string> ids, keywords;
  for (const Engine& e : engines) {
    EXPECT_TRUE(ids.insert(e.id).second) << e.id;
    EXPECT_TRUE(e.builtin);
    EXPECT_TRUE(IsValidSearchTemplate(e.url_template)) << e.id;
    EXPECT_TRUE(e.suggest_template.empty() || IsValidSearchTemplate(e.suggest_template)) << e.id;
    EXPECT_EQ(e.url_template.rfind("https://", 0), 0u) << e.id;
    if (!e.keyword.empty()) {
      EXPECT_TRUE(veyra::IsValidKeyword(e.keyword)) << e.id;
      EXPECT_TRUE(keywords.insert(e.keyword).second) << e.keyword;
    }
  }
  // OMN-005: these are offered; Brave Search is the default.
  for (const char* id : {"brave", "google", "duckduckgo", "startpage", "kagi", "bing"}) {
    EXPECT_NE(FindEngine(engines, id), nullptr) << id;
  }
  ASSERT_NE(FindEngine(engines, kDefaultEngine), nullptr);
  EXPECT_EQ(FindEngine(engines, kDefaultEngine)->url_template, veyra::kDefaultSearchTemplate);
  // OMN-006 default keywords.
  EXPECT_EQ(FindEngineByKeyword(engines, "yt")->id, "youtube");
  EXPECT_EQ(FindEngineByKeyword(engines, "w")->id, "wikipedia");
  EXPECT_EQ(FindEngineByKeyword(engines, "gh")->id, "github");
  EXPECT_EQ(FindEngineByKeyword(engines, "b")->id, "brave");
  EXPECT_EQ(FindEngineByKeyword(engines, "g")->id, "google");
  EXPECT_EQ(FindEngineByKeyword(engines, "d")->id, "duckduckgo");
  EXPECT_EQ(FindEngineByKeyword(engines, ""), nullptr);
  EXPECT_TRUE(FindEngine(engines, "youtube")->site_search);
  EXPECT_FALSE(FindEngine(engines, "brave")->site_search);
}

TEST(SearchEngines, TemplateValidation) {
  EXPECT_TRUE(IsValidSearchTemplate("https://e.example/?q=%s"));
  EXPECT_TRUE(IsValidSearchTemplate("http://127.0.0.1:8080/s?q=%s"));
  EXPECT_TRUE(IsValidSearchTemplate("HTTPS://E.example/search/%s"));
  EXPECT_FALSE(IsValidSearchTemplate("https://e.example/?q="));      // No placeholder.
  EXPECT_FALSE(IsValidSearchTemplate("ftp://e.example/?q=%s"));
  EXPECT_FALSE(IsValidSearchTemplate("javascript:alert(%s)"));
  EXPECT_FALSE(IsValidSearchTemplate("https://%s.example/"));       // Query picks the host.
  EXPECT_FALSE(IsValidSearchTemplate("https://u@e.example/?q=%s"));  // Userinfo.
  EXPECT_FALSE(IsValidSearchTemplate("https:///?q=%s"));
  EXPECT_FALSE(IsValidSearchTemplate("https://e.example/?q=%s x"));
  EXPECT_FALSE(IsValidSearchTemplate("https://e.example/?q=%s\n"));
  EXPECT_FALSE(IsValidSearchTemplate(""));
  EXPECT_FALSE(IsValidSearchTemplate("https://e.example/?q=%s&p=" + std::string(2100, 'a')));
}

TEST(SearchEngines, ValidateCustomEngine) {
  const std::vector<Engine> all = AllEngines("", "");
  EngineCheck c = ValidateEngine({"  My Wiki ", " MW ", "https://wiki.example/?s=%s", ""}, all,
                                 "custom-1");
  ASSERT_TRUE(c.ok) << c.error;
  EXPECT_EQ(c.engine.id, "custom-1");
  EXPECT_EQ(c.engine.name, "My Wiki");
  EXPECT_EQ(c.engine.keyword, "mw");
  EXPECT_FALSE(c.engine.builtin);

  EXPECT_FALSE(ValidateEngine({"", "", "https://e.example/?q=%s", ""}, all, "custom-1").ok);
  EXPECT_FALSE(ValidateEngine({std::string(65, 'n'), "", "https://e.example/?q=%s", ""}, all,
                              "custom-1").ok);
  EXPECT_FALSE(ValidateEngine({"N\x01", "", "https://e.example/?q=%s", ""}, all, "custom-1").ok);
  EXPECT_FALSE(ValidateEngine({"N\xFF", "", "https://e.example/?q=%s", ""}, all, "custom-1").ok);
  // Keyword taken by a built-in, or not a valid keyword (OMN-015 names).
  c = ValidateEngine({"N", "yt", "https://e.example/?q=%s", ""}, all, "custom-1");
  EXPECT_FALSE(c.ok);
  EXPECT_NE(c.error.find("already used"), std::string::npos);
  EXPECT_FALSE(ValidateEngine({"N", "localhost", "https://e.example/?q=%s", ""}, all,
                              "custom-1").ok);
  EXPECT_FALSE(ValidateEngine({"N", "a.test", "https://e.example/?q=%s", ""}, all, "custom-1").ok);
  EXPECT_FALSE(ValidateEngine({"N", "", "https://e.example/", ""}, all, "custom-1").ok);
  EXPECT_FALSE(ValidateEngine({"N", "", "https://e.example/?q=%s", "https://s.example/"}, all,
                              "custom-1").ok);
  EXPECT_TRUE(ValidateEngine({"N", "", "https://e.example/?q=%s", "https://s.example/?q=%s"},
                             all, "custom-1").ok);
}

TEST(SearchEngines, KeywordChange) {
  const std::vector<Engine> all = AllEngines("", "");
  std::string k, error;
  EXPECT_TRUE(ValidateKeywordChange(" YT ", all, "youtube", &k, &error));  // Its own.
  EXPECT_EQ(k, "yt");
  EXPECT_FALSE(ValidateKeywordChange("yt", all, "github", &k, &error));
  EXPECT_TRUE(k.empty());
  EXPECT_TRUE(ValidateKeywordChange("", all, "github", &k, &error));
  EXPECT_TRUE(k.empty());
  EXPECT_FALSE(ValidateKeywordChange("192.168.0.1", all, "github", &k, &error));
  EXPECT_FALSE(ValidateKeywordChange("a b", all, "github", &k, &error));
}

TEST(SearchEngines, CustomEnginesRoundTrip) {
  std::vector<Engine> custom;
  Engine a;
  a.id = "custom-1";
  a.name = "Alpha";
  a.keyword = "al";
  a.url_template = "https://a.example/?q=%s";
  a.suggest_template = "https://a.example/s?q=%s";
  Engine b = a;
  b.id = "custom-7";
  b.name = "Beta";
  b.keyword = "";
  b.suggest_template = "";
  custom = {a, b};
  const std::string stored = SerializeCustomEngines(custom);
  const std::vector<Engine> parsed = ParseCustomEngines(stored);
  ASSERT_EQ(parsed.size(), 2u);
  EXPECT_EQ(parsed[0].id, "custom-1");
  EXPECT_EQ(parsed[0].keyword, "al");
  EXPECT_EQ(parsed[0].suggest_template, "https://a.example/s?q=%s");
  EXPECT_EQ(parsed[1].id, "custom-7");
  EXPECT_EQ(parsed[1].keyword, "");
  EXPECT_EQ(NextCustomId(parsed), "custom-8");
  EXPECT_EQ(NextCustomId({}), "custom-1");
}

TEST(SearchEngines, ParseDropsBadLines) {
  const std::string stored =
      "custom-1\tGood\tgo\thttps://g.example/?q=%s\t\n"
      "custom-2\tDup keyword\tgo\thttps://d.example/?q=%s\t\n"  // Keyword taken.
      "custom-1\tDup id\t\thttps://d.example/?q=%s\t\n"
      "brave\tNot custom\t\thttps://d.example/?q=%s\t\n"
      "custom-3\tNo placeholder\t\thttps://d.example/\t\n"
      "custom-4\tToo few fields\n"
      "custom-05\tLeading zero\t\thttps://d.example/?q=%s\t\n"
      "\n"
      "custom-9\tFine\t\thttp://localhost:8080/?q=%s\thttp://localhost:8080/s?q=%s";
  const std::vector<Engine> parsed = ParseCustomEngines(stored);
  ASSERT_EQ(parsed.size(), 2u);
  EXPECT_EQ(parsed[0].name, "Good");
  EXPECT_EQ(parsed[1].id, "custom-9");
  EXPECT_TRUE(ParseCustomEngines("").empty());
  EXPECT_TRUE(ParseCustomEngines("garbage").empty());
}

TEST(SearchEngines, CustomEngineLimit) {
  std::string stored;
  for (int i = 1; i <= 60; ++i) {
    stored += "custom-" + std::to_string(i) + "\tE" + std::to_string(i) +
              "\t\thttps://e.example/?q=%s\t\n";
  }
  EXPECT_EQ(ParseCustomEngines(stored).size(), kMaxCustomEngines);
}

TEST(SearchEngines, KeywordOverridesAndMerge) {
  std::map<std::string, std::string> overrides = {{"youtube", "tube"}, {"github", ""}};
  const std::string stored = SerializeKeywordOverrides(overrides);
  EXPECT_EQ(ParseKeywordOverrides(stored), overrides);
  // Unknown ids and invalid keywords are dropped.
  EXPECT_TRUE(ParseKeywordOverrides("nope\tx\nbrave\tlocalhost\nbing").empty());

  // A custom engine that wants a keyword a built-in already has loses it.
  const std::string custom =
      "custom-1\tMine\tyt\thttps://m.example/?q=%s\t\n"
      "custom-2\tOther\tgh\thttps://o.example/?q=%s\t";
  std::vector<Engine> all = AllEngines(custom, "");
  EXPECT_EQ(FindEngineByKeyword(all, "yt")->id, "youtube");
  EXPECT_EQ(FindEngine(all, "custom-1")->keyword, "");
  EXPECT_EQ(FindEngineByKeyword(all, "gh")->id, "github");

  // With the overrides, YouTube is "tube" and GitHub has none: the custom
  // engines keep theirs.
  all = AllEngines(custom, stored);
  EXPECT_EQ(FindEngine(all, "youtube")->keyword, "tube");
  EXPECT_EQ(FindEngine(all, "github")->keyword, "");
  EXPECT_EQ(FindEngineByKeyword(all, "yt")->id, "custom-1");
  EXPECT_EQ(FindEngineByKeyword(all, "gh")->id, "custom-2");
}

TEST(SearchEngines, DefaultTemplateAndKeywords) {
  const std::vector<Engine> all =
      AllEngines("custom-1\tMine\tmi\thttps://m.example/?q=%s\t", "");
  EXPECT_EQ(DefaultTemplate(all, "duckduckgo"), "https://duckduckgo.com/?q={q}");
  EXPECT_EQ(DefaultTemplate(all, "custom-1"), "https://m.example/?q=%s");
  EXPECT_EQ(DefaultTemplate(all, "gone"), veyra::kDefaultSearchTemplate);

  veyra::SearchSettings s;
  s.default_template = DefaultTemplate(all, "custom-1");
  s.keywords = KeywordsFor(all);
  EXPECT_EQ(veyra::ResolveNavigationInput("two words", s), "https://m.example/?q=two+words");
  EXPECT_EQ(veyra::ResolveNavigationInput("mi x", s), "https://m.example/?q=x");
  EXPECT_EQ(veyra::ResolveNavigationInput("yt x", s),
            "https://www.youtube.com/results?search_query=x");
  bool has_source = false;
  for (const auto& k : s.keywords) has_source |= k.source == "engine:custom-1";
  EXPECT_TRUE(has_source);
}
