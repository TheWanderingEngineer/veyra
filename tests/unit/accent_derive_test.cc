// Covers: THM-004 (follow the system accent: the browser derives the palette's accent from the OS accent exactly as
// ui/src/lib/palette.ts would; the vectors below were computed by palette.ts derivePalette(systemSource(...))),
// THM-003 (OKLCH derivation), THM-005 (WCAG AA kept), THM-007 (a built-in theme keeps its neutrals; its pref string
// passes the browser's check).

#include "app/features/settings/core/accent_derive.h"

#include <string>
#include <utility>
#include <vector>

#include "app/features/settings/core/palette_spec.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::settings {
namespace {

struct Vector {
  const char* stored;  // The pref as the settings page wrote it (system accent #6b69d6 at the time).
  uint32_t os;         // The OS accent now.
  std::vector<std::pair<std::string, std::string>> want;
};

const std::vector<Vector>& Vectors() {
  static const std::vector<Vector> v = {
    {"id=system;la=#6b69d6;da=#a3a7ff;ang=135;gx=0;gs=0;i=45;pal=#6461ce;pol=#ffffff;pbl=#f3f3f9;psl=#fefeff;prl=#fefeff;ptl=#fefeff;pfl=#7776e5;pad=#a3a7ff;pod=#13121a;pbd=#0f0f14;psd=#18191f;prd=#222229;ptd=#28282f;pfd=#aeb2ff;pint=45",
     0x0078d4,
     {{"pal", "#0071c8"}, {"pad", "#71b6ff"}, {"pfl", "#2b89e2"}, {"pfd", "#84c0ff"}, {"pbl", "#f0f4f9"}, {"pbd", "#0d1014"}, {"psl", "#fefeff"}, {"psd", "#161a1f"}, {"prl", "#fefeff"}, {"prd", "#1e2329"}, {"ptl", "#fefeff"}, {"ptd", "#24292f"}}},
    {"id=system;la=#6b69d6;da=#a3a7ff;ang=135;gx=0;gs=0;i=45;pal=#6461ce;pol=#ffffff;pbl=#f3f3f9;psl=#fefeff;prl=#fefeff;ptl=#fefeff;pfl=#7776e5;pad=#a3a7ff;pod=#13121a;pbd=#0f0f14;psd=#18191f;prd=#222229;ptd=#28282f;pfd=#aeb2ff;pint=45",
     0xffb900,
     {{"pal", "#916800"}, {"pad", "#ffb909"}, {"pfl", "#aa7d1a"}, {"pfd", "#ffc24c"}, {"pbl", "#f6f3ee"}, {"pbd", "#120f0b"}, {"psl", "#fffefd"}, {"psd", "#1c1913"}, {"prl", "#fffefd"}, {"prd", "#26221c"}, {"ptl", "#fffefd"}, {"ptd", "#2c2822"}}},
    {"id=system;la=#6b69d6;da=#a3a7ff;ang=135;gx=0;gs=0;i=45;pal=#6461ce;pol=#ffffff;pbl=#f3f3f9;psl=#fefeff;prl=#fefeff;ptl=#fefeff;pfl=#7776e5;pad=#a3a7ff;pod=#13121a;pbd=#0f0f14;psd=#18191f;prd=#222229;ptd=#28282f;pfd=#aeb2ff;pint=45",
     0xe3008c,
     {{"pal", "#d40082"}, {"pad", "#ff80ba"}, {"pfl", "#e62891"}, {"pfd", "#ff93c2"}, {"pbl", "#f8f2f4"}, {"pbd", "#130e10"}, {"psl", "#fffefe"}, {"psd", "#1e171a"}, {"prl", "#fffefe"}, {"prd", "#282023"}, {"ptl", "#fffefe"}, {"ptd", "#2e2629"}}},
    {"id=system;la=#6b69d6;da=#a3a7ff;ang=135;gx=0;gs=0;i=45;pal=#6461ce;pol=#ffffff;pbl=#f3f3f9;psl=#fefeff;prl=#fefeff;ptl=#fefeff;pfl=#7776e5;pad=#a3a7ff;pod=#13121a;pbd=#0f0f14;psd=#18191f;prd=#222229;ptd=#28282f;pfd=#aeb2ff;pint=45",
     0x7a7574,
     {{"pal", "#736e6d"}, {"pad", "#b5b0af"}, {"pfl", "#8a8584"}, {"pfd", "#bfb9b8"}, {"pbl", "#f9f2f1"}, {"pbd", "#140e0d"}, {"psl", "#fffefe"}, {"psd", "#1f1816"}, {"prl", "#fffefe"}, {"prd", "#29211f"}, {"ptl", "#fffefe"}, {"ptd", "#2f2725"}}},
    {"id=system;la=#6b69d6;da=#a3a7ff;ang=135;gx=0;gs=0;i=45;pal=#6461ce;pol=#ffffff;pbl=#f3f3f9;psl=#fefeff;prl=#fefeff;ptl=#fefeff;pfl=#7776e5;pad=#a3a7ff;pod=#13121a;pbd=#0f0f14;psd=#18191f;prd=#222229;ptd=#28282f;pfd=#aeb2ff;pint=45",
     0xffffff,
     {{"pal", "#6f6f6f"}, {"pad", "#ffffff"}, {"pfl", "#868686"}, {"pfd", "#cecece"}, {"pbl", "#f8f2f3"}, {"pbd", "#140e10"}, {"psl", "#fffefe"}, {"psd", "#1e1719"}, {"prl", "#fffefe"}, {"prd", "#282022"}, {"ptl", "#fffefe"}, {"ptd", "#2e2629"}}},
    {"id=system;th=sandstone;la=#6b69d6;da=#a3a7ff;ang=135;gx=0;gs=0;i=30;pal=#615eca;pol=#ffffff;pbl=#f4eee6;psl=#fdfbf6;prl=#fffdf8;ptl=#fffdf8;pxl=#291e16;pyl=#67574c;pzl=#796a5e;pel=#c4281c;pul=#18763a;pvl=#9a5b00;pfl=#7776e5;pad=#a3a7ff;pod=#1f1913;pbd=#191511;psd=#231e19;prd=#2c2520;ptd=#332c25;pxd=#f2ece3;pyd=#c3b9ab;pzd=#9d9286;ped=#ff8f85;pud=#81c995;pvd=#e8b45c;pfd=#aeb2ff;pint=30;pbw=50",
     0x0078d4,
     {{"pal", "#006ec3"}, {"pad", "#71b6ff"}, {"pfl", "#2b87de"}, {"pfd", "#84c0ff"}, {"pbl", "#f4eee6"}, {"pbd", "#191511"}, {"psl", "#fdfbf6"}, {"psd", "#231e19"}, {"prl", "#fffdf8"}, {"prd", "#2c2520"}, {"ptl", "#fffdf8"}, {"ptd", "#332c25"}}},
    {"id=system;th=sandstone;la=#6b69d6;da=#a3a7ff;ang=135;gx=0;gs=0;i=30;pal=#615eca;pol=#ffffff;pbl=#f4eee6;psl=#fdfbf6;prl=#fffdf8;ptl=#fffdf8;pxl=#291e16;pyl=#67574c;pzl=#796a5e;pel=#c4281c;pul=#18763a;pvl=#9a5b00;pfl=#7776e5;pad=#a3a7ff;pod=#1f1913;pbd=#191511;psd=#231e19;prd=#2c2520;ptd=#332c25;pxd=#f2ece3;pyd=#c3b9ab;pzd=#9d9286;ped=#ff8f85;pud=#81c995;pvd=#e8b45c;pfd=#aeb2ff;pint=30;pbw=50",
     0xffb900,
     {{"pal", "#8d6500"}, {"pad", "#ffb909"}, {"pfl", "#a97c17"}, {"pfd", "#ffc24c"}, {"pbl", "#f4eee6"}, {"pbd", "#191511"}, {"psl", "#fdfbf6"}, {"psd", "#231e19"}, {"prl", "#fffdf8"}, {"prd", "#2c2520"}, {"ptl", "#fffdf8"}, {"ptd", "#332c25"}}},
    {"id=system;th=sandstone;la=#6b69d6;da=#a3a7ff;ang=135;gx=0;gs=0;i=30;pal=#615eca;pol=#ffffff;pbl=#f4eee6;psl=#fdfbf6;prl=#fffdf8;ptl=#fffdf8;pxl=#291e16;pyl=#67574c;pzl=#796a5e;pel=#c4281c;pul=#18763a;pvl=#9a5b00;pfl=#7776e5;pad=#a3a7ff;pod=#1f1913;pbd=#191511;psd=#231e19;prd=#2c2520;ptd=#332c25;pxd=#f2ece3;pyd=#c3b9ab;pzd=#9d9286;ped=#ff8f85;pud=#81c995;pvd=#e8b45c;pfd=#aeb2ff;pint=30;pbw=50",
     0xe3008c,
     {{"pal", "#cf007f"}, {"pad", "#ff80ba"}, {"pfl", "#e52c91"}, {"pfd", "#ff93c2"}, {"pbl", "#f4eee6"}, {"pbd", "#191511"}, {"psl", "#fdfbf6"}, {"psd", "#231e19"}, {"prl", "#fffdf8"}, {"prd", "#2c2520"}, {"ptl", "#fffdf8"}, {"ptd", "#332c25"}}},
    {"id=system;th=sandstone;la=#6b69d6;da=#a3a7ff;ang=135;gx=0;gs=0;i=30;pal=#615eca;pol=#ffffff;pbl=#f4eee6;psl=#fdfbf6;prl=#fffdf8;ptl=#fffdf8;pxl=#291e16;pyl=#67574c;pzl=#796a5e;pel=#c4281c;pul=#18763a;pvl=#9a5b00;pfl=#7776e5;pad=#a3a7ff;pod=#1f1913;pbd=#191511;psd=#231e19;prd=#2c2520;ptd=#332c25;pxd=#f2ece3;pyd=#c3b9ab;pzd=#9d9286;ped=#ff8f85;pud=#81c995;pvd=#e8b45c;pfd=#aeb2ff;pint=30;pbw=50",
     0x7a7574,
     {{"pal", "#706b6a"}, {"pad", "#b5b0af"}, {"pfl", "#888281"}, {"pfd", "#bfb9b8"}, {"pbl", "#f4eee6"}, {"pbd", "#191511"}, {"psl", "#fdfbf6"}, {"psd", "#231e19"}, {"prl", "#fffdf8"}, {"prd", "#2c2520"}, {"ptl", "#fffdf8"}, {"ptd", "#332c25"}}},
    {"id=system;th=sandstone;la=#6b69d6;da=#a3a7ff;ang=135;gx=0;gs=0;i=30;pal=#615eca;pol=#ffffff;pbl=#f4eee6;psl=#fdfbf6;prl=#fffdf8;ptl=#fffdf8;pxl=#291e16;pyl=#67574c;pzl=#796a5e;pel=#c4281c;pul=#18763a;pvl=#9a5b00;pfl=#7776e5;pad=#a3a7ff;pod=#1f1913;pbd=#191511;psd=#231e19;prd=#2c2520;ptd=#332c25;pxd=#f2ece3;pyd=#c3b9ab;pzd=#9d9286;ped=#ff8f85;pud=#81c995;pvd=#e8b45c;pfd=#aeb2ff;pint=30;pbw=50",
     0xffffff,
     {{"pal", "#6c6c6c"}, {"pad", "#ffffff"}, {"pfl", "#838383"}, {"pfd", "#cecece"}, {"pbl", "#f4eee6"}, {"pbd", "#191511"}, {"psl", "#fdfbf6"}, {"psd", "#231e19"}, {"prl", "#fffdf8"}, {"prd", "#2c2520"}, {"ptl", "#fffdf8"}, {"ptd", "#332c25"}}},
    {"id=system;th=onyx;la=#6b69d6;da=#a3a7ff;ang=135;gx=0;gs=0;i=30;pal=#6461ce;pol=#ffffff;pbl=#f4f4f4;psl=#ffffff;prl=#ffffff;ptl=#ffffff;pxl=#141414;pyl=#555555;pzl=#707070;pel=#c4281c;pul=#18763a;pvl=#9a5b00;pfl=#7776e5;pad=#a3a7ff;pod=#141414;pbd=#0d0d0d;psd=#161616;prd=#1f1f1f;ptd=#242424;pxd=#f0f0f0;pyd=#b4b4b4;pzd=#8c8c8c;ped=#ff8f85;pud=#81c995;pvd=#e8b45c;pfd=#aeb2ff;pint=30;pbw=60",
     0x0078d4,
     {{"pal", "#0071c8"}, {"pad", "#71b6ff"}, {"pfl", "#2b89e2"}, {"pfd", "#84c0ff"}, {"pbl", "#f4f4f4"}, {"pbd", "#0d0d0d"}, {"psl", "#ffffff"}, {"psd", "#161616"}, {"prl", "#ffffff"}, {"prd", "#1f1f1f"}, {"ptl", "#ffffff"}, {"ptd", "#242424"}}},
    {"id=system;th=onyx;la=#6b69d6;da=#a3a7ff;ang=135;gx=0;gs=0;i=30;pal=#6461ce;pol=#ffffff;pbl=#f4f4f4;psl=#ffffff;prl=#ffffff;ptl=#ffffff;pxl=#141414;pyl=#555555;pzl=#707070;pel=#c4281c;pul=#18763a;pvl=#9a5b00;pfl=#7776e5;pad=#a3a7ff;pod=#141414;pbd=#0d0d0d;psd=#161616;prd=#1f1f1f;ptd=#242424;pxd=#f0f0f0;pyd=#b4b4b4;pzd=#8c8c8c;ped=#ff8f85;pud=#81c995;pvd=#e8b45c;pfd=#aeb2ff;pint=30;pbw=60",
     0xffb900,
     {{"pal", "#916800"}, {"pad", "#ffb909"}, {"pfl", "#aa7d1a"}, {"pfd", "#ffc24c"}, {"pbl", "#f4f4f4"}, {"pbd", "#0d0d0d"}, {"psl", "#ffffff"}, {"psd", "#161616"}, {"prl", "#ffffff"}, {"prd", "#1f1f1f"}, {"ptl", "#ffffff"}, {"ptd", "#242424"}}},
    {"id=system;th=onyx;la=#6b69d6;da=#a3a7ff;ang=135;gx=0;gs=0;i=30;pal=#6461ce;pol=#ffffff;pbl=#f4f4f4;psl=#ffffff;prl=#ffffff;ptl=#ffffff;pxl=#141414;pyl=#555555;pzl=#707070;pel=#c4281c;pul=#18763a;pvl=#9a5b00;pfl=#7776e5;pad=#a3a7ff;pod=#141414;pbd=#0d0d0d;psd=#161616;prd=#1f1f1f;ptd=#242424;pxd=#f0f0f0;pyd=#b4b4b4;pzd=#8c8c8c;ped=#ff8f85;pud=#81c995;pvd=#e8b45c;pfd=#aeb2ff;pint=30;pbw=60",
     0xe3008c,
     {{"pal", "#d70084"}, {"pad", "#ff80ba"}, {"pfl", "#e72591"}, {"pfd", "#ff93c2"}, {"pbl", "#f4f4f4"}, {"pbd", "#0d0d0d"}, {"psl", "#ffffff"}, {"psd", "#161616"}, {"prl", "#ffffff"}, {"prd", "#1f1f1f"}, {"ptl", "#ffffff"}, {"ptd", "#242424"}}},
    {"id=system;th=onyx;la=#6b69d6;da=#a3a7ff;ang=135;gx=0;gs=0;i=30;pal=#6461ce;pol=#ffffff;pbl=#f4f4f4;psl=#ffffff;prl=#ffffff;ptl=#ffffff;pxl=#141414;pyl=#555555;pzl=#707070;pel=#c4281c;pul=#18763a;pvl=#9a5b00;pfl=#7776e5;pad=#a3a7ff;pod=#141414;pbd=#0d0d0d;psd=#161616;prd=#1f1f1f;ptd=#242424;pxd=#f0f0f0;pyd=#b4b4b4;pzd=#8c8c8c;ped=#ff8f85;pud=#81c995;pvd=#e8b45c;pfd=#aeb2ff;pint=30;pbw=60",
     0x7a7574,
     {{"pal", "#746f6e"}, {"pad", "#b5b0af"}, {"pfl", "#8a8584"}, {"pfd", "#bfb9b8"}, {"pbl", "#f4f4f4"}, {"pbd", "#0d0d0d"}, {"psl", "#ffffff"}, {"psd", "#161616"}, {"prl", "#ffffff"}, {"prd", "#1f1f1f"}, {"ptl", "#ffffff"}, {"ptd", "#242424"}}},
    {"id=system;th=onyx;la=#6b69d6;da=#a3a7ff;ang=135;gx=0;gs=0;i=30;pal=#6461ce;pol=#ffffff;pbl=#f4f4f4;psl=#ffffff;prl=#ffffff;ptl=#ffffff;pxl=#141414;pyl=#555555;pzl=#707070;pel=#c4281c;pul=#18763a;pvl=#9a5b00;pfl=#7776e5;pad=#a3a7ff;pod=#141414;pbd=#0d0d0d;psd=#161616;prd=#1f1f1f;ptd=#242424;pxd=#f0f0f0;pyd=#b4b4b4;pzd=#8c8c8c;ped=#ff8f85;pud=#81c995;pvd=#e8b45c;pfd=#aeb2ff;pint=30;pbw=60",
     0xffffff,
     {{"pal", "#707070"}, {"pad", "#ffffff"}, {"pfl", "#868686"}, {"pfd", "#cecece"}, {"pbl", "#f4f4f4"}, {"pbd", "#0d0d0d"}, {"psl", "#ffffff"}, {"psd", "#161616"}, {"prl", "#ffffff"}, {"prd", "#1f1f1f"}, {"ptl", "#ffffff"}, {"ptd", "#242424"}}},
    {"id=system;th=contrast;la=#6b69d6;da=#a3a7ff;ang=135;gx=0;gs=0;i=30;pal=#615eca;pol=#ffffff;pbl=#ffffff;psl=#ffffff;prl=#ffffff;ptl=#eeeeee;pxl=#000000;pyl=#353535;pzl=#484848;pel=#c4281c;pul=#18763a;pvl=#9a5b00;pfl=#7776e5;pad=#a3a7ff;pod=#000000;pbd=#000000;psd=#0b0b0b;prd=#141414;ptd=#222222;pxd=#ffffff;pyd=#dedede;pzd=#c4c4c4;ped=#ff8f85;pud=#81c995;pvd=#e8b45c;pfd=#aeb2ff;pint=30;pbw=220",
     0x0078d4,
     {{"pal", "#006ec3"}, {"pad", "#71b6ff"}, {"pfl", "#2b87de"}, {"pfd", "#84c0ff"}, {"pbl", "#ffffff"}, {"pbd", "#000000"}, {"psl", "#ffffff"}, {"psd", "#0b0b0b"}, {"prl", "#ffffff"}, {"prd", "#141414"}, {"ptl", "#eeeeee"}, {"ptd", "#222222"}}},
    {"id=system;th=contrast;la=#6b69d6;da=#a3a7ff;ang=135;gx=0;gs=0;i=30;pal=#615eca;pol=#ffffff;pbl=#ffffff;psl=#ffffff;prl=#ffffff;ptl=#eeeeee;pxl=#000000;pyl=#353535;pzl=#484848;pel=#c4281c;pul=#18763a;pvl=#9a5b00;pfl=#7776e5;pad=#a3a7ff;pod=#000000;pbd=#000000;psd=#0b0b0b;prd=#141414;ptd=#222222;pxd=#ffffff;pyd=#dedede;pzd=#c4c4c4;ped=#ff8f85;pud=#81c995;pvd=#e8b45c;pfd=#aeb2ff;pint=30;pbw=220",
     0xffb900,
     {{"pal", "#8d6500"}, {"pad", "#ffb909"}, {"pfl", "#a97c17"}, {"pfd", "#ffc24c"}, {"pbl", "#ffffff"}, {"pbd", "#000000"}, {"psl", "#ffffff"}, {"psd", "#0b0b0b"}, {"prl", "#ffffff"}, {"prd", "#141414"}, {"ptl", "#eeeeee"}, {"ptd", "#222222"}}},
    {"id=system;th=contrast;la=#6b69d6;da=#a3a7ff;ang=135;gx=0;gs=0;i=30;pal=#615eca;pol=#ffffff;pbl=#ffffff;psl=#ffffff;prl=#ffffff;ptl=#eeeeee;pxl=#000000;pyl=#353535;pzl=#484848;pel=#c4281c;pul=#18763a;pvl=#9a5b00;pfl=#7776e5;pad=#a3a7ff;pod=#000000;pbd=#000000;psd=#0b0b0b;prd=#141414;ptd=#222222;pxd=#ffffff;pyd=#dedede;pzd=#c4c4c4;ped=#ff8f85;pud=#81c995;pvd=#e8b45c;pfd=#aeb2ff;pint=30;pbw=220",
     0xe3008c,
     {{"pal", "#cf007f"}, {"pad", "#ff80ba"}, {"pfl", "#e52c91"}, {"pfd", "#ff93c2"}, {"pbl", "#ffffff"}, {"pbd", "#000000"}, {"psl", "#ffffff"}, {"psd", "#0b0b0b"}, {"prl", "#ffffff"}, {"prd", "#141414"}, {"ptl", "#eeeeee"}, {"ptd", "#222222"}}},
    {"id=system;th=contrast;la=#6b69d6;da=#a3a7ff;ang=135;gx=0;gs=0;i=30;pal=#615eca;pol=#ffffff;pbl=#ffffff;psl=#ffffff;prl=#ffffff;ptl=#eeeeee;pxl=#000000;pyl=#353535;pzl=#484848;pel=#c4281c;pul=#18763a;pvl=#9a5b00;pfl=#7776e5;pad=#a3a7ff;pod=#000000;pbd=#000000;psd=#0b0b0b;prd=#141414;ptd=#222222;pxd=#ffffff;pyd=#dedede;pzd=#c4c4c4;ped=#ff8f85;pud=#81c995;pvd=#e8b45c;pfd=#aeb2ff;pint=30;pbw=220",
     0x7a7574,
     {{"pal", "#706b6a"}, {"pad", "#b5b0af"}, {"pfl", "#888281"}, {"pfd", "#bfb9b8"}, {"pbl", "#ffffff"}, {"pbd", "#000000"}, {"psl", "#ffffff"}, {"psd", "#0b0b0b"}, {"prl", "#ffffff"}, {"prd", "#141414"}, {"ptl", "#eeeeee"}, {"ptd", "#222222"}}},
    {"id=system;th=contrast;la=#6b69d6;da=#a3a7ff;ang=135;gx=0;gs=0;i=30;pal=#615eca;pol=#ffffff;pbl=#ffffff;psl=#ffffff;prl=#ffffff;ptl=#eeeeee;pxl=#000000;pyl=#353535;pzl=#484848;pel=#c4281c;pul=#18763a;pvl=#9a5b00;pfl=#7776e5;pad=#a3a7ff;pod=#000000;pbd=#000000;psd=#0b0b0b;prd=#141414;ptd=#222222;pxd=#ffffff;pyd=#dedede;pzd=#c4c4c4;ped=#ff8f85;pud=#81c995;pvd=#e8b45c;pfd=#aeb2ff;pint=30;pbw=220",
     0xffffff,
     {{"pal", "#6c6c6c"}, {"pad", "#ffffff"}, {"pfl", "#838383"}, {"pfd", "#cecece"}, {"pbl", "#ffffff"}, {"pbd", "#000000"}, {"psl", "#ffffff"}, {"psd", "#0b0b0b"}, {"prl", "#ffffff"}, {"prd", "#141414"}, {"ptl", "#eeeeee"}, {"ptd", "#222222"}}},
  };
  return v;
}

std::string Get(const std::vector<std::pair<std::string, std::string>>& attrs, const std::string& key) {
  for (const auto& [k, v] : attrs) {
    if (k == key) return v;
  }
  return "";
}

TEST(AccentDerive, ColorMathMatchesPaletteTs) {
  EXPECT_EQ(FitContrast("#4b3fd1", {"#ffffff", "#f4f4f8"}, false), "#4b3fd1");
  EXPECT_EQ(FitContrast("#ffcc00", {"#ffffff"}, false), "#907200");
  EXPECT_EQ(FitContrast("#123456", {"#111016"}, true), "#5b7fa6");
  EXPECT_EQ(DarkAccentFor("#0078d4"), "#71b6ff");
  EXPECT_EQ(OklchToHex({0.7, 0.3, 140}), "#3abd00");
  for (const char* hex : {"#4b3fd1", "#a49bff", "#ffffff", "#000000", "#13121a", "#0b63b6", "#808080"}) {
    EXPECT_EQ(OklchToHex(*HexToOklch(hex)), hex);
  }
  EXPECT_NEAR(ContrastRatio("#000000", "#ffffff"), 21.0, 1e-9);
  EXPECT_FALSE(HexToOklch("#12345"));
  EXPECT_EQ(RgbHex(0x0078d4), "#0078d4");
}

TEST(AccentDerive, SystemAccentLikePaletteTs) {
  for (const Vector& v : Vectors()) {
    ASSERT_TRUE(ParsePalette(v.stored)) << v.stored;
    ASSERT_TRUE(FollowsSystemAccent(v.stored));
    const auto attrs = WithSystemAccent(v.stored, PaletteAttributes(v.stored), v.os);
    for (const auto& [k, want] : v.want) EXPECT_EQ(Get(attrs, k), want) << k << " for " << RgbHex(v.os) << " in " << v.stored;
    // AA kept: text on the accent, the accent as text on the window.
    for (const char k : {'l', 'd'}) {
      const std::string s(1, k);
      EXPECT_GE(ContrastRatio(Get(attrs, "pa" + s), Get(attrs, "po" + s)), 4.5);
      EXPECT_GE(ContrastRatio(Get(attrs, "pa" + s), Get(attrs, "pb" + s)), 4.5);
      EXPECT_GE(ContrastRatio(Get(attrs, "pf" + s), Get(attrs, "pb" + s)), 3.0);
    }
  }
}

TEST(AccentDerive, OnlyPalettesThatFollowTheSystem) {
  constexpr char kOcean[] =
      "id=ocean;la=#0b63b6;da=#7cc0ff;ang=135;gx=0;gs=0;i=45;pal=#0b63b6;pol=#ffffff;pbl=#f0f4f9;psl=#fefeff;prl=#fefeff;"
      "ptl=#fefeff;pfl=#2d7bd1;pad=#7cc0ff;pod=#13121a;pbd=#0c1014;psd=#151a1f;prd=#1e2329;ptd=#242a2f;pfd=#90c9ff;pint=45";
  EXPECT_FALSE(FollowsSystemAccent(kOcean));
  EXPECT_FALSE(FollowsSystemAccent(""));
  EXPECT_FALSE(FollowsSystemAccent("id=system"));  // Not a valid palette.
  const auto attrs = PaletteAttributes(kOcean);
  EXPECT_EQ(WithSystemAccent(kOcean, attrs, 0xff0000), attrs);
}

TEST(AccentDerive, ThemeStringsPassTheBrowsersCheck) {
  // ui/src/lib/palette.ts themePref("nightfall"): a built-in theme with its own accent (THM-007).
  constexpr char kNightfall[] =
      "id=theme;th=nightfall;la=#8b5500;da=#eec46e;ang=135;gx=0;gs=0;i=30;pal=#8b5500;pol=#ffffff;pbl=#eceff6;"
      "psl=#fafbff;prl=#fcfdff;ptl=#fcfdff;pxl=#141d36;pyl=#4c5670;pzl=#646d82;pel=#c4281c;pul=#18763a;pvl=#9a5b00;"
      "pfl=#a86b15;pad=#eec46e;pod=#141a2b;pbd=#090e1c;psd=#111727;prd=#1a2033;ptd=#1f2639;pxd=#e7ebf3;pyd=#aab5c8;"
      "pzd=#8691a7;ped=#ff8f85;pud=#81c995;pvd=#e8b45c;pfd=#f3c76c;pint=30;pbw=50";
  const auto entries = ParsePalette(kNightfall);
  ASSERT_TRUE(entries);
  EXPECT_EQ(Get(*entries, "th"), "nightfall");
  const auto attrs = PaletteAttributes(kNightfall);
  EXPECT_EQ(Get(attrs, "pxd"), "#e7ebf3");
  EXPECT_EQ(Get(attrs, "pbw"), "50");
  EXPECT_EQ(Get(attrs, "th"), "");  // The source keys never reach the page.
  EXPECT_FALSE(ParsePalette(std::string(kNightfall) + ";pbw=301"));
  EXPECT_FALSE(ParsePalette(std::string(kNightfall) + ";th=x"));  // Twice.
  ASSERT_TRUE(PaletteBackground(kNightfall, true));
  EXPECT_EQ(*PaletteBackground(kNightfall, true), 0xFF090E1Cu);
}

}  // namespace
}  // namespace veyra::settings
