// Covers: PRF-001 (safe profile directories), PRF-003 (name/color/avatar validation)

#include <set>
#include <string>

#include "app/services/profiles/profile_store.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::profiles {
namespace {

TEST(ProfilesNames, NormalizeName) {
  EXPECT_EQ(NormalizeName("  Work \t"), "Work");
  EXPECT_EQ(NormalizeName("Ünïcødé 名前"), "Ünïcødé 名前");
  EXPECT_FALSE(NormalizeName(""));
  EXPECT_FALSE(NormalizeName("   "));
  EXPECT_FALSE(NormalizeName("a\nb"));
  EXPECT_FALSE(NormalizeName("a\x7f"));
  EXPECT_FALSE(NormalizeName("bad \xC3\x28 utf8"));
  EXPECT_FALSE(NormalizeName("\xC0\xAF"));  // Overlong '/'.
  EXPECT_TRUE(NormalizeName(std::string(40, 'x')));
  EXPECT_FALSE(NormalizeName(std::string(41, 'x')));
  // 40 code points but 160 bytes.
  std::string wide;
  for (int i = 0; i < 40; ++i) wide += "\xF0\x9F\x98\x80";
  EXPECT_FALSE(NormalizeName(wide));
}

TEST(ProfilesNames, Colors) {
  for (std::string_view c : kColorIds) EXPECT_TRUE(IsValidColor(c));
  EXPECT_FALSE(IsValidColor(""));
  EXPECT_FALSE(IsValidColor("Indigo"));
  EXPECT_FALSE(IsValidColor("#ff0000"));
}

TEST(ProfilesNames, Avatars) {
  EXPECT_TRUE(IsValidAvatar(""));
  EXPECT_TRUE(IsValidAvatar("\xF0\x9F\x98\x80"));          // 😀
  EXPECT_TRUE(IsValidAvatar("\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x92\xBB"));  // 👩‍💻
  EXPECT_TRUE(IsValidAvatar("\xE2\x9D\xA4\xEF\xB8\x8F"));  // ❤️
  EXPECT_TRUE(IsValidAvatar("1\xEF\xB8\x8F\xE2\x83\xA3"));  // 1️⃣
  EXPECT_FALSE(IsValidAvatar("A"));
  EXPECT_FALSE(IsValidAvatar("1"));
  EXPECT_FALSE(IsValidAvatar("\xC3\xA9"));                  // é
  EXPECT_FALSE(IsValidAvatar("\xF0\x9F\x98\x80 "));
  EXPECT_FALSE(IsValidAvatar("<\xF0\x9F\x98\x80>"));
  EXPECT_FALSE(IsValidAvatar("\xF0\x9F\x98"));              // Truncated.
  std::string many;
  for (int i = 0; i < 9; ++i) many += "\xE2\x98\x85";      // ★ x9
  EXPECT_FALSE(IsValidAvatar(many));
}

TEST(ProfilesNames, DirectoryNamesAreSafe) {
  auto none = [](const std::string&) { return false; };
  EXPECT_EQ(MakeDirectoryName("Work", none), "Profile-work");
  EXPECT_EQ(MakeDirectoryName("My Personal  Stuff!", none), "Profile-my-personal-stuff");
  EXPECT_EQ(MakeDirectoryName("../../Windows", none), "Profile-windows");
  EXPECT_EQ(MakeDirectoryName("C:\\evil", none), "Profile-c-evil");
  EXPECT_EQ(MakeDirectoryName("CON", none), "Profile-con");
  EXPECT_EQ(MakeDirectoryName("名前", none), "Profile-profile");
  EXPECT_EQ(MakeDirectoryName("", none), "Profile-profile");
  const std::string longest = MakeDirectoryName(std::string(100, 'a'), none);
  EXPECT_LE(longest.size(), 8u + 24u);
  for (const std::string& n : {MakeDirectoryName("a/b\\c:d*e?f\"g<h>i|j", none),
                               MakeDirectoryName(". .", none)}) {
    for (char c : n) {
      EXPECT_TRUE((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' ||
                  (c >= 'A' && c <= 'Z'))
          << n;
    }
  }
}

TEST(ProfilesNames, DirectoryNamesAreUnique) {
  std::set<std::string> used = {"Profile-work", "Profile-work-2"};
  auto taken = [&](const std::string& c) { return used.count(c) > 0; };
  EXPECT_EQ(MakeDirectoryName("work", taken), "Profile-work-3");
  EXPECT_EQ(MakeDirectoryName("Home", taken), "Profile-home");
}

}  // namespace
}  // namespace veyra::profiles
