// Covers: SYNC-011 (the sidebar's "other devices" section: the per-device folded state stored in
// the synctabs.sidebarFolded pref; app/features/synctabs/core/sidebar_state.h).

#include <string>

#include "app/features/synctabs/core/sidebar_state.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::synctabs {
namespace {

TEST(SyncTabsSidebar, DeviceIdsAreBase64UrlUpTo64Characters) {
  EXPECT_TRUE(IsDeviceId("Ab9-_x"));
  EXPECT_TRUE(IsDeviceId(std::string(64, 'a')));
  EXPECT_FALSE(IsDeviceId(""));
  EXPECT_FALSE(IsDeviceId(std::string(65, 'a')));
  EXPECT_FALSE(IsDeviceId("a,b"));
  EXPECT_FALSE(IsDeviceId("a:b"));
  EXPECT_FALSE(IsDeviceId("a b"));
  EXPECT_FALSE(IsDeviceId("a/b+c="));
}

TEST(SyncTabsSidebar, ParseSkipsMalformedEntriesAndKeepsTheLastValue) {
  const auto e = ParseFolded("aa:1,,bad,cc:2,dd:0,:1,aa:0,e e:1,ff:1:1,gg:1");
  ASSERT_EQ(e.size(), 3u);
  EXPECT_EQ(e[0].device_id, "dd");
  EXPECT_FALSE(e[0].folded);
  EXPECT_EQ(e[1].device_id, "aa");  // Moved to its last change.
  EXPECT_FALSE(e[1].folded);
  EXPECT_EQ(e[2].device_id, "gg");
  EXPECT_TRUE(e[2].folded);
  EXPECT_TRUE(ParseFolded("").empty());
  EXPECT_TRUE(ParseFolded(",,,").empty());
}

TEST(SyncTabsSidebar, WithFoldedAddsOrMovesTheDeviceToTheEnd) {
  std::string s = WithFolded("", "mac1", true);
  EXPECT_EQ(s, "mac1:1");
  s = WithFolded(s, "pc2", false);
  EXPECT_EQ(s, "mac1:1,pc2:0");
  s = WithFolded(s, "mac1", false);
  EXPECT_EQ(s, "pc2:0,mac1:0");
  // An invalid id changes nothing (the text is normalized).
  EXPECT_EQ(WithFolded("pc2:0,junk,mac1:0", "no,pe", true), "pc2:0,mac1:0");
}

TEST(SyncTabsSidebar, KeepsOnlyTheNewestEntries) {
  std::string s;
  for (size_t i = 0; i < kMaxFoldedEntries + 10; ++i) s = WithFolded(s, "d" + std::to_string(i), i % 2 == 0);
  const auto e = ParseFolded(s);
  ASSERT_EQ(e.size(), kMaxFoldedEntries);
  EXPECT_EQ(e.front().device_id, "d10");
  EXPECT_EQ(e.back().device_id, "d" + std::to_string(kMaxFoldedEntries + 9));
  EXPECT_EQ(SerializeFolded(e), s);
}

TEST(SyncTabsSidebar, HugeStoredTextIsBounded) {
  std::string s;
  for (int i = 0; i < 5000; ++i) s += "dev" + std::to_string(i) + ":1,";
  const auto e = ParseFolded(s);
  EXPECT_LE(e.size(), kMaxFoldedEntries);
  EXPECT_FALSE(e.empty());
}

}  // namespace
}  // namespace veyra::synctabs
