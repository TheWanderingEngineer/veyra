// Covers: THM-014 (color palettes: the pref appearance.palette is checked before it is stored or synced, and only its
// derived "p*" colors reach the pages). The colors themselves are derived and contrast checked in
// ui/src/lib/palette.ts (ui/tests/palette.test.mjs); these strings are what it writes for two presets.

#include "app/features/settings/core/palette_spec.h"

#include <string>

#include "app/features/settings/core/settings_schema.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::settings {
namespace {

constexpr char kAurora[] =
    "id=aurora;la=#0f766e;da=#6ee7d6;ga=#0f766e;gb=#4f46e5;gc=#9333ea;ang=135;gx=1;gs=1;i=45;pal=#0f766e;pol=#ffffff;"
    "pbl=#eff5f4;psl=#fdffff;prl=#fdffff;ptl=#fdffff;pfl=#009187;pgla=#0f766e;pglb=#4f46e5;pglc=#9333ea;pad=#6ee7d6;"
    "pod=#13121a;pbd=#0b1110;psd=#141b1a;prd=#1c2523;ptd=#222b29;pfd=#62e7d5;pgda=#6cc3ba;pgdb=#9da9ff;pgdc=#c398ff;"
    "pwa=#0f766e;pwb=#4f46e5;pwc=#9333ea;pang=38;pgx=1;pgs=1;pint=45";
constexpr char kOcean[] =
    "id=ocean;la=#0b63b6;da=#7cc0ff;ang=135;gx=0;gs=0;i=45;pal=#0b63b6;pol=#ffffff;pbl=#f0f4f9;psl=#fefeff;prl=#fefeff;"
    "ptl=#fefeff;pfl=#2d7bd1;pad=#7cc0ff;pod=#13121a;pbd=#0c1014;psd=#151a1f;prd=#1e2329;ptd=#242a2f;pfd=#90c9ff;pint=45";

TEST(PaletteSpec, PresetsParse) {
  auto aurora = ParsePalette(kAurora);
  ASSERT_TRUE(aurora);
  EXPECT_EQ(aurora->size(), 37u);
  EXPECT_EQ(aurora->front().first, "id");
  EXPECT_EQ(aurora->front().second, "aurora");
  ASSERT_TRUE(ParsePalette(kOcean));
  // The default palette.
  auto none = ParsePalette("");
  ASSERT_TRUE(none);
  EXPECT_TRUE(none->empty());
}

TEST(PaletteSpec, OnlyDerivedColorsBecomeAttributes) {
  const auto attrs = PaletteAttributes(kOcean);
  ASSERT_EQ(attrs.size(), 15u);
  for (const auto& [k, v] : attrs) EXPECT_EQ(k[0], 'p') << k;
  EXPECT_EQ(attrs.front().first, "pal");
  EXPECT_EQ(attrs.front().second, "#0b63b6");
  EXPECT_EQ(attrs.back().first, "pint");
  EXPECT_EQ(attrs.back().second, "45");
  EXPECT_TRUE(PaletteAttributes("").empty());
  EXPECT_TRUE(PaletteAttributes("pal=#000000").empty());  // Not a palette: no attributes at all.
}

TEST(PaletteSpec, BackgroundForTheStrip) {
  EXPECT_EQ(PaletteBackground(kOcean, false), 0xFFF0F4F9u);
  EXPECT_EQ(PaletteBackground(kOcean, true), 0xFF0C1014u);
  EXPECT_FALSE(PaletteBackground("", true));
  EXPECT_FALSE(PaletteBackground("garbage", false));
}

TEST(PaletteSpec, RejectsAnythingOff) {
  const std::string base = "la=#0b63b6;da=#7cc0ff;pal=#0b63b6;pad=#7cc0ff";
  EXPECT_TRUE(ParsePalette(base));
  for (const std::string& bad : {
           std::string("x"),
           std::string(";") + base,
           base + ";",
           base + ";;",
           base + ";pal=#000000",           // twice
           base + ";zzz=1",                 // unknown key
           base + ";pbl=#00000",            // short color
           base + ";pbl=#0000000",          // long color
           base + ";pbl=#ABCDEF",           // uppercase
           base + ";pbl=red",               // a name
           base + ";pbl=#00000g",           // not hex
           base + ";pint=101",              // out of range
           base + ";pint=-1",
           base + ";pint=07",               // leading zero
           base + ";pint=1000",
           base + ";ang=361",
           base + ";gx=2",
           base + ";id=Ocean",              // uppercase id
           base + ";id=a b",                // space
           base + ";id=" + std::string(25, 'a'),
           base + ";pbl=#000000\" onload=\"x",
           std::string("la=#0b63b6;da=#7cc0ff;pal=#0b63b6"),  // pad missing
           std::string("pal=#0b63b6;pad=#7cc0ff"),            // source missing
           std::string("=#000000;") + base,
           base + ";pbl",
       }) {
    EXPECT_FALSE(ParsePalette(bad)) << bad;
  }
  std::string big = base;
  while (big.size() <= kPaletteMaxBytes) big += ";id=x";
  EXPECT_FALSE(ParsePalette(big));
}

TEST(PaletteSpec, SettingsValidation) {
  ASSERT_NE(FindKeySpec(kPaletteKey), nullptr);
  EXPECT_TRUE(ValidateSetting(kPaletteKey, std::string(kAurora)).ok);
  EXPECT_TRUE(ValidateSetting(kPaletteKey, std::string()).ok);
  const Validation bad = ValidateSetting(kPaletteKey, std::string("pal=#000000"));
  EXPECT_FALSE(bad.ok);
  EXPECT_EQ(bad.error, "appearance.palette: not a valid palette");
  EXPECT_FALSE(ValidateSetting(kPaletteKey, int64_t{3}).ok);
  EXPECT_FALSE(ValidateSetting(kPaletteKey, true).ok);
}

}  // namespace
}  // namespace veyra::settings
