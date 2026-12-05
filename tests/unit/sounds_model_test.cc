// Covers: SFX-001 (events, packs, defaults: off), SFX-005 (private windows,
// quiet while busy, previews), SFX-003 (rate limiting, tab event mapping)

#include "app/features/sounds/core/sfx_model.h"

#include <set>
#include <string>

#include "app/features/sounds/core/sfx_gate.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::sounds {
namespace {

Settings On() {
  Settings s = DefaultSettings();
  s.enabled = true;
  return s;
}

TEST(SoundsModel, EventsAndPacksRoundTripAndAreUnique) {
  std::set<std::string> ids;
  for (int i = 0; i < kEventCount; ++i) {
    const Event e = static_cast<Event>(i);
    EXPECT_EQ(Info(e).event, e) << i;
    EXPECT_EQ(ParseEvent(EventId(e)), e);
    EXPECT_TRUE(ids.insert(EventId(e)).second) << EventId(e);
    EXPECT_GT(Info(e).min_interval_ms, 0);
    // Pin and unpin share a setting; every other event is its own.
    EXPECT_EQ(Info(e).setting == e, e != Event::kUnpin);
    EXPECT_EQ(Info(e).listed, e != Event::kUnpin);
  }
  for (int i = 0; i < kPackCount; ++i) {
    const Pack p = static_cast<Pack>(i);
    EXPECT_EQ(ParsePack(PackId(p)), p);
  }
  EXPECT_FALSE(ParseEvent("nope"));
  EXPECT_FALSE(ParseEvent(""));
  EXPECT_FALSE(ParsePack("Glass"));  // Case matters.
  EXPECT_EQ(EventOnPref(Event::kTabOpen), "sounds.on.tabOpen");
  EXPECT_EQ(EventVolumePref(Event::kUnpin), "sounds.level.pin");
}

TEST(SoundsModel, VeyraIsTheDefaultPackAndListedFirst) {
  EXPECT_EQ(DefaultSettings().pack, Pack::kVeyra);
  EXPECT_EQ(kDefaultPack, Pack::kVeyra);
  EXPECT_STREQ(PackId(Pack::kVeyra), "veyra");
  EXPECT_STREQ(Info(Pack::kVeyra).name, "Veyra");
  // The existing packs keep their ids (stored choices stay valid).
  EXPECT_EQ(ParsePack("soft"), Pack::kSoft);
  EXPECT_EQ(ParsePack("glass"), Pack::kGlass);
  EXPECT_EQ(ParsePack("wood"), Pack::kWood);
  EXPECT_EQ(ParsePack("tones"), Pack::kTones);
  EXPECT_FALSE(ParsePack("Veyra"));
  // Settings lists every pack once, the default first.
  EXPECT_EQ(ListedPack(0), kDefaultPack);
  std::set<int> seen;
  for (int i = 0; i < kPackCount; ++i)
    EXPECT_TRUE(seen.insert(static_cast<int>(ListedPack(i))).second) << i;
  EXPECT_EQ(static_cast<int>(seen.size()), kPackCount);
  EXPECT_EQ(ListedPack(-1), ListedPack(0));  // Out of range: safe.
  EXPECT_EQ(ListedPack(kPackCount), ListedPack(0));
  EXPECT_EQ(Info(static_cast<Pack>(99)).pack, Pack::kSoft);
}

TEST(SoundsModel, DropAndToggleAreSidebarEvents) {
  const EventInfo& drop = Info(Event::kDrop);
  EXPECT_STREQ(drop.id, "drop");
  EXPECT_TRUE(drop.listed && drop.default_on && drop.from_ui);
  EXPECT_EQ(drop.default_volume, 70);
  EXPECT_EQ(drop.priority, Priority::kNormal);
  EXPECT_EQ(drop.setting, Event::kDrop);
  const EventInfo& toggle = Info(Event::kToggle);
  EXPECT_STREQ(toggle.id, "toggle");
  EXPECT_TRUE(toggle.listed && toggle.default_on && toggle.from_ui);
  EXPECT_EQ(toggle.default_volume, 45);
  EXPECT_EQ(toggle.priority, Priority::kLow);
  EXPECT_EQ(ParseEvent("drop"), Event::kDrop);
  EXPECT_EQ(ParseEvent("toggle"), Event::kToggle);
  EXPECT_EQ(EventOnPref(Event::kDrop), "sounds.on.drop");
  EXPECT_EQ(EventVolumePref(Event::kToggle), "sounds.level.toggle");
  // The existing events keep their values (appended).
  EXPECT_EQ(static_cast<int>(Event::kError), 10);
  EXPECT_EQ(static_cast<int>(Event::kDrop), 11);
  EXPECT_EQ(static_cast<int>(Event::kToggle), 12);
}

TEST(SoundsModel, OffByDefault) {
  const Settings s = DefaultSettings();
  EXPECT_FALSE(s.enabled);
  EXPECT_FALSE(s.in_private);
  EXPECT_TRUE(s.quiet_when_busy);
  EXPECT_EQ(Decide(s, Event::kTabOpen, false, false), Verdict::kDisabled);
  for (bool ui : UiEvents(s)) EXPECT_FALSE(ui);
  // Every listed event is on once the user turns sound effects on.
  for (int i = 0; i < kEventCount; ++i) EXPECT_TRUE(s.For(static_cast<Event>(i)).on);
}

TEST(SoundsModel, DecideFollowsEverySwitch) {
  Settings s = On();
  EXPECT_EQ(Decide(s, Event::kDownload, false, false), Verdict::kPlay);
  s.For(Event::kDownload).on = false;
  EXPECT_EQ(Decide(s, Event::kDownload, false, false), Verdict::kEventOff);
  s.For(Event::kDownload) = {true, 0};
  EXPECT_EQ(Decide(s, Event::kDownload, false, false), Verdict::kEventOff);
  // Unpin follows the pin setting.
  s.For(Event::kPin).on = false;
  EXPECT_EQ(Decide(s, Event::kUnpin, false, false), Verdict::kEventOff);
  s = On();
  EXPECT_EQ(Decide(s, Event::kTabClose, /*private*/ true, false), Verdict::kPrivate);
  s.in_private = true;
  EXPECT_EQ(Decide(s, Event::kTabClose, true, false), Verdict::kPlay);
  EXPECT_EQ(Decide(s, Event::kTabClose, false, /*busy*/ true), Verdict::kBusy);
  s.quiet_when_busy = false;
  EXPECT_EQ(Decide(s, Event::kTabClose, false, true), Verdict::kPlay);
  s.volume = 0;
  EXPECT_EQ(Decide(s, Event::kTabClose, false, false), Verdict::kSilent);
}

TEST(SoundsModel, PreviewIgnoresTheSwitchesButNotTheVolume) {
  Settings s = DefaultSettings();  // Off.
  s.For(Event::kError).on = false;
  EXPECT_EQ(Decide(s, Event::kError, true, true, /*preview*/ true), Verdict::kPlay);
  s.volume = 0;
  EXPECT_EQ(Decide(s, Event::kError, false, false, true), Verdict::kSilent);
}

TEST(SoundsModel, GainTapersAndStaysWithinOne) {
  Settings s = On();
  s.volume = 100;
  s.For(Event::kClick).volume = 100;
  EXPECT_FLOAT_EQ(EventGain(s, Event::kClick), 1.0f);
  s.For(Event::kClick).volume = 50;
  EXPECT_FLOAT_EQ(EventGain(s, Event::kClick), 0.25f);
  s.volume = 50;
  EXPECT_FLOAT_EQ(EventGain(s, Event::kClick), 0.0625f);
  s.volume = 0;
  EXPECT_EQ(EventGain(s, Event::kClick), 0.0f);
  s.volume = 250;  // Out of range values never exceed full scale.
  EXPECT_LE(EventGain(s, Event::kClick), 1.0f);
}

TEST(SoundsModel, UiEventsAreTheSidebarsOwnWhenOn) {
  Settings s = On();
  auto ui = UiEvents(s);
  EXPECT_TRUE(ui[static_cast<int>(Event::kClick)]);
  EXPECT_TRUE(ui[static_cast<int>(Event::kMenuOpen)]);
  EXPECT_TRUE(ui[static_cast<int>(Event::kMenuClose)]);
  EXPECT_TRUE(ui[static_cast<int>(Event::kError)]);
  EXPECT_TRUE(ui[static_cast<int>(Event::kDrop)]);
  EXPECT_TRUE(ui[static_cast<int>(Event::kToggle)]);
  EXPECT_FALSE(ui[static_cast<int>(Event::kTabOpen)]);  // Native.
  EXPECT_FALSE(ui[static_cast<int>(Event::kDownload)]);
  s.For(Event::kToggle).on = false;
  EXPECT_FALSE(UiEvents(s)[static_cast<int>(Event::kToggle)]);
  s.For(Event::kClick).on = false;
  EXPECT_FALSE(UiEvents(s)[static_cast<int>(Event::kClick)]);
  s.volume = 0;
  for (bool b : UiEvents(s)) EXPECT_FALSE(b);
}

// ---------------------------------------------------------------- Gate

TEST(SoundsGate, SameEventWithinItsIntervalIsDropped) {
  Gate g;
  const int interval = Info(Event::kTabOpen).min_interval_ms;
  EXPECT_TRUE(g.Admit(Event::kTabOpen, 1000).play);
  EXPECT_FALSE(g.Admit(Event::kTabOpen, 1000 + interval - 1).play);
  EXPECT_TRUE(g.Admit(Event::kTabOpen, 1000 + interval + 1).play);
  EXPECT_EQ(g.admitted(), 2u);
  EXPECT_EQ(g.dropped(), 1u);
}

TEST(SoundsGate, DropAndToggleHaveTheirOwnIntervals) {
  Gate g;
  EXPECT_GE(Info(Event::kDrop).min_interval_ms, 100);
  EXPECT_GE(Info(Event::kToggle).min_interval_ms, 50);
  EXPECT_TRUE(g.Admit(Event::kDrop, 1000).play);
  EXPECT_FALSE(g.Admit(Event::kDrop, 1000 + Info(Event::kDrop).min_interval_ms - 1).play);
  EXPECT_TRUE(g.Admit(Event::kToggle, 1001).play);  // Another event: its own interval.
  EXPECT_FALSE(g.Admit(Event::kToggle, 1001 + Info(Event::kToggle).min_interval_ms - 1).play);
  EXPECT_TRUE(g.Admit(Event::kToggle, 1001 + Info(Event::kToggle).min_interval_ms).play);
  // A click right after a toggle is part of it.
  EXPECT_FALSE(g.Admit(Event::kClick, 1001 + Info(Event::kToggle).min_interval_ms + 5).play);
}

TEST(SoundsGate, QuickRepeatsGetQuieterThenRecover) {
  Gate g;
  int64_t t = 1000;
  float last = 1;
  EXPECT_FLOAT_EQ(g.Admit(Event::kTabClose, t).gain, 1.0f);
  for (int i = 0; i < 6; ++i) {
    t += 100;  // Above the interval, within the repeat window.
    const Gate::Result r = g.Admit(Event::kTabClose, t);
    ASSERT_TRUE(r.play);
    EXPECT_LT(r.gain, last + 1e-6f);
    EXPECT_GE(r.gain, 0.45f);
    last = r.gain;
  }
  EXPECT_LT(last, 0.6f);
  EXPECT_FLOAT_EQ(g.Admit(Event::kTabClose, t + 2000).gain, 1.0f);
}

TEST(SoundsGate, BurstsKeepRoomForImportantCues) {
  Gate g;
  // Alternating low-priority events, all past their own intervals.
  const Event low[] = {Event::kTabSwitch, Event::kMenuOpen, Event::kMenuClose};
  int admitted = 0;
  for (int i = 0; i < 30; ++i) admitted += g.Admit(low[i % 3], 1000 + i * 30).play ? 1 : 0;
  EXPECT_LE(admitted, Gate::kMaxLowPerSecond);
  EXPECT_GE(admitted, 3);
  // A finished download still plays.
  EXPECT_TRUE(g.Admit(Event::kDownload, 1000 + 30 * 30).play);
  // A second later there is room again.
  EXPECT_TRUE(g.Admit(Event::kTabSwitch, 3500).play);
}

TEST(SoundsGate, ClickRightAfterAnotherCueIsPartOfIt) {
  Gate g;
  EXPECT_TRUE(g.Admit(Event::kMenuOpen, 1000).play);
  EXPECT_FALSE(g.Admit(Event::kClick, 1000 + 10).play);
  EXPECT_TRUE(g.Admit(Event::kClick, 1000 + Gate::kClickAfterCueMs + 1).play);
  // But a cue after a click plays (the click is tiny; the synth chokes it).
  EXPECT_TRUE(g.Admit(Event::kTabSwitch, 1000 + Gate::kClickAfterCueMs + 5).play);
}

TEST(SoundsGate, PreviewsOnlyHaveAShortInterval) {
  Gate g;
  EXPECT_TRUE(g.AdmitPreview(Event::kBookmark, 1000).play);
  EXPECT_FALSE(g.AdmitPreview(Event::kBookmark, 1010).play);
  EXPECT_TRUE(g.AdmitPreview(Event::kBookmark, 1000 + Gate::kPreviewIntervalMs).play);
}

// ---------------------------------------------------------------- TabCues

TEST(SoundsTabCues, AWindowOpeningIsSilent) {
  TabCues t;
  // A restored window: its tabs, activations and strip, all at once.
  EXPECT_FALSE(t.Created(1, 0, false, 1000));
  EXPECT_FALSE(t.Created(1, 0, false, 1005));
  EXPECT_FALSE(t.Activated(1, 1006));
  EXPECT_TRUE(t.StripChanged(1, {{10, true}, {11, false}}, 1010).empty());
  EXPECT_FALSE(t.Created(1, 0, false, 1000 + TabCues::kWindowOpeningMs - 1));
  // Later, a new tab.
  EXPECT_EQ(t.Created(1, 0, false, 3000), Event::kTabOpen);
}

TEST(SoundsTabCues, ActivationAfterOpenOrCloseIsNotASwitch) {
  TabCues t;
  t.Created(1, 0, false, 0);
  EXPECT_EQ(t.Created(1, 0, false, 5000), Event::kTabOpen);
  EXPECT_FALSE(t.Activated(1, 5001));  // The new tab becoming active.
  EXPECT_EQ(t.Activated(1, 5000 + TabCues::kSwitchAfterChangeMs), Event::kTabSwitch);
  // The window tells "closing" before it activates the neighbour; "closed"
  // comes when the browser is gone.
  EXPECT_EQ(t.Closing(1, 7, 7000), Event::kTabClose);
  EXPECT_FALSE(t.Closing(1, 7, 7001));  // Told twice (close other tabs).
  EXPECT_FALSE(t.Activated(1, 7002));   // Its neighbor taking over.
  EXPECT_FALSE(t.Closed(1, 7, false, 7400));  // Already heard.
  EXPECT_EQ(t.Activated(1, 9000), Event::kTabSwitch);
  // A tab that closed by itself (window.close()): only "closed".
  EXPECT_EQ(t.Closed(1, 8, false, 9500), Event::kTabClose);
  EXPECT_FALSE(t.Activated(1, 9501));
}

TEST(SoundsTabCues, ClosingWindowIsSilent) {
  TabCues t;
  t.Created(1, 0, false, 0);
  EXPECT_FALSE(t.Closed(1, 1, /*window_closing*/ true, 5000));
  EXPECT_FALSE(t.Closed(1, 2, false, 5001));  // The rest of it.
  EXPECT_FALSE(t.Closing(1, 3, 5001));
  EXPECT_FALSE(t.Activated(1, 5002));
  t.WindowClosed(1);
  EXPECT_EQ(t.window_count(), 0u);
}

TEST(SoundsTabCues, WindowsAreIndependent) {
  TabCues t;
  t.Created(1, 0, false, 0);
  EXPECT_EQ(t.Created(1, 0, false, 5000), Event::kTabOpen);
  EXPECT_FALSE(t.Created(2, 0, false, 5001));  // Window 2 is opening.
  EXPECT_EQ(t.Activated(1, 9000), Event::kTabSwitch);
}

TEST(SoundsTabCues, PinnedChangesBecomePinAndUnpin) {
  TabCues t;
  t.Created(1, 0, false, 0);
  EXPECT_TRUE(t.StripChanged(1, {{10, false}, {11, false}}, 2000).empty());
  EXPECT_EQ(t.StripChanged(1, {{10, true}, {11, false}}, 3000), std::vector<Event>{Event::kPin});
  EXPECT_EQ(t.StripChanged(1, {{11, false}, {10, false}}, 4000), std::vector<Event>{Event::kUnpin});
  // Reordering, a new tab or a removed one is no pin change.
  EXPECT_TRUE(t.StripChanged(1, {{12, true}, {10, false}}, 5000).empty());
  // A tab's pinned state is known from its creation (the strip may not have
  // changed since).
  t.Created(1, 20, false, 6000);
  EXPECT_EQ(t.StripChanged(1, {{20, true}, {12, true}, {10, false}}, 7000), std::vector<Event>{Event::kPin});
}

}  // namespace
}  // namespace veyra::sounds
