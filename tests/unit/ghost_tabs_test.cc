// Ghost tabs (app/core/tabs/ghost_tabs.h): durations, idle time and expiry,
// across restarts and clock changes.
// Covers: TAB-017

#include "app/core/tabs/ghost_tabs.h"

#include <iterator>

#include "app/features/settings/core/settings_schema.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::tabs {
namespace {

constexpr int64_t kMinute = 60 * 1000;
constexpr int64_t kHour = 60 * kMinute;
constexpr int64_t kDay = 24 * kHour;

TEST(GhostTabs, Durations) {
  EXPECT_EQ(GhostMinutesFor("30m"), 30);
  EXPECT_EQ(GhostMinutesFor("1h"), 60);
  EXPECT_EQ(GhostMinutesFor("1d"), 24 * 60);
  EXPECT_EQ(GhostMinutesFor("1mo"), 30 * 24 * 60);
  EXPECT_FALSE(GhostMinutesFor("2d"));
  EXPECT_FALSE(GhostMinutesFor(""));
  EXPECT_EQ(GhostMinutesFor(kDefaultGhostDuration), kDefaultGhostMinutes);
  EXPECT_EQ(SanitizeGhostMinutes(360), 360);
  EXPECT_EQ(SanitizeGhostMinutes(361), 0);
  EXPECT_EQ(SanitizeGhostMinutes(-5), 0);
  EXPECT_EQ(EffectiveGhostMinutes(0, 1440), 1440);
  EXPECT_EQ(EffectiveGhostMinutes(30, 1440), 30);
  // Shortest first, each one longer.
  for (size_t i = 1; i < kGhostDurations.size(); ++i) {
    EXPECT_LT(kGhostDurations[i - 1].minutes, kGhostDurations[i].minutes);
  }
}

TEST(GhostTabs, Labels) {
  EXPECT_EQ(GhostDurationLabel(30), "30 minutes");
  EXPECT_EQ(GhostDurationLabel(60), "1 hour");
  EXPECT_EQ(GhostDurationLabel(1440), "1 day");
  EXPECT_EQ(GhostDurationLabel(3 * 1440), "3 days");
  EXPECT_EQ(GhostDurationLabel(7 * 1440), "1 week");
  EXPECT_EQ(GhostDurationLabel(2 * 1440), "2 days");
  EXPECT_EQ(GhostDurationLabel(120), "2 hours");
  EXPECT_EQ(GhostDurationLabel(1), "1 minute");
}

TEST(GhostTabs, ExpiresAfterItsDurationUnused) {
  GhostClock clock;
  clock.Start(1000);
  EXPECT_FALSE(GhostExpired(clock.IdleMs(1000 + 29 * kMinute), 30));
  EXPECT_TRUE(GhostExpired(clock.IdleMs(1000 + 30 * kMinute), 30));
  // Used meanwhile: counts from then.
  clock.Touch(1000 + 20 * kMinute);
  EXPECT_FALSE(GhostExpired(clock.IdleMs(1000 + 45 * kMinute), 30));
  EXPECT_TRUE(GhostExpired(clock.IdleMs(1000 + 50 * kMinute), 30));
  EXPECT_FALSE(GhostExpired(clock.IdleMs(1000 + 50 * kMinute), 0));  // No duration: never.
}

TEST(GhostTabs, InARunTheWallClockDoesNotMatter) {
  // The idle time comes from the steady clock only; the wall clock only
  // turns it into "last used" for the session.
  GhostClock clock;
  clock.Start(5000);
  const int64_t steady = 5000 + 10 * kMinute;
  EXPECT_EQ(clock.IdleMs(steady), 10 * kMinute);
  // Wall clock jumped a day forward or back: same idle time, and the saved
  // "last used" moves with it (so a restart counts the same 10 minutes).
  EXPECT_EQ(clock.LastUsedWallMs(steady, 100 * kDay), 100 * kDay - 10 * kMinute);
  EXPECT_EQ(clock.LastUsedWallMs(steady, 99 * kDay), 99 * kDay - 10 * kMinute);
  EXPECT_EQ(clock.ClosesAtWallMs(steady, 100 * kDay, 30), 100 * kDay + 20 * kMinute);
}

TEST(GhostTabs, Restart) {
  // Saved: last used 23 h before the restart, one day duration.
  const int64_t saved = 50 * kDay;
  const int64_t idle = RestoredIdleMs(saved, saved + 23 * kHour);
  EXPECT_EQ(idle, 23 * kHour);
  EXPECT_FALSE(GhostExpired(idle, 1440));
  GhostClock clock;
  clock.Start(777, idle);  // Steady clock of the new run.
  EXPECT_FALSE(GhostExpired(clock.IdleMs(777 + 59 * kMinute), 1440));
  EXPECT_TRUE(GhostExpired(clock.IdleMs(777 + 60 * kMinute), 1440));
  // Two days later: dropped before it loads.
  EXPECT_TRUE(GhostExpired(RestoredIdleMs(saved, saved + 2 * kDay), 1440));
}

TEST(GhostTabs, ClockSetBackAcrossARestart) {
  // The computer's clock is now earlier than when the tab was last used:
  // no time passed, never negative.
  EXPECT_EQ(RestoredIdleMs(50 * kDay, 49 * kDay), 0);
  GhostClock clock;
  clock.Start(100, RestoredIdleMs(50 * kDay, 49 * kDay));
  EXPECT_EQ(clock.IdleMs(100), 0);
  // Unknown last use (0): counts from now.
  EXPECT_EQ(RestoredIdleMs(0, 49 * kDay), 0);
}

TEST(GhostTabs, IdleNeverNegative) {
  GhostClock clock;
  clock.Start(10 * kMinute);
  EXPECT_EQ(clock.IdleMs(5 * kMinute), 0);
  clock.Start(1000, -50);
  EXPECT_EQ(clock.IdleMs(1000), 0);
}

// The setting accepts exactly the durations the tabs know.
TEST(GhostTabs, SettingMatchesTheDurations) {
  ASSERT_EQ(std::size(settings::kGhostDurationIds), kGhostDurations.size());
  for (size_t i = 0; i < kGhostDurations.size(); ++i) {
    EXPECT_EQ(settings::kGhostDurationIds[i], kGhostDurations[i].id);
  }
  EXPECT_EQ(std::string_view(settings::kDefaultGhostDuration), kDefaultGhostDuration);
  EXPECT_EQ(GhostMinutesFor(kDefaultGhostDuration), kDefaultGhostMinutes);
}

}  // namespace
}  // namespace veyra::tabs
