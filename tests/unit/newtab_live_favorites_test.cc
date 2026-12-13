// Covers: NTP-010 (favorite live backgrounds: kept apart from the downloaded files, merged mark by mark across devices)

#include "app/features/newtab/core/live_favorites.h"

#include <string>

#include "app/features/sync/collections/core/settings_sync.h"
#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::newtab;

TEST(NewtabLiveFavorites, ParseAndEncodeRoundTrip) {
  const FavoriteMarks marks = ParseFavorites("+snow@20 -rain-cat@10 +cozy-1@30");
  ASSERT_EQ(marks.size(), 3u);
  EXPECT_EQ(marks.at("snow"), (FavoriteMark{true, 20}));
  EXPECT_EQ(marks.at("rain-cat"), (FavoriteMark{false, 10}));
  // Canonical: sorted by id.
  EXPECT_EQ(EncodeFavorites(marks), "+cozy-1@30 -rain-cat@10 +snow@20");
  EXPECT_EQ(EncodeFavorites(ParseFavorites(EncodeFavorites(marks))), EncodeFavorites(marks));
  EXPECT_EQ(FavoriteIds(marks), (std::vector<std::string>{"cozy-1", "snow"}));
  EXPECT_EQ(EncodeFavorites({}), "");
}

TEST(NewtabLiveFavorites, ParseSkipsWhatIsMalformed) {
  const FavoriteMarks marks =
      ParseFavorites("  +ok@5  *bad@1 +Bad-Id@2 +no-time +neg@-4 +x@12z +@3 +long-" + std::string(40, 'a') +
                     "@1 +ok@3 -ok@5   +dup@1 -dup@2");
  ASSERT_EQ(marks.size(), 2u);
  EXPECT_EQ(marks.at("ok"), (FavoriteMark{true, 5}));  // a repeated id keeps its latest mark; at the same time "on" wins
  EXPECT_EQ(marks.at("dup"), (FavoriteMark{false, 2}));
  EXPECT_TRUE(ParseFavorites(std::string(100000, '+')).empty());
}

TEST(NewtabLiveFavorites, SetFavorite) {
  FavoriteMarks marks;
  EXPECT_FALSE(SetFavorite(marks, "rain-cat", false, 100));  // never marked: nothing to remove
  EXPECT_TRUE(SetFavorite(marks, "rain-cat", true, 100));
  EXPECT_FALSE(SetFavorite(marks, "rain-cat", true, 200));  // already
  EXPECT_FALSE(SetFavorite(marks, "Not Valid", true, 200));
  // A device whose clock runs behind: the change still comes after the previous mark.
  EXPECT_TRUE(SetFavorite(marks, "rain-cat", false, 50));
  EXPECT_EQ(marks.at("rain-cat"), (FavoriteMark{false, 101}));
  EXPECT_TRUE(FavoriteIds(marks).empty());
  EXPECT_EQ(EncodeFavorites(marks), "-rain-cat@101");  // the removal stays as a mark
}

TEST(NewtabLiveFavorites, MergeKeepsBothDevicesChanges) {
  // Both devices start from {a}; the laptop adds b and removes a, the desktop adds c, before either syncs.
  const FavoriteMarks base = ParseFavorites("+a@10");
  FavoriteMarks laptop = base, desktop = base;
  SetFavorite(laptop, "b", true, 20);
  SetFavorite(laptop, "a", false, 21);
  SetFavorite(desktop, "c", true, 15);
  const FavoriteMarks one = MergeFavorites(laptop, desktop);
  const FavoriteMarks two = MergeFavorites(desktop, laptop);
  EXPECT_EQ(one, two);  // the same result whichever side merges
  EXPECT_EQ(FavoriteIds(one), (std::vector<std::string>{"b", "c"}));
  // Merging again changes nothing (no endless writes between devices).
  EXPECT_EQ(MergeFavorites(one, laptop), one);
  EXPECT_EQ(EncodeFavorites(MergeFavorites(one, desktop)), EncodeFavorites(one));
  // The later change wins, also when it is a removal; at the same moment, "favorite" wins.
  EXPECT_FALSE(MergeFavorites(ParseFavorites("+x@5"), ParseFavorites("-x@6")).at("x").on);
  EXPECT_TRUE(MergeFavorites(ParseFavorites("+x@7"), ParseFavorites("-x@6")).at("x").on);
  EXPECT_TRUE(MergeFavorites(ParseFavorites("-x@6"), ParseFavorites("+x@6")).at("x").on);
}

TEST(NewtabLiveFavorites, CappedOldestRemovalsFirst) {
  FavoriteMarks marks;
  for (size_t i = 0; i < kMaxFavoriteMarks; ++i) {
    marks.emplace("r" + std::to_string(i), FavoriteMark{false, static_cast<int64_t>(1000 + i)});
  }
  marks.emplace("fav-old", FavoriteMark{true, 1});
  const FavoriteMarks capped = ParseFavorites(EncodeFavorites(marks));
  EXPECT_EQ(capped.size(), kMaxFavoriteMarks);
  EXPECT_TRUE(capped.count("fav-old"));  // a favorite outlives every removal
  EXPECT_FALSE(capped.count("r0"));      // the oldest removal went
  EXPECT_TRUE(capped.count("r1"));
}

TEST(NewtabLiveFavorites, SyncedPrefOnly) {
  EXPECT_TRUE(veyra::sync::IsSyncedSettingKey(kLiveFavoritesPref));
  EXPECT_FALSE(veyra::sync::IsSyncedSettingKey(kLiveFavoritesLocalPref));
}
