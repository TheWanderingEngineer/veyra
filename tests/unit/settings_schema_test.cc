// Covers: UI-020 (settings validation), THM-001 (theme values), THM-013 (finish). Search
// engines (OMN-005): tests/unit/search_engines_test.cc.

#include "app/features/settings/core/settings_schema.h"

#include <string>

#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::settings {
namespace {

std::string Str(const prefs::Value& v) { return std::get<std::string>(v); }

TEST(SettingsSchema, ThemeNamesRoundTrip) {
  EXPECT_EQ(ParseTheme("light"), Theme::kLight);
  EXPECT_EQ(ParseTheme("dark"), Theme::kDark);
  EXPECT_EQ(ParseTheme("system"), Theme::kSystem);
  EXPECT_EQ(ParseTheme(""), Theme::kSystem);
  EXPECT_EQ(ParseTheme("Dark"), Theme::kSystem);
  for (Theme t : {Theme::kSystem, Theme::kLight, Theme::kDark}) {
    EXPECT_EQ(ParseTheme(ThemeName(t)), t);
  }
  EXPECT_EQ(ParseTheme(kDefaultTheme), Theme::kSystem);
}

TEST(SettingsSchema, FinishNamesRoundTrip) {
  EXPECT_EQ(ParseFinish("glossy"), Finish::kGlossy);
  EXPECT_EQ(ParseFinish("matte"), Finish::kMatte);
  EXPECT_EQ(ParseFinish("frosted"), Finish::kFrosted);
  EXPECT_EQ(ParseFinish("satin"), Finish::kSatin);
  EXPECT_EQ(ParseFinish("paper"), Finish::kPaper);
  EXPECT_EQ(ParseFinish("aurora"), Finish::kAurora);
  EXPECT_EQ(ParseFinish(""), Finish::kMatte);
  EXPECT_EQ(ParseFinish("Glossy"), Finish::kMatte);
  for (Finish f : kFinishes) EXPECT_EQ(ParseFinish(FinishName(f)), f);
  EXPECT_EQ(ParseFinish(kDefaultFinish), Finish::kMatte);
}

TEST(SettingsSchema, FinishValidation) {
  for (const char* f : {"matte", "glossy", "frosted", "satin", "paper", "aurora"}) {
    Validation v = ValidateSetting(kFinishKey, std::string(f));
    ASSERT_TRUE(v.ok) << f;
    EXPECT_EQ(Str(v.value), f);
  }
  EXPECT_FALSE(ValidateSetting(kFinishKey, std::string("shiny")).ok);
  EXPECT_FALSE(ValidateSetting(kFinishKey, true).ok);
  EXPECT_EQ(ValidateSetting(kFinishKey, std::string("")).error,
            "appearance.finish: not one of the choices");
}

// THM-013: each finish's parameters are integer prefs 0..100 on the
// allow-list, "appearance.<finish>.<param>", with defaults in range.
TEST(SettingsSchema, FinishParams) {
  size_t total = 0;
  for (Finish f : kFinishes) {
    const auto& params = FinishParams(f);
    EXPECT_GE(params.size(), 3u) << FinishName(f);
    for (const FinishParam& p : params) {
      ++total;
      const std::string key = FinishParamKey(f, p.name);
      EXPECT_TRUE(IsFinishParamKey(key)) << key;
      EXPECT_GE(p.default_value, kFinishParamMin) << key;
      EXPECT_LE(p.default_value, kFinishParamMax) << key;
      const KeySpec* spec = FindKeySpec(key);
      ASSERT_NE(spec, nullptr) << key;
      EXPECT_EQ(spec->kind, Kind::kInt);
      EXPECT_TRUE(ValidateSetting(key, int64_t{0}).ok);
      EXPECT_TRUE(ValidateSetting(key, int64_t{100}).ok);
      EXPECT_EQ(ValidateSetting(key, int64_t{101}).error, key + ": out of range");
      EXPECT_FALSE(ValidateSetting(key, int64_t{-1}).ok);
      EXPECT_FALSE(ValidateSetting(key, std::string("50")).ok);
    }
  }
  EXPECT_GE(total, 20u);
  EXPECT_EQ(FinishParamKey(Finish::kGlossy, "sheen"), "appearance.glossy.sheen");
  EXPECT_FALSE(IsFinishParamKey("appearance.glossy.grain"));
  EXPECT_FALSE(IsFinishParamKey("appearance.finish"));
  EXPECT_FALSE(IsFinishParamKey("appearance.shiny.sheen"));
}

TEST(SettingsSchema, AllowListIsSortedAndKnown) {
  const auto& keys = EditableKeys();
  for (size_t i = 1; i < keys.size(); ++i) {
    EXPECT_LT(keys[i - 1].key, keys[i].key);
  }
  EXPECT_NE(FindKeySpec(kThemeKey), nullptr);
  // The search feature owns search.* (search.setDefault etc., OMN-005/006).
  EXPECT_EQ(FindKeySpec("search.engine"), nullptr);
  EXPECT_NE(FindKeySpec(kDownloadsDirectoryKey), nullptr);
  EXPECT_NE(FindKeySpec(kDownloadsAskWhereKey), nullptr);
  EXPECT_EQ(FindKeySpec("history.retentionDays"), nullptr);
}

TEST(SettingsSchema, UnknownKeysAreRejected) {
  Validation v = ValidateSetting("nope.key", std::string("x"));
  EXPECT_FALSE(v.ok);
  EXPECT_EQ(v.error, "unknown setting");
  EXPECT_FALSE(ValidateSetting("", true).ok);
}

TEST(SettingsSchema, ThemeValidation) {
  for (const char* t : {"system", "light", "dark"}) {
    Validation v = ValidateSetting(kThemeKey, std::string(t));
    ASSERT_TRUE(v.ok) << t;
    EXPECT_EQ(Str(v.value), t);
  }
  EXPECT_FALSE(ValidateSetting(kThemeKey, std::string("Dark")).ok);
  EXPECT_FALSE(ValidateSetting(kThemeKey, std::string("")).ok);
  EXPECT_FALSE(ValidateSetting(kThemeKey, true).ok);
  EXPECT_FALSE(ValidateSetting(kThemeKey, int64_t{1}).ok);
  EXPECT_EQ(ValidateSetting(kThemeKey, std::string("blue")).error,
            "appearance.theme: not one of the choices");
}

TEST(SettingsSchema, GroupTitleValidation) {
  for (const char* s : {"small", "default", "large", "larger"}) {
    EXPECT_TRUE(ValidateSetting(kGroupTitleSizeKey, std::string(s)).ok) << s;
  }
  for (const char* w : {"regular", "semibold", "bold"}) {
    EXPECT_TRUE(ValidateSetting(kGroupTitleWeightKey, std::string(w)).ok) << w;
  }
  EXPECT_FALSE(ValidateSetting(kGroupTitleSizeKey, std::string("huge")).ok);
  EXPECT_FALSE(ValidateSetting(kGroupTitleSizeKey, int64_t{14}).ok);
  EXPECT_FALSE(ValidateSetting(kGroupTitleWeightKey, std::string("medium")).ok);
  EXPECT_FALSE(ValidateSetting(kGroupTitleWeightKey, true).ok);
  // The defaults are choices.
  EXPECT_TRUE(ValidateSetting(kGroupTitleSizeKey, std::string(kDefaultGroupTitleSize)).ok);
  EXPECT_TRUE(ValidateSetting(kGroupTitleWeightKey, std::string(kDefaultGroupTitleWeight)).ok);
}

TEST(SettingsSchema, StickyNewTabValidation) {
  EXPECT_TRUE(ValidateSetting(kStickyNewTabKey, true).ok);
  EXPECT_TRUE(ValidateSetting(kStickyNewTabKey, false).ok);
  EXPECT_FALSE(ValidateSetting(kStickyNewTabKey, std::string("true")).ok);
  EXPECT_FALSE(ValidateSetting(kStickyNewTabKey, int64_t{1}).ok);
}

TEST(SettingsSchema, BoolValidation) {
  EXPECT_TRUE(ValidateSetting(kDownloadsAskWhereKey, true).ok);
  EXPECT_TRUE(ValidateSetting(kDownloadsAskWhereKey, false).ok);
  EXPECT_FALSE(ValidateSetting(kDownloadsAskWhereKey, int64_t{1}).ok);
  EXPECT_FALSE(ValidateSetting(kDownloadsAskWhereKey, std::string("true")).ok);
  EXPECT_TRUE(ValidateSetting(kDownloadsWarnRiskyKey, false).ok);  // DL-010
  EXPECT_FALSE(ValidateSetting(kDownloadsWarnRiskyKey, int64_t{0}).ok);
  EXPECT_TRUE(ValidateSetting(kHttpsOnlyKey, true).ok);  // SEC-020
  EXPECT_FALSE(ValidateSetting(kHttpsOnlyKey, std::string("on")).ok);
}

TEST(SettingsSchema, DirectoryValidation) {
  auto ok = [](const std::string& in) {
    Validation v = ValidateSetting(kDownloadsDirectoryKey, in);
    return v.ok ? Str(v.value) : std::string("<rejected>");
  };
  EXPECT_EQ(ok(""), "");  // OS default.
  EXPECT_EQ(ok("C:\\Users\\me\\Downloads"), "C:\\Users\\me\\Downloads");
  EXPECT_EQ(ok("D:/dl/"), "D:/dl");
  EXPECT_EQ(ok("C:\\"), "C:\\");
  EXPECT_EQ(ok("\\\\nas\\share\\dl"), "\\\\nas\\share\\dl");
  EXPECT_EQ(ok("/home/me/Downloads/"), "/home/me/Downloads");
  EXPECT_EQ(ok("/"), "/");
  EXPECT_EQ(ok("C:\\Users\\m\xC3\xA9\\D"), "C:\\Users\\m\xC3\xA9\\D");

  EXPECT_EQ(ok("Downloads"), "<rejected>");       // Relative.
  EXPECT_EQ(ok("C:Downloads"), "<rejected>");     // Drive-relative.
  EXPECT_EQ(ok("\\dl"), "<rejected>");            // Rooted, no drive.
  EXPECT_EQ(ok("//server/x"), "<rejected>");
  EXPECT_EQ(ok("C:\\a\\..\\b"), "<rejected>");    // Parent component.
  EXPECT_EQ(ok("/a/.."), "<rejected>");
  EXPECT_EQ(ok("C:\\a\nb"), "<rejected>");        // Control character.
  EXPECT_EQ(ok("C:\\\xC3"), "<rejected>");        // Truncated UTF-8.
  EXPECT_EQ(ok("C:\\\xC0\xAF"), "<rejected>");    // Overlong UTF-8.
  EXPECT_EQ(ok("C:\\" + std::string(1100, 'a')), "<rejected>");  // Too long.
  EXPECT_FALSE(ValidateSetting(kDownloadsDirectoryKey, true).ok);
  // "..." and "a..b" are ordinary names.
  EXPECT_EQ(ok("C:\\a..b\\..."), "C:\\a..b\\...");
}

TEST(SettingsSchema, TypeNames) {
  EXPECT_EQ(TypeName(true), "bool");
  EXPECT_EQ(TypeName(int64_t{3}), "int");
  EXPECT_EQ(TypeName(std::string("x")), "string");
}

}  // namespace
}  // namespace veyra::settings
