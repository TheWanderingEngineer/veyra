// Covers: NTP-003 (styles and tweaks), NTP-004 (widget toggle), NTP-008 (the six layouts of round 37 and their options),
// NTP-009 (clock faces)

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

TEST(NewtabConfig, NewLayoutsAndClockFaces) {
  std::string error;
  for (const char* layout : {"search", "minimal", "clock", "pomodoro", "dashboard", "zen", "split", "agenda", "cinema"}) {
    EXPECT_TRUE(ValidateConfigValue("style", Str(layout), &error)) << layout;
    // Every layout has its own background, which takes presets, the image and live clips.
    const std::string bg = std::string(layout) + ".background";
    EXPECT_TRUE(IsBackgroundKey(bg)) << bg;
    EXPECT_TRUE(ValidateConfigValue(bg, Str("aurora"), &error)) << bg;
    EXPECT_TRUE(ValidateConfigValue(bg, Str("image"), &error)) << bg;
    EXPECT_TRUE(ValidateConfigValue(bg, Str("live:rain-cat"), &error)) << bg;
    EXPECT_FALSE(ValidateConfigValue(bg, Str("live:Bad Id"), &error)) << bg;
  }
  EXPECT_EQ(LayoutIds().size(), 9u);
  EXPECT_FALSE(IsBackgroundKey("style"));
  EXPECT_FALSE(IsBackgroundKey("zen.time"));
  EXPECT_FALSE(ValidateConfigValue("style", Str("focus"), &error));  // "focus" is the note's group, not a layout
  for (const char* face : {"default", "stack", "bold", "flip", "terminal", "soft", "minimal", "classic", "railway",
                           "ring", "glass"}) {
    EXPECT_TRUE(ValidateConfigValue("clockFace", Str(face), &error)) << face;
  }
  EXPECT_FALSE(ValidateConfigValue("clockFace", Str("sundial"), &error));
  EXPECT_FALSE(ValidateConfigValue("clockDate", Str("yes"), &error));
  // Layout options: ranges and choices.
  EXPECT_TRUE(ValidateConfigValue("pomodoro.minutes", Int(50), &error));
  EXPECT_FALSE(ValidateConfigValue("pomodoro.minutes", Int(4), &error));
  EXPECT_FALSE(ValidateConfigValue("pomodoro.minutes", Int(121), &error));
  EXPECT_TRUE(ValidateConfigValue("pomodoro.breakMinutes", Int(15), &error));
  EXPECT_FALSE(ValidateConfigValue("pomodoro.breakMinutes", Int(0), &error));
  EXPECT_TRUE(ValidateConfigValue("pomodoro.until", Int(2147483647), &error));
  EXPECT_FALSE(ValidateConfigValue("pomodoro.until", Int(-1), &error));
  EXPECT_TRUE(ValidateConfigValue("pomodoro.phase", Str("break"), &error));
  EXPECT_FALSE(ValidateConfigValue("pomodoro.phase", Str("nap"), &error));
  EXPECT_TRUE(ValidateConfigValue("split.rows", Int(4), &error));
  EXPECT_FALSE(ValidateConfigValue("split.rows", Int(5), &error));
  EXPECT_TRUE(ValidateConfigValue("cinema.bar", Str("top"), &error));
  EXPECT_FALSE(ValidateConfigValue("cinema.bar", Str("left"), &error));
  EXPECT_TRUE(ValidateConfigValue("zen.search", ConfigValue(false), &error));
  EXPECT_FALSE(ValidateConfigValue("dashboard.greeting", Int(1), &error));
}

TEST(NewtabConfig, NewKeysDefaults) {
  const Config config = DefaultConfig();
  EXPECT_EQ(std::get<std::string>(config.at("clockFace")), "default");
  EXPECT_TRUE(std::get<bool>(config.at("clockDate")));
  EXPECT_EQ(std::get<int64_t>(config.at("pomodoro.minutes")), 25);
  EXPECT_EQ(std::get<int64_t>(config.at("pomodoro.until")), 0);
  EXPECT_EQ(std::get<std::string>(config.at("zen.background")), "clouds");
  EXPECT_EQ(std::get<int64_t>(config.at("split.rows")), 3);
  EXPECT_EQ(std::get<std::string>(config.at("agenda.note")), "");
  EXPECT_EQ(std::get<std::string>(config.at("cinema.bar")), "bottom");
}

TEST(NewtabConfig, OlderAndNewerProfilesLoad) {
  // A profile saved by 0.3.6 (only the old keys): every new key takes its default, the old ones are kept.
  const Config old = MergeStored({{"style", Str("clock")}, {"clock.seconds", ConfigValue(true)},
                                  {"clock.background", Str("live:rain-cat")}});
  EXPECT_EQ(std::get<std::string>(old.at("style")), "clock");
  EXPECT_TRUE(std::get<bool>(old.at("clock.seconds")));
  EXPECT_EQ(std::get<std::string>(old.at("clockFace")), "default");
  EXPECT_EQ(std::get<std::string>(old.at("dashboard.background")), "graphite");
  EXPECT_EQ(old.size(), ConfigSpec().size());
  // A value from a newer build (a layout or face this one does not know) falls back to the default.
  const Config newer = MergeStored({{"style", Str("hologram")}, {"clockFace", Str("sundial")},
                                    {"zen.time", ConfigValue(false)}, {"zen.future", ConfigValue(true)}});
  EXPECT_EQ(std::get<std::string>(newer.at("style")), "search");
  EXPECT_EQ(std::get<std::string>(newer.at("clockFace")), "default");
  EXPECT_FALSE(std::get<bool>(newer.at("zen.time")));
  EXPECT_EQ(newer.count("zen.future"), 0u);
}

TEST(NewtabConfig, AgendaNoteKeepsLines) {
  std::string error;
  auto v = ValidateConfigValue("agenda.note", Str("\n\n  Buy milk  \r\n\tCall Ada\n\n\n\nShip 0.3.7 \x01\n\n"), &error);
  ASSERT_TRUE(v);
  EXPECT_EQ(std::get<std::string>(*v), "  Buy milk\n Call Ada\n\nShip 0.3.7");
  EXPECT_EQ(CleanNote("a\xE2\x80\xAE" "b\xE2\x80\xA8" "c", 10), "ab\nc");  // bidi dropped, U+2028 a line break
  // Capped at 400 code points, line breaks included; never ends in a break.
  EXPECT_EQ(CleanNote("ab\ncd", 3), "ab");
  EXPECT_EQ(CodePointCount(CleanNote(std::string(900, 'x'), 400)), 400u);
  auto long_note = ValidateConfigValue("agenda.note", ConfigValue(std::string(1200, 'y')), &error);
  ASSERT_TRUE(long_note);
  EXPECT_EQ(std::get<std::string>(*long_note).size(), 400u);
  EXPECT_FALSE(ValidateConfigValue("agenda.note", ConfigValue(std::string(5000, 'y')), &error));
  // Other text keys still fold line breaks.
  auto focus = ValidateConfigValue("focus.text", Str("a\nb"), &error);
  ASSERT_TRUE(focus);
  EXPECT_EQ(std::get<std::string>(*focus), "a b");
}
