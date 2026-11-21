// Covers: UI-020 (settings validation), THM-001 (theme values), OMN-005
// (search engines)

#include "app/features/settings/core/settings_schema.h"

#include <set>
#include <string>

#include "app/core/url_input.h"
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

TEST(SettingsSchema, SearchEnginesAreWellFormed) {
  const auto& engines = SearchEngines();
  ASSERT_EQ(engines.size(), 6u);
  std::set<std::string_view> ids;
  for (const SearchEngine& e : engines) {
    EXPECT_TRUE(ids.insert(e.id).second) << e.id;
    EXPECT_FALSE(e.name.empty());
    EXPECT_EQ(e.url_template.rfind("https://", 0), 0u) << e.id;
    EXPECT_NE(e.url_template.find("{q}"), std::string_view::npos) << e.id;
  }
  for (const char* id :
       {"duckduckgo", "brave", "startpage", "google", "bing", "ecosia"}) {
    EXPECT_NE(FindSearchEngine(id), nullptr) << id;
  }
  // Decision Q-06: Brave Search by default, same as url_input's default.
  ASSERT_NE(FindSearchEngine(kDefaultSearchEngine), nullptr);
  EXPECT_EQ(SearchTemplateFor(kDefaultSearchEngine), kDefaultSearchTemplate);
  EXPECT_EQ(SearchTemplateFor("nope"), kDefaultSearchTemplate);
  EXPECT_EQ(FindSearchEngine("Brave"), nullptr);
}

TEST(SettingsSchema, EngineTemplatesProduceSearches) {
  EXPECT_EQ(ResolveNavigationInput("a b", SearchTemplateFor("duckduckgo")),
            "https://duckduckgo.com/?q=a+b");
  EXPECT_EQ(ResolveNavigationInput("a b", SearchTemplateFor("startpage")),
            "https://www.startpage.com/sp/search?query=a+b");
}

TEST(SettingsSchema, AllowListIsSortedAndKnown) {
  const auto& keys = EditableKeys();
  for (size_t i = 1; i < keys.size(); ++i) {
    EXPECT_LT(keys[i - 1].key, keys[i].key);
  }
  EXPECT_NE(FindKeySpec(kThemeKey), nullptr);
  EXPECT_NE(FindKeySpec(kSearchEngineKey), nullptr);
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

TEST(SettingsSchema, SearchEngineValidation) {
  EXPECT_TRUE(ValidateSetting(kSearchEngineKey, std::string("ecosia")).ok);
  EXPECT_FALSE(ValidateSetting(kSearchEngineKey, std::string("yahoo")).ok);
  EXPECT_FALSE(
      ValidateSetting(kSearchEngineKey,
                      std::string("https://evil.example/?q={q}"))
          .ok);
}

TEST(SettingsSchema, BoolValidation) {
  EXPECT_TRUE(ValidateSetting(kDownloadsAskWhereKey, true).ok);
  EXPECT_TRUE(ValidateSetting(kDownloadsAskWhereKey, false).ok);
  EXPECT_FALSE(ValidateSetting(kDownloadsAskWhereKey, int64_t{1}).ok);
  EXPECT_FALSE(ValidateSetting(kDownloadsAskWhereKey, std::string("true")).ok);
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
