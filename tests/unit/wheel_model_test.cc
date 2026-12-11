// Covers: UI-060 (Quick Wheel: contexts, the action catalog, default rings with the four fixed directions, stored
// action lists and settings validation, which keys sync, link at current time, quote notes)

#include <set>
#include <string>

#include "app/features/wheel/core/wheel_model.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::wheel {
namespace {

constexpr Context kAllContexts[] = {Context::kPage,      Context::kLink,  Context::kImage,
                                    Context::kSelection, Context::kVideo, Context::kVeyra};

TEST(WheelModel, ContextNamesRoundTrip) {
  for (Context c : kAllContexts) {
    Context back;
    ASSERT_TRUE(ParseContext(ContextName(c), &back));
    EXPECT_EQ(back, c);
  }
  Context c;
  EXPECT_FALSE(ParseContext("", &c));
  EXPECT_FALSE(ParseContext("Page", &c));
  EXPECT_EQ(ActionsPrefKey(Context::kLink), "wheel.actions.link");
}

TEST(WheelModel, CatalogIdsAreUniqueAndOffered) {
  std::set<std::string> ids;
  for (const ActionInfo& a : Catalog()) {
    EXPECT_TRUE(ids.insert(std::string(a.id)).second) << a.id;
    EXPECT_FALSE(a.label.empty()) << a.id;
    EXPECT_FALSE(a.icon.empty()) << a.id;
    EXPECT_NE(a.contexts, 0u) << a.id;
    EXPECT_LE(a.label.size(), 14u) << a.id << ": labels sit in a wedge";
  }
  EXPECT_TRUE(ActionAllowedIn("copyLink", Context::kLink));
  EXPECT_FALSE(ActionAllowedIn("copyLink", Context::kPage));
  EXPECT_FALSE(ActionAllowedIn("pip", Context::kImage));
  EXPECT_TRUE(ActionAllowedIn("newTab", Context::kVideo));
  EXPECT_FALSE(ActionAllowedIn("nope", Context::kPage));
  EXPECT_EQ(FindAction("nope"), nullptr);
}

TEST(WheelModel, DefaultsHaveEightAndTheFixedDirections) {
  for (Context c : kAllContexts) {
    const std::vector<std::string> on = EnabledActions(DefaultActionsPref(c), c);
    ASSERT_EQ(on.size(), 8u) << ContextName(c);
    // Left (index 6 of 8, clockwise from the top) is Back everywhere.
    EXPECT_EQ(on[6], "back") << ContextName(c);
    for (const std::string& id : on) EXPECT_TRUE(ActionAllowedIn(id, c)) << ContextName(c) << " " << id;
    // The stored default is complete: every action of the context is listed once.
    EXPECT_EQ(ParseActions(DefaultActionsPref(c), c).size(), ActionsFor(c).size()) << ContextName(c);
  }
  const auto page = EnabledActions(DefaultActionsPref(Context::kPage), Context::kPage);
  EXPECT_EQ(page[0], "newTab");     // up
  EXPECT_EQ(page[2], "vaultPage");  // right
  EXPECT_EQ(page[4], "stashPage");  // down
  const auto link = EnabledActions(DefaultActionsPref(Context::kLink), Context::kLink);
  EXPECT_EQ(link[0], "openLinkTab");
  EXPECT_EQ(link[2], "vaultLink");
  EXPECT_EQ(link[4], "stashLink");
  const auto image = EnabledActions(DefaultActionsPref(Context::kImage), Context::kImage);
  EXPECT_EQ(image[2], "vaultImage");
  EXPECT_EQ(image[4], "stashImage");
  const auto text = EnabledActions(DefaultActionsPref(Context::kSelection), Context::kSelection);
  EXPECT_EQ(text[2], "vaultQuote");
  EXPECT_EQ(text[4], "stashText");
}

TEST(WheelModel, ParseActionsNormalizes) {
  // Unknown, repeated and not-allowed ids are dropped; missing ones come disabled at the end.
  const auto list = ParseActions(" copyLink ,nope,copyLink,!openLinkTab,pip,vaultLink", Context::kLink);
  ASSERT_GE(list.size(), 3u);
  EXPECT_EQ(list[0].id, "copyLink");
  EXPECT_TRUE(list[0].on);
  EXPECT_EQ(list[1].id, "openLinkTab");
  EXPECT_FALSE(list[1].on);
  EXPECT_EQ(list[2].id, "vaultLink");
  EXPECT_TRUE(list[2].on);
  EXPECT_EQ(list.size(), ActionsFor(Context::kLink).size());
  for (size_t i = 3; i < list.size(); ++i) EXPECT_FALSE(list[i].on) << list[i].id;
  EXPECT_EQ(EnabledActions("copyLink,nope,vaultLink", Context::kLink),
            (std::vector<std::string>{"copyLink", "vaultLink"}));
  // Empty: nothing enabled (the wheel then does not open in that context).
  EXPECT_TRUE(EnabledActions("", Context::kPage).empty());
  // Normalizing twice changes nothing.
  const std::string once = NormalizeActions("history,!back,newTab", Context::kPage);
  EXPECT_EQ(NormalizeActions(once, Context::kPage), once);
  EXPECT_EQ(once.rfind("history,!back,newTab,", 0), 0u);
}

TEST(WheelModel, AtMostEightEnabled) {
  std::string all;
  for (std::string_view id : ActionsFor(Context::kPage)) all += std::string(id) + ",";
  const auto list = ParseActions(all, Context::kPage);
  int on = 0;
  for (const Entry& e : list) on += e.on ? 1 : 0;
  EXPECT_EQ(on, kMaxWedges);
  EXPECT_TRUE(list[7].on);
  EXPECT_FALSE(list[8].on);
}

TEST(WheelModel, LongInputIsCut) {
  std::string huge(5000, 'x');
  huge = "newTab," + huge;
  EXPECT_EQ(EnabledActions(huge, Context::kPage), std::vector<std::string>{"newTab"});
}

TEST(WheelModel, Settings) {
  EXPECT_EQ(NormalizeHoldMs(250), 250);
  EXPECT_EQ(NormalizeHoldMs(0), 250);
  EXPECT_EQ(NormalizeHoldMs(-50), 250);
  EXPECT_EQ(NormalizeHoldMs(600), 500);  // ties go to the shorter one
  EXPECT_EQ(NormalizeHoldMs(601), 700);
  EXPECT_EQ(NormalizeHoldMs(1200), 1000);
  EXPECT_EQ(NormalizeHoldMs(1500), 1500);
  EXPECT_EQ(NormalizeHoldMs(99999), 2000);
  EXPECT_TRUE(IsValidActivation("release"));
  EXPECT_TRUE(IsValidActivation("click"));
  EXPECT_FALSE(IsValidActivation("hover"));
  EXPECT_TRUE(IsValidSize("compact"));
  EXPECT_TRUE(IsValidSize("comfortable"));
  EXPECT_FALSE(IsValidSize("huge"));
}

TEST(WheelModel, SyncedKeys) {
  EXPECT_TRUE(IsSyncedWheelKey("wheel.enabled"));
  EXPECT_TRUE(IsSyncedWheelKey("wheel.holdMs"));
  EXPECT_TRUE(IsSyncedWheelKey("wheel.activation"));
  EXPECT_TRUE(IsSyncedWheelKey("wheel.labels"));
  EXPECT_TRUE(IsSyncedWheelKey("wheel.size"));
  EXPECT_TRUE(IsSyncedWheelKey("wheel.fingers"));  // Read by Macs only; harmless elsewhere.
  EXPECT_TRUE(IsSyncedWheelKey("wheel.actions.video"));
  EXPECT_FALSE(IsSyncedWheelKey("wheel.actions.nope"));
  EXPECT_FALSE(IsSyncedWheelKey("wheel.sync"));  // this device's switch
  EXPECT_FALSE(IsSyncedWheelKey("wheel.other"));
  EXPECT_FALSE(IsSyncedWheelKey("appearance.theme"));
}

TEST(WheelModel, LinkAtTime) {
  EXPECT_EQ(LinkAtTime("https://www.youtube.com/watch?v=dQw4w9WgXcQ&list=x", 83.9), "https://youtu.be/dQw4w9WgXcQ?t=83");
  EXPECT_EQ(LinkAtTime("https://youtube.com/watch?feature=y&v=abcdefghijk#t=3", 5), "https://youtu.be/abcdefghijk?t=5");
  EXPECT_EQ(LinkAtTime("https://youtu.be/abcdefghijk?t=10", 61), "https://youtu.be/abcdefghijk?t=61");
  EXPECT_EQ(LinkAtTime("https://www.youtube.com/shorts/abcdefghijk", 2), "https://youtu.be/abcdefghijk?t=2");
  EXPECT_EQ(LinkAtTime("https://m.youtube.com/watch?v=abcdefghijk", -4), "https://youtu.be/abcdefghijk?t=0");
  EXPECT_EQ(LinkAtTime("https://www.YouTube.com/watch?v=abcdefghijk", 1), "https://youtu.be/abcdefghijk?t=1");
  EXPECT_EQ(LinkAtTime("https://example.com/watch?v=abcdefghijk", 1), "");
  EXPECT_EQ(LinkAtTime("https://www.youtube.com/watch?v=<script>", 1), "");
  EXPECT_EQ(LinkAtTime("https://evil.com/youtube.com/watch?v=abcdefghijk", 1), "");
  EXPECT_EQ(LinkAtTime("https://www.youtube.com/", 1), "");
  EXPECT_TRUE(SupportsLinkAtTime("https://youtu.be/abcdefghijk"));
  EXPECT_FALSE(SupportsLinkAtTime("veyra://newtab/"));
}

TEST(WheelModel, QuoteNote) {
  EXPECT_EQ(QuoteNote("To be.\n", "Hamlet", "https://x.test/h"),
            "To be.\n\n\xE2\x80\x94 Hamlet\nhttps://x.test/h");
  EXPECT_EQ(QuoteNote("Hi", "", "https://x.test/"), "Hi\n\n\xE2\x80\x94 https://x.test/");
  EXPECT_EQ(QuoteTitle("  short\n quote "), "short quote");
  EXPECT_EQ(QuoteTitle(""), "Quote");
  const std::string t = QuoteTitle("one two three four five six seven eight nine ten", 20);
  EXPECT_EQ(t, "one two three four\xE2\x80\xA6");
  // Never cuts inside a UTF-8 sequence.
  const std::string arabic = QuoteTitle("\xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8\xD8\xA7", 3);
  EXPECT_EQ(arabic, "\xD9\x85\xD8\xB1\xD8\xAD\xE2\x80\xA6");
}

// The muscle-memory rule: actions that cannot run keep their slot, so no action ever moves.
TEST(WheelModel, SlotsKeepTheirDirectionWhenActionsCannotRun) {
  const std::string pref = DefaultActionsPref(Context::kPage);
  const auto all = RingSlots(pref, Context::kPage, [](const std::string&) { return true; });
  // A new tab with no history, signed out, no other device: Back, Send unavailable.
  const auto some = RingSlots(pref, Context::kPage, [](const std::string& id) {
    return id != "back" && id != "sendPage" && id != "screenshot";
  });
  ASSERT_EQ(all.size(), 8u);
  ASSERT_EQ(some.size(), all.size());
  for (size_t i = 0; i < all.size(); ++i) EXPECT_EQ(some[i].id, all[i].id) << i;
  const auto at = [&](const std::string& id) {
    for (size_t i = 0; i < some.size(); ++i) {
      if (some[i].id == id) return static_cast<int>(i) * 360 / static_cast<int>(some.size());
    }
    return -1;
  };
  EXPECT_EQ(at("newTab"), 0);      // up
  EXPECT_EQ(at("vaultPage"), 90);  // right
  EXPECT_EQ(at("stashPage"), 180); // down
  EXPECT_EQ(at("back"), 270);      // left, also when it cannot run
  EXPECT_FALSE(some[6].available);
  EXPECT_TRUE(some[0].available);
  EXPECT_TRUE(RingCanOpen(some));

  // A user's own 5-slot list keeps 5 slots (72 degrees each) whatever can run.
  const std::string five = "newTab,reload,back,commandCenter,reopenClosed";
  const auto mine = RingSlots(five, Context::kPage, [](const std::string& id) { return id != "back"; });
  ASSERT_EQ(mine.size(), 5u);
  EXPECT_EQ(mine[2].id, "back");
  EXPECT_FALSE(mine[2].available);

  // Nothing can run: no ring (the normal menu instead); one slot: no ring.
  EXPECT_FALSE(RingCanOpen(RingSlots(pref, Context::kPage, [](const std::string&) { return false; })));
  EXPECT_FALSE(RingCanOpen({{"newTab", true}}));
}

}  // namespace
}  // namespace veyra::wheel
