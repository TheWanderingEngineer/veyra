// Covers: WS-002 (the space list: ids, sanitizing, pref text round trip, add/update/move/remove, next/previous),
// TAB-013 (sorting by site/title/last used with pinned tabs and groups kept in place; the cleanup panel's and the
// automatic cleanup's selection rules: stale, duplicates, never pinned/playing/keep-awake/mirrored/active).

#include <cstring>
#include <string>
#include <vector>

#include "app/features/spaces/core/space_list.h"
#include "app/features/spaces/core/tab_tidy.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::spaces {
namespace {

auto Counter(uint8_t start) {
  return [n = start](uint8_t* out, size_t len) mutable {
    for (size_t i = 0; i < len; ++i) out[i] = n;
    ++n;
  };
}

// ------------------------------------------------------------------ list

TEST(SpaceList, IdsAndSanitizing) {
  EXPECT_TRUE(IsValidSpaceId("default"));
  EXPECT_TRUE(IsValidSpaceId(std::string(32, 'a')));
  EXPECT_FALSE(IsValidSpaceId(std::string(32, 'A')));
  EXPECT_FALSE(IsValidSpaceId(std::string(31, 'a')));
  EXPECT_FALSE(IsValidSpaceId(""));
  EXPECT_EQ(NewSpaceId(Counter(0xab)), "abababababababababababababababab");

  EXPECT_EQ(SanitizeSpaceName("  Work\tstuff\n "), "Work stuff");
  EXPECT_EQ(SanitizeSpaceName("\x01\x02"), "Space");
  EXPECT_EQ(SanitizeSpaceName(""), "Space");
  // 41 Arabic letters (2 bytes each): cut at 40 code points, never inside a letter. RTL text kept as is.
  std::string arabic;
  for (int i = 0; i < 41; ++i) arabic += "\xd8\xb9";
  EXPECT_EQ(SanitizeSpaceName(arabic).size(), 80u);

  EXPECT_EQ(SanitizeSpaceIcon(" \xf0\x9f\x93\x9a "), "\xf0\x9f\x93\x9a");  // books emoji, spaces gone
  EXPECT_EQ(SanitizeSpaceIcon("i:briefcase"), "i:briefcase");
  EXPECT_EQ(SanitizeSpaceIcon("i:Bad_Name"), "");
  EXPECT_LE(SanitizeSpaceIcon(std::string(50, 'x')).size(), kMaxIconBytes);

  EXPECT_EQ(SanitizeSpaceColor("green"), "green");
  EXPECT_EQ(SanitizeSpaceColor("#A0B1C2"), "#a0b1c2");
  EXPECT_EQ(SanitizeSpaceColor("magenta"), kDefaultColor);
  EXPECT_EQ(SanitizeSpaceColor("#12345"), kDefaultColor);
}

TEST(SpaceList, EmptyOrBrokenTextIsTheDefaultSpace) {
  EXPECT_EQ(DecodeSpaces(""), DefaultSpaces());
  EXPECT_EQ(DecodeSpaces("garbage"), DefaultSpaces());
  EXPECT_EQ(DecodeSpaces("v1\nnot\tenough\n"), DefaultSpaces());
  ASSERT_EQ(DefaultSpaces().size(), 1u);
  EXPECT_EQ(DefaultSpaces()[0].id, kDefaultSpaceId);
}

TEST(SpaceList, RoundTripAndOperations) {
  std::vector<Space> list = DefaultSpaces();
  std::string work, study;
  ASSERT_TRUE(AddSpace(list, "Work", "i:briefcase", "red", Counter(1), &work));
  ASSERT_TRUE(AddSpace(list, "\xd8\xaf\xd8\xb1\xd8\xa7\xd8\xb3\xd8\xa9", "\xf0\x9f\x93\x9a", "#334455", Counter(2), &study));
  ASSERT_EQ(list.size(), 3u);
  EXPECT_EQ(list[1].id, work);
  EXPECT_EQ(list[2].name, "\xd8\xaf\xd8\xb1\xd8\xa7\xd8\xb3\xd8\xa9");

  EXPECT_EQ(DecodeSpaces(EncodeSpaces(list)), list);

  EXPECT_TRUE(UpdateSpace(list, work, std::string("Job"), std::nullopt, std::string("purple")));
  EXPECT_EQ(FindSpace(list, work)->name, "Job");
  EXPECT_EQ(FindSpace(list, work)->icon, "i:briefcase");
  EXPECT_EQ(FindSpace(list, work)->color, "purple");
  EXPECT_TRUE(UpdateSpace(list, work, std::nullopt, std::string(""), std::nullopt));
  EXPECT_EQ(FindSpace(list, work)->icon, "");
  EXPECT_FALSE(UpdateSpace(list, "nope", std::string("x"), std::nullopt, std::nullopt));

  EXPECT_TRUE(MoveSpace(list, study, 0));
  EXPECT_EQ(list[0].id, study);
  EXPECT_EQ(list[1].id, kDefaultSpaceId);
  EXPECT_EQ(list[2].order, 2);
  EXPECT_EQ(DecodeSpaces(EncodeSpaces(list)), list);

  EXPECT_EQ(AdjacentSpace(list, study, 1), kDefaultSpaceId);
  EXPECT_EQ(AdjacentSpace(list, study, -1), work);  // wraps
  EXPECT_EQ(AdjacentSpace(list, work, 1), study);
  EXPECT_EQ(AdjacentSpace(list, "gone", 1), study);

  EXPECT_TRUE(RemoveSpace(list, study));
  EXPECT_TRUE(RemoveSpace(list, work));
  EXPECT_FALSE(RemoveSpace(list, kDefaultSpaceId));  // never the last one
  EXPECT_EQ(list.size(), 1u);
}

TEST(SpaceList, NormalizeDropsDuplicatesAndCapsAndSortsByOrderThenId) {
  std::vector<Space> in;
  in.push_back({std::string(32, 'b'), "B", "", "blue", 1});
  in.push_back({std::string(32, 'a'), "A", "", "blue", 1});
  in.push_back({std::string(32, 'a'), "A again", "", "blue", 0});
  in.push_back({"BAD", "Bad", "", "blue", 0});
  in.push_back({"default", "Home", "", "nope", 5});
  std::vector<Space> out = NormalizeSpaces(in);
  ASSERT_EQ(out.size(), 3u);
  EXPECT_EQ(out[0].name, "A again");  // order 0 first
  EXPECT_EQ(out[1].id, std::string(32, 'b'));  // order 1: "a" was already taken, then "b"
  EXPECT_EQ(out[2].color, kDefaultColor);

  std::vector<Space> many = DefaultSpaces();
  uint8_t seed = 1;
  for (int i = 0; i < 40; ++i) AddSpace(many, "S", "", "blue", Counter(seed++), nullptr);
  EXPECT_EQ(many.size(), kMaxSpaces);
}

// ------------------------------------------------------------------ sorting

TidyTab T(int id, std::string url, std::string title, int64_t used = 0) {
  TidyTab t;
  t.id = id;
  t.url = std::move(url);
  t.title = std::move(title);
  t.last_used_ms = used;
  return t;
}

TEST(TabTidy, SortSite) {
  EXPECT_EQ(SortSite("https://www.Example.com/a"), "example.com");
  EXPECT_EQ(SortSite("http://user@host.test:8080/x"), "host.test");
  EXPECT_EQ(SortSite("veyra://newtab"), "newtab");
  EXPECT_EQ(SortSite("about:blank"), "about:blank");
}

TEST(TabTidy, SortKeepsPinnedFirstAndGroupsTogether) {
  std::vector<TidyTab> tabs;
  tabs.push_back(T(1, "https://z.test/", "Zed", 10));
  tabs.back().pinned = true;
  tabs.push_back(T(2, "https://a.test/", "Alpha", 20));
  tabs.back().pinned = true;
  tabs.push_back(T(3, "https://m.test/2", "b", 30));
  tabs.back().group = 7;
  tabs.push_back(T(4, "https://c.test/", "a", 40));
  tabs.back().group = 7;
  tabs.push_back(T(5, "https://www.b.test/", "Yak", 50));
  tabs.push_back(T(6, "https://a.test/x", "Xylo", 60));
  tabs.push_back(T(7, "https://b.test/", "apple", 70));

  // Pinned stay [1,2]; group 7 sorted inside; loose tabs by site (a, b, b: title order inside b).
  EXPECT_EQ(SortedOrder(tabs, SortMode::kSite), (std::vector<int>{1, 2, 4, 3, 6, 7, 5}));
  EXPECT_EQ(SortedOrder(tabs, SortMode::kTitle), (std::vector<int>{1, 2, 4, 3, 7, 6, 5}));
  tabs[4].active = true;  // the active tab counts as used now
  EXPECT_EQ(SortedOrder(tabs, SortMode::kLastUsed), (std::vector<int>{1, 2, 4, 3, 5, 7, 6}));

  EXPECT_EQ(AutoCloseDays("7d"), 7);
  EXPECT_EQ(AutoCloseDays("30d"), 30);
  EXPECT_EQ(AutoCloseDays("off"), 0);
  EXPECT_EQ(AutoCloseDays("8d"), 0);
  for (std::string_view c : kAutoCloseChoices) EXPECT_EQ(AutoCloseDays(c) == 0, c == kAutoCloseOff);

  SortMode m;
  EXPECT_TRUE(ParseSortMode("lastUsed", &m));
  EXPECT_EQ(m, SortMode::kLastUsed);
  EXPECT_FALSE(ParseSortMode("size", &m));
}

TEST(TabTidy, SortIsStableForTies) {
  std::vector<TidyTab> tabs = {T(1, "https://a.test/1", "same"), T(2, "https://a.test/2", "same"),
                               T(3, "https://a.test/3", "same")};
  EXPECT_EQ(SortedOrder(tabs, SortMode::kSite), (std::vector<int>{1, 2, 3}));
  EXPECT_EQ(SortedOrder(tabs, SortMode::kLastUsed), (std::vector<int>{1, 2, 3}));
}

// ------------------------------------------------------------------ cleanup

TEST(TabTidy, CleanupOffersStaleAndDuplicatesButNeverProtectedTabs) {
  const int64_t now = 1'800'000'000'000;
  const int64_t old = now - 8 * kDayMs;
  std::vector<TidyTab> tabs;
  tabs.push_back(T(1, "https://old.test/", "Old", old));                      // stale
  tabs.push_back(T(2, "https://fresh.test/", "Fresh", now - kDayMs / 2));          // kept
  tabs.push_back(T(3, "https://pinned.test/", "Pinned", old));
  tabs.back().pinned = true;
  tabs.push_back(T(4, "https://audio.test/", "Audio", old));
  tabs.back().audible = true;
  tabs.push_back(T(5, "https://awake.test/", "Awake", old));
  tabs.back().keep_awake = true;
  tabs.push_back(T(6, "https://mirror.test/", "Mirror", old));
  tabs.back().mirrored = true;
  tabs.push_back(T(7, "https://dup.test/page#a", "Dup old copy", now - 3 * kDayMs));  // duplicate
  tabs.push_back(T(8, "https://DUP.test/page/", "Dup newest copy", now - 1000));      // kept copy
  tabs.push_back(T(9, "veyra://newtab/", "New tab", old));                             // NTP: never
  tabs.back().new_tab_page = true;
  tabs.push_back(T(10, "https://active.test/", "Active", old));
  tabs.back().active = true;
  tabs.push_back(T(11, "https://unknown.test/", "Unknown", 0));  // never seen used: not stale
  tabs.push_back(T(12, "https://ghost.test/", "Ghost", old));
  tabs.back().ghost = true;

  std::vector<CleanupCandidate> c = CleanupCandidates(tabs, now, 7);
  ASSERT_EQ(c.size(), 2u);
  EXPECT_EQ(c[0].id, 1);
  EXPECT_TRUE(c[0].stale);
  EXPECT_FALSE(c[0].duplicate);
  EXPECT_EQ(c[0].idle_ms, 8 * kDayMs);
  EXPECT_EQ(c[1].id, 7);
  EXPECT_TRUE(c[1].duplicate);
  EXPECT_FALSE(c[1].stale);

  // A shorter limit makes the 3-day-old copy stale too; the automatic cleanup never closes duplicates by
  // themselves.
  c = CleanupCandidates(tabs, now, 2);
  ASSERT_EQ(c.size(), 2u);
  EXPECT_TRUE(c[1].stale && c[1].duplicate);
  EXPECT_EQ(AutoCloseIds(tabs, now, 7), (std::vector<int>{1}));
  EXPECT_EQ(AutoCloseIds(tabs, now, 2), (std::vector<int>{1, 7}));
  // Days are clamped: 0 means 1 day.
  EXPECT_EQ(AutoCloseIds(tabs, now, 0), (std::vector<int>{1, 7}));
}

TEST(TabTidy, DuplicateOfAProtectedTabIsOffered) {
  const int64_t now = 1'800'000'000'000;
  std::vector<TidyTab> tabs;
  tabs.push_back(T(1, "https://x.test/", "Pinned copy", now - 10 * kDayMs));
  tabs.back().pinned = true;
  tabs.push_back(T(2, "https://x.test/", "Loose copy", now - 1000));
  std::vector<CleanupCandidate> c = CleanupCandidates(tabs, now, 7);
  ASSERT_EQ(c.size(), 1u);
  EXPECT_EQ(c[0].id, 2);
  EXPECT_TRUE(c[0].duplicate);
}

}  // namespace
}  // namespace veyra::spaces
