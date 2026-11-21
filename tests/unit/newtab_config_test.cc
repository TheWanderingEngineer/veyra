// Covers: NTP-003 (styles and tweaks), NTP-004 (widget toggle)

#include "app/features/newtab/core/newtab_config.h"

#include <string>

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::newtab;

namespace {
ConfigValue Str(const char* s) { return ConfigValue(std::string(s)); }
ConfigValue Int(int64_t v) { return ConfigValue(v); }
}  // namespace

TEST(NewtabConfig, DefaultsCoverEverySpecKey) {
  const Config config = DefaultConfig();
  EXPECT_EQ(config.size(), ConfigSpec().size());
  EXPECT_EQ(std::get<std::string>(config.at("style")), "search");
  EXPECT_EQ(std::get<int64_t>(config.at("search.rows")), 2);
  EXPECT_EQ(std::get<std::string>(config.at("clock.background")), "dusk");
  EXPECT_FALSE(std::get<bool>(config.at("recentlyClosed")));
  // Every default validates against its own spec.
  for (const auto& spec : ConfigSpec()) {
    std::string error;
    EXPECT_TRUE(ValidateConfigValue(spec.key, spec.default_value, &error))
        << spec.key << ": " << error;
  }
}

TEST(NewtabConfig, ValidatesTypesRangesAndChoices) {
  std::string error;
  EXPECT_TRUE(ValidateConfigValue("style", Str("clock"), &error));
  EXPECT_FALSE(ValidateConfigValue("style", Str("fancy"), &error));
  EXPECT_EQ(error, "style: unknown value");
  EXPECT_FALSE(ValidateConfigValue("style", ConfigValue(true), &error));
  EXPECT_FALSE(ValidateConfigValue("search.rows", Int(0), &error));
  EXPECT_FALSE(ValidateConfigValue("search.rows", Int(5), &error));
  EXPECT_TRUE(ValidateConfigValue("search.rows", Int(4), &error));
  EXPECT_FALSE(ValidateConfigValue("search.rows", Str("3"), &error));
  EXPECT_FALSE(ValidateConfigValue("clock24h", Int(1), &error));
  EXPECT_TRUE(ValidateConfigValue("clock24h", ConfigValue(false), &error));
  EXPECT_FALSE(ValidateConfigValue("nope", ConfigValue(true), &error));
  EXPECT_EQ(error, "nope: unknown key");
  EXPECT_FALSE(ValidateConfigValue("search.background", Str("url(x)"), &error));
}

TEST(NewtabConfig, CleansGreetingName) {
  std::string error;
  auto v = ValidateConfigValue("greetingName", Str("  Ada\t\nLovelace \x01 "), &error);
  ASSERT_TRUE(v);
  EXPECT_EQ(std::get<std::string>(*v), "Ada Lovelace");
  // Capped at 40 code points.
  auto long_name = ValidateConfigValue("greetingName", ConfigValue(std::string(60, 'x')), &error);
  ASSERT_TRUE(long_name);
  EXPECT_EQ(std::get<std::string>(*long_name).size(), 40u);
  // Absurdly long input is refused instead of cleaned.
  EXPECT_FALSE(ValidateConfigValue("greetingName", ConfigValue(std::string(5000, 'x')), &error));
}

TEST(NewtabConfig, PatchIsAllOrNothing) {
  ConfigPatch good = {{"style", Str("minimal")}, {"clock.rows", Int(3)}};
  std::string error;
  EXPECT_TRUE(ValidatePatch(good, &error));
  ConfigPatch bad = {{"style", Str("minimal")}, {"clock.rows", Int(9)}};
  EXPECT_FALSE(ValidatePatch(bad, &error));
  EXPECT_EQ(error, "clock.rows: out of range");
  EXPECT_EQ(std::get<int64_t>(bad.at("clock.rows")), 9);  // Untouched.
}

TEST(NewtabConfig, MergeStoredSkipsUnknownAndInvalid) {
  const Config config = MergeStored({{"style", Str("clock")},
                                     {"search.rows", Int(99)},
                                     {"removed.key", ConfigValue(true)}});
  EXPECT_EQ(std::get<std::string>(config.at("style")), "clock");
  EXPECT_EQ(std::get<int64_t>(config.at("search.rows")), 2);
  EXPECT_EQ(config.count("removed.key"), 0u);
}

TEST(NewtabConfig, EncodeDecodeRoundTrip) {
  for (const auto& spec : ConfigSpec()) {
    const std::string text = EncodeConfigValue(spec.default_value);
    auto back = DecodeConfigValue(spec.key, text);
    ASSERT_TRUE(back) << spec.key;
    EXPECT_EQ(*back, spec.default_value) << spec.key;
  }
  EXPECT_FALSE(DecodeConfigValue("search.rows", "2x"));
  EXPECT_FALSE(DecodeConfigValue("search.rows", ""));
  EXPECT_FALSE(DecodeConfigValue("clock24h", "true"));
  EXPECT_FALSE(DecodeConfigValue("unknown", "1"));
}

TEST(NewtabConfig, CleanTextHandlesUtf8AndSpoofing) {
  // Multi-byte characters count as one code point each.
  EXPECT_EQ(CleanText("Ünïcödé", 3), "Ünï");
  EXPECT_EQ(CodePointCount("日本語"), 3u);
  // Invalid UTF-8 bytes and bidi overrides are dropped.
  EXPECT_EQ(CleanText("a\xff\xfe" "b", 10), "ab");
  EXPECT_EQ(CleanText("evil\xE2\x80\xAEgpj.exe", 40), "evilgpj.exe");
  // Overlong encoding of '/' is rejected.
  EXPECT_EQ(CleanText("a\xC0\xAF" "b", 10), "ab");
  // Truncation never leaves a trailing space.
  EXPECT_EQ(CleanText("ab cd", 3), "ab");
  EXPECT_EQ(CleanText("   ", 10), "");
}
