// Covers: PG-001 (Back / Forward history menus: which steps they list and
// where a choice made from an older list jumps)

#include "app/core/tabs/nav_history.h"

#include "tests/gtest/include/gtest/gtest.h"

using veyra::tabs::NavEntry;
using veyra::tabs::NavStep;
using veyra::tabs::NavSteps;
using veyra::tabs::ResolveNavJump;

namespace {

std::vector<NavEntry> Entries(int n) {
  std::vector<NavEntry> out;
  for (int i = 0; i < n; ++i) out.push_back({"https://e.test/" + std::to_string(i), "Page " + std::to_string(i)});
  return out;
}

std::vector<int> Offsets(const std::vector<NavStep>& steps) {
  std::vector<int> out;
  for (const NavStep& s : steps) out.push_back(s.offset);
  return out;
}

}  // namespace

TEST(NavHistoryTest, BackStepsNearestFirst) {
  const auto entries = Entries(5);
  const auto steps = NavSteps(entries, 3, /*forward=*/false);
  EXPECT_EQ(Offsets(steps), (std::vector<int>{-1, -2, -3}));
  EXPECT_EQ(steps[0].url, "https://e.test/2");
  EXPECT_EQ(steps[0].title, "Page 2");
  EXPECT_EQ(steps[2].url, "https://e.test/0");
}

TEST(NavHistoryTest, ForwardSteps) {
  const auto entries = Entries(5);
  EXPECT_EQ(Offsets(NavSteps(entries, 1, /*forward=*/true)), (std::vector<int>{1, 2, 3}));
  EXPECT_TRUE(NavSteps(entries, 4, /*forward=*/true).empty());
  EXPECT_TRUE(NavSteps(entries, 0, /*forward=*/false).empty());
}

TEST(NavHistoryTest, LimitAndBadIndex) {
  const auto entries = Entries(40);
  const auto steps = NavSteps(entries, 39, /*forward=*/false);
  ASSERT_EQ(steps.size(), veyra::tabs::kNavMenuMaxSteps);
  EXPECT_EQ(steps.back().offset, -15);
  EXPECT_EQ(NavSteps(entries, 10, true, 2).size(), 2u);
  EXPECT_TRUE(NavSteps(entries, -1, false).empty());
  EXPECT_TRUE(NavSteps(entries, 40, false).empty());
  EXPECT_TRUE(NavSteps({}, 0, true).empty());
}

TEST(NavHistoryTest, JumpToTheListedEntry) {
  const auto entries = Entries(6);
  EXPECT_EQ(ResolveNavJump(entries, 4, -3, "https://e.test/1"), 1);
  EXPECT_EQ(ResolveNavJump(entries, 1, 2, "https://e.test/3"), 3);
}

TEST(NavHistoryTest, JumpAfterTheHistoryMoved) {
  // The menu was opened at index 4; the page then went back one step itself
  // (current 3): the chosen entry is found again by its URL.
  const auto entries = Entries(6);
  EXPECT_EQ(ResolveNavJump(entries, 3, -3, "https://e.test/1"), 1);
  // Only in the chosen direction.
  EXPECT_EQ(ResolveNavJump(entries, 3, 2, "https://e.test/1"), std::nullopt);
  // The same URL twice: the one nearest to where the menu pointed.
  std::vector<NavEntry> repeat = {{"a", ""}, {"b", ""}, {"a", ""}, {"c", ""}, {"d", ""}};
  EXPECT_EQ(ResolveNavJump(repeat, 4, -1, "a"), 2);  // index 3 is "c" now: nearest "a" to 3.
  EXPECT_EQ(ResolveNavJump(repeat, 4, -4, "a"), 0);
}

TEST(NavHistoryTest, RejectsNonsense) {
  const auto entries = Entries(4);
  EXPECT_EQ(ResolveNavJump(entries, 2, 0, "https://e.test/2"), std::nullopt);
  EXPECT_EQ(ResolveNavJump(entries, 2, -1, ""), std::nullopt);
  EXPECT_EQ(ResolveNavJump(entries, 2, -1, "https://elsewhere.test/"), std::nullopt);
  EXPECT_EQ(ResolveNavJump(entries, 9, -1, "https://e.test/1"), std::nullopt);
  EXPECT_EQ(ResolveNavJump(entries, 2, -5000, "https://e.test/0"), std::nullopt);
  EXPECT_EQ(ResolveNavJump({}, 0, -1, "x"), std::nullopt);
}

TEST(NavHistoryTest, LongUrlsAreCutAndStillJump) {
  auto entries = Entries(3);
  entries[0].url = "data:text/plain," + std::string(100000, 'x');
  const auto steps = NavSteps(entries, 2, /*forward=*/false, 15);
  ASSERT_EQ(steps.size(), 2u);
  EXPECT_EQ(steps[1].url.size(), veyra::tabs::kNavMaxUrl);
  EXPECT_EQ(ResolveNavJump(entries, 2, -2, steps[1].url), 0);
}
