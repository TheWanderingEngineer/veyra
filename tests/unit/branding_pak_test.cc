#include "app/services/branding/pak_rebrand.h"

#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::branding {
namespace {

Pak Sample() {
  Pak pak;
  pak.entries = {{101, "Chromium"},
                 {475, "$1 - Chromium"},
                 {600, "Copyright 2026 The Chromium Authors. All rights reserved."},
                 {601, "$1 is made possible by the $2Chromium$3 open source project."},
                 {700, std::string("\x1f\x8b" "Chromium", 10)},
                 {800, "No brand here"},
                 {602, "Chromium is made possible by the <a href=\"$1\">Chromium</a> open source project."}};
  pak.aliases = {{102, 0}};
  return pak;
}

TEST(BrandingPak, RoundTripsVersion5) {
  const Pak pak = Sample();
  Pak back;
  ASSERT_TRUE(ParsePak(SerializePak(pak), back));
  ASSERT_EQ(back.entries.size(), pak.entries.size());
  for (size_t i = 0; i < pak.entries.size(); ++i) {
    EXPECT_EQ(back.entries[i].id, pak.entries[i].id);
    EXPECT_EQ(back.entries[i].data, pak.entries[i].data);
  }
  ASSERT_EQ(back.aliases.size(), 1u);
  EXPECT_EQ(back.aliases[0].id, 102);
  EXPECT_EQ(back.aliases[0].index, 0);
  EXPECT_EQ(back.encoding, 1);
}

TEST(BrandingPak, RejectsMalformed) {
  Pak out;
  EXPECT_FALSE(ParsePak("", out));
  EXPECT_FALSE(ParsePak(std::string("\x04\0\0\0", 4), out));
  std::string bytes = SerializePak(Sample());
  EXPECT_FALSE(ParsePak(std::string_view(bytes).substr(0, bytes.size() - 5), out));
}

TEST(BrandingPak, RenamesProductButKeepsCredits) {
  Pak pak = Sample();
  const auto skip = ProtectedIds(pak);
  EXPECT_EQ(skip, (std::set<uint16_t>{600, 601, 602}));
  EXPECT_EQ(Rebrand(pak, skip, /*english=*/true), 3);
  EXPECT_EQ(pak.entries[0].data, "Veyra");
  EXPECT_EQ(pak.entries[1].data, "$1 - Veyra");
  EXPECT_NE(pak.entries[2].data.find("The Chromium Authors"), std::string::npos);
  EXPECT_NE(pak.entries[3].data.find("Chromium$3 open source"), std::string::npos);
  EXPECT_EQ(pak.entries[4].data, std::string("\x1f\x8b" "Chromium", 10));  // compressed: untouched
  EXPECT_EQ(pak.entries[6].data, "Veyra is made possible by the <a href=\"$1\">Chromium</a> open source project.");
  EXPECT_EQ(Rebrand(pak, skip, true), 0);  // idempotent
}

TEST(BrandingPak, OtherLanguagesKeepCreditStrings) {
  Pak pak = Sample();
  const auto skip = ProtectedIds(pak);
  EXPECT_EQ(Rebrand(pak, skip, /*english=*/false), 2);
  EXPECT_EQ(pak.entries[6].data.rfind("Chromium is made possible", 0), 0u);
}

TEST(BrandingPak, LeavesUtf16PacksAlone) {
  Pak pak = Sample();
  pak.encoding = 2;
  EXPECT_EQ(Rebrand(pak, {}, true), 0);
}

}  // namespace
}  // namespace veyra::branding
