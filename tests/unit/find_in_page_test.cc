// Covers: PG-002 (find in page on Alloy-style tabs: per-tab state, the match
// counter, the search requests, prefill from a selection, the bar's place).

#include "app/core/find_in_page.h"

#include <string>

#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::find_in_page {
namespace {

TEST(FindInPage, EveryTabHasItsOwnState) {
  Session s;
  EXPECT_EQ(s.Get(1), nullptr);
  TabFind& a = s.Ensure(1);
  a.open = true;
  SetText(a, "veyra");
  TabFind& b = s.Ensure(2);
  EXPECT_FALSE(b.open);
  EXPECT_EQ(b.text, "");
  ASSERT_NE(s.Get(1), nullptr);
  EXPECT_EQ(s.Get(1)->text, "veyra");
  EXPECT_TRUE(s.Get(1)->open);
  // Closing a tab drops its state; the other tab keeps its own.
  s.Erase(1);
  EXPECT_EQ(s.Get(1), nullptr);
  EXPECT_NE(s.Get(2), nullptr);
  EXPECT_EQ(s.size(), 1u);
}

TEST(FindInPage, CounterText) {
  TabFind f;
  EXPECT_EQ(CounterText(f), "");  // No text.
  EXPECT_TRUE(SetText(f, "veyra"));
  EXPECT_EQ(CounterText(f), "");  // No search yet.
  NoteSearch(f, "veyra");
  EXPECT_EQ(CounterText(f), "");  // No result yet.
  EXPECT_FALSE(CounterWarns(f));
  EXPECT_TRUE(ApplyResult(f, 1, 12, 3, {}));
  EXPECT_EQ(CounterText(f), "3/12");
  EXPECT_FALSE(CounterWarns(f));
  EXPECT_TRUE(ApplyResult(f, 2, 0, 0, {}));
  EXPECT_EQ(CounterText(f), "0/0");
  EXPECT_TRUE(CounterWarns(f));
  // An ordinal above the count is clamped; "unchanged" (-1) keeps the old one.
  EXPECT_TRUE(ApplyResult(f, 3, 5, 9, {}));
  EXPECT_EQ(CounterText(f), "5/5");
  EXPECT_TRUE(ApplyResult(f, 4, -1, 2, {}));
  EXPECT_EQ(CounterText(f), "2/5");
  EXPECT_TRUE(ApplyResult(f, 5, 7, -1, {}));
  EXPECT_EQ(CounterText(f), "2/7");
}

TEST(FindInPage, StaleAndStrayResultsAreIgnored) {
  TabFind f;
  EXPECT_FALSE(ApplyResult(f, 1, 4, 1, {}));  // No search running.
  SetText(f, "a");
  NoteSearch(f, "a");
  EXPECT_TRUE(ApplyResult(f, 7, 4, 1, {}));
  EXPECT_FALSE(ApplyResult(f, 6, 9, 9, {}));  // An older request.
  EXPECT_EQ(CounterText(f), "1/4");
  EXPECT_TRUE(ApplyResult(f, 7, 4, 2, {}));  // Same request, later update.
  EXPECT_EQ(CounterText(f), "2/4");
}

TEST(FindInPage, TypingStartsNewSearchesAndEmptyStops) {
  TabFind f;
  EXPECT_TRUE(SetText(f, "v"));
  NoteSearch(f, "v");
  ApplyResult(f, 1, 9, 1, {});
  EXPECT_TRUE(SetText(f, "ve"));
  EXPECT_EQ(CounterText(f), "");  // The old count is gone.
  EXPECT_EQ(f.searched, "");
  auto r = StepRequest(f, true);
  ASSERT_TRUE(r);
  EXPECT_FALSE(r->find_next);  // A new search for "ve".
  EXPECT_FALSE(SetText(f, ""));
  EXPECT_FALSE(StepRequest(f, true));
}

TEST(FindInPage, StepRequests) {
  TabFind f;
  SetText(f, "veyra");
  NoteSearch(f, "veyra");
  ApplyResult(f, 1, 5, 1, {});
  auto next = StepRequest(f, true);
  ASSERT_TRUE(next);
  EXPECT_EQ(next->text, "veyra");
  EXPECT_TRUE(next->forward);
  EXPECT_TRUE(next->find_next);
  auto prev = StepRequest(f, false);
  ASSERT_TRUE(prev);
  EXPECT_FALSE(prev->forward);
  EXPECT_TRUE(prev->find_next);
  // A new page (or a closed bar) ends the search: the next step starts over
  // with the kept text.
  ResetResults(f);
  EXPECT_EQ(f.text, "veyra");
  EXPECT_EQ(CounterText(f), "");
  auto again = StepRequest(f, true);
  ASSERT_TRUE(again);
  EXPECT_FALSE(again->find_next);
}

TEST(FindInPage, NoteSearchKeepsResultsOfTheSameText) {
  TabFind f;
  SetText(f, "x");
  NoteSearch(f, "x");
  ApplyResult(f, 1, 3, 1, {});
  NoteSearch(f, "x");  // Find next: the counter stays until the new result.
  EXPECT_EQ(CounterText(f), "1/3");
}

TEST(FindInPage, PrefillFromSelection) {
  EXPECT_EQ(PrefillFromSelection(""), "");
  EXPECT_EQ(PrefillFromSelection("   \n\t "), "");
  EXPECT_EQ(PrefillFromSelection("  Veyra  "), "Veyra");
  EXPECT_EQ(PrefillFromSelection("first line\nsecond line"), "first line");
  EXPECT_EQ(PrefillFromSelection("\n\n  second\r\nthird"), "second");
  EXPECT_EQ(PrefillFromSelection("a\tb"), "a b");
}

TEST(FindInPage, CleanTextCutsLongTextOnACharacterBoundary) {
  const std::string euro = "\xE2\x82\xAC";  // 3 bytes.
  std::string text(kMaxTextBytes - 1, 'a');
  text += euro;  // Would end inside the euro sign.
  const std::string clean = CleanText(text);
  EXPECT_EQ(clean, std::string(kMaxTextBytes - 1, 'a'));
  std::string fits(kMaxTextBytes - 3, 'a');
  fits += euro + "zz";
  EXPECT_EQ(CleanText(fits), std::string(kMaxTextBytes - 3, 'a') + euro);
  EXPECT_EQ(CleanText("a\x01" "b\x7f"), "a b ");
}

TEST(FindInPage, BarBoundsTopRight) {
  const window::Rect area{200, 50, 1000, 700};
  const window::Rect bar = BarBounds(area, 1.0f, {});
  EXPECT_EQ(bar, (window::Rect{area.right() - kBarRightDip - kBarWidthDip, 50 + kBarTopDip, kBarWidthDip,
                               kBarHeightDip}));
  // Pixels on a 2x screen.
  const window::Rect area2{400, 100, 2000, 1400};
  const window::Rect bar2 = BarBounds(area2, 2.0f, {});
  EXPECT_EQ(bar2.width, 2 * kBarWidthDip);
  EXPECT_EQ(bar2.height, 2 * kBarHeightDip);
  EXPECT_EQ(bar2.right(), area2.right() - 2 * kBarRightDip);
  EXPECT_EQ(bar2.y, area2.y + 2 * kBarTopDip);
}

TEST(FindInPage, BarBoundsNarrowAndTinyAreas) {
  // Narrower than the bar: it shrinks to the room left.
  const window::Rect narrow{0, 0, 300, 500};
  const window::Rect bar = BarBounds(narrow, 1.0f, {});
  EXPECT_EQ(bar.width, 300 - kBarLeftDip - kBarRightDip);
  EXPECT_EQ(bar.x, kBarLeftDip);
  // Too small for a bar at all.
  EXPECT_TRUE(BarBounds({0, 0, 150, 500}, 1.0f, {}).empty());
  EXPECT_TRUE(BarBounds({0, 0, 800, 30}, 1.0f, {}).empty());
}

TEST(FindInPage, BarMovesOffTheActiveMatch) {
  const window::Rect area{0, 0, 1200, 800};
  const window::Rect right = BarBounds(area, 1.0f, {});
  // A match under the bar: it moves to the top left.
  const window::Rect under{right.x + 20, right.y + 10, 60, 18};
  const window::Rect moved = BarBounds(area, 1.0f, under);
  EXPECT_EQ(moved.x, kBarLeftDip);
  EXPECT_EQ(moved.y, right.y);
  // A match elsewhere: it stays.
  EXPECT_EQ(BarBounds(area, 1.0f, {100, 400, 60, 18}), right);
  // A match that would be covered on both sides (a very wide one): it stays.
  EXPECT_EQ(BarBounds(area, 1.0f, {0, right.y, 1200, 18}), right);
}

}  // namespace
}  // namespace veyra::find_in_page
