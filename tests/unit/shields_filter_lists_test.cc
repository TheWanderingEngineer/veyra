// Covers: SHLD-002 (list catalog), SHLD-005 (levels), SEC-008 (lists are data:
// preprocessor and sanity checks), SHLD-003 (downloaded list validation).

#include "app/services/shields/filter_lists.h"

#include <set>
#include <string>

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::shields;

TEST(ShieldsLists, Levels) {
  EXPECT_EQ(ParseLevel("off"), Level::kOff);
  EXPECT_EQ(ParseLevel("standard"), Level::kStandard);
  EXPECT_EQ(ParseLevel("aggressive"), Level::kAggressive);
  EXPECT_FALSE(ParseLevel("Standard"));
  EXPECT_FALSE(ParseLevel(""));
  for (Level l : {Level::kOff, Level::kStandard, Level::kAggressive}) {
    EXPECT_EQ(ParseLevel(LevelName(l)), l);
  }
}

TEST(ShieldsLists, CatalogMapsLevels) {
  std::set<std::string_view> ids;
  std::set<std::string_view> standard;
  std::set<std::string_view> aggressive;
  for (const ListSpec& spec : BuiltinLists()) {
    EXPECT_TRUE(ids.insert(spec.id).second) << "duplicate " << spec.id;
    EXPECT_EQ(spec.url.rfind("https://", 0), 0u) << spec.id;
    EXPECT_FALSE(spec.license.empty());
    EXPECT_TRUE(spec.default_enabled);
    (spec.level == Level::kStandard ? standard : aggressive).insert(spec.id);
    EXPECT_NE(spec.level, Level::kOff);
  }
  // SHLD-002 default lists are Standard; annoyances only in Aggressive.
  for (const char* id : {"easylist", "easyprivacy", "ubo-filters", "ubo-privacy", "ubo-unbreak",
                         "ubo-quick-fixes", "peter-lowe", "easylist-cookie"}) {
    EXPECT_TRUE(standard.count(id)) << id;
  }
  EXPECT_EQ(aggressive, std::set<std::string_view>{"fanboy-annoyance"});
  EXPECT_TRUE(FindList("easylist"));
  EXPECT_FALSE(FindList("nope"));
}

TEST(ShieldsLists, PreprocessorExpressions) {
  EXPECT_TRUE(EvaluatePreprocessorExpression("env_chromium"));
  EXPECT_TRUE(EvaluatePreprocessorExpression(" ext_ublock "));
  EXPECT_FALSE(EvaluatePreprocessorExpression("env_firefox"));
  EXPECT_FALSE(EvaluatePreprocessorExpression("cap_html_filtering"));
  EXPECT_TRUE(EvaluatePreprocessorExpression("!cap_html_filtering"));
  EXPECT_FALSE(EvaluatePreprocessorExpression("env_mobile"));
  EXPECT_TRUE(EvaluatePreprocessorExpression("env_firefox || env_chromium"));
  EXPECT_FALSE(EvaluatePreprocessorExpression("env_chromium && env_mv3"));
  EXPECT_TRUE(EvaluatePreprocessorExpression("(env_firefox || env_chromium) && !env_mobile"));
  EXPECT_FALSE(EvaluatePreprocessorExpression("!(env_chromium)"));
  EXPECT_FALSE(EvaluatePreprocessorExpression("unknown_token"));
  EXPECT_FALSE(EvaluatePreprocessorExpression(""));
  EXPECT_FALSE(EvaluatePreprocessorExpression("%%%"));
}

TEST(ShieldsLists, PreprocessBlocks) {
  const std::string in =
      "a\n"
      "!#if env_firefox\n"
      "firefox-only\n"
      "!#else\n"
      "not-firefox\n"
      "!#endif\n"
      "!#if env_chromium\n"
      "chromium\n"
      "!#if env_mobile\n"
      "mobile\n"
      "!#endif\n"
      "!#endif\n"
      "!#include filters-2024.txt\n"
      "!#if !env_chromium\n"
      "!#if env_chromium\n"
      "nested-in-false\n"
      "!#else\n"
      "nested-else-in-false\n"
      "!#endif\n"
      "!#endif\n"
      "! comment kept\n"
      "b\r\n";
  EXPECT_EQ(PreprocessFilterList(in),
            "a\nnot-firefox\nchromium\n! comment kept\nb\r\n");
}

TEST(ShieldsLists, PreprocessToleratesUnbalanced) {
  EXPECT_EQ(PreprocessFilterList("!#endif\na\n!#else\nb"), "a\nb\n");
  EXPECT_EQ(PreprocessFilterList("x\n!#if env_safari\ny\nz"), "x\n");
  EXPECT_EQ(PreprocessFilterList(""), "");
}

TEST(ShieldsLists, CountRulesAndSanity) {
  EXPECT_EQ(CountRules("[Adblock Plus 2.0]\n! c\n\n||a^\n##.x\n# hosts comment\n"), 2u);
  std::string list = "[Adblock Plus 2.0]\n! Title: x\n";
  for (int i = 0; i < 30; ++i) list += "||ad" + std::to_string(i) + ".example^\n";
  EXPECT_TRUE(LooksLikeFilterList(list));
  EXPECT_TRUE(LooksLikeFilterList("\xEF\xBB\xBF" + list));
  EXPECT_FALSE(LooksLikeFilterList("<!DOCTYPE html><html>" + list));
  EXPECT_FALSE(LooksLikeFilterList("\n  <html>" + list));
  EXPECT_FALSE(LooksLikeFilterList("||a^\n||b^\n"));  // too few rules
  EXPECT_FALSE(LooksLikeFilterList(""));
  std::string binary = list;
  binary[40] = '\0';
  EXPECT_FALSE(LooksLikeFilterList(binary));
}
