// Covers: MEM-001 (RAM-adaptive timeout, user override, due tabs, scroll
// script), MEM-002 (exemptions: active, pinned, never-sleep list, capture,
// media, live capture, unsaved input), MEM-003 (LRU choice under memory pressure),
// MEM-004 (manual sleep overrides media, not unsaved input), PERF-044

#include "app/core/tabs/tab_sleep.h"

#include <cmath>
#include <limits>
#include <string>
#include <vector>

#include "tests/gtest/include/gtest/gtest.h"

namespace {

using veyra::tabs::AutomaticExemption;
using veyra::tabs::DecideAfterProbe;
using veyra::tabs::DueForSleep;
using veyra::tabs::NextSleepDue;
using veyra::tabs::PageProbe;
using veyra::tabs::PressureBatchSize;
using veyra::tabs::PressureVictims;
using veyra::tabs::SleepCandidate;
using veyra::tabs::SleepOutcome;
using veyra::tabs::SleepPolicy;

constexpr uint64_t kGiB = 1024ull * 1024 * 1024;
constexpr int64_t kMin = 60 * 1000;

SleepCandidate Tab(int id, int64_t inactive_since, std::string url = "https://example.com/") {
  SleepCandidate t;
  t.id = id;
  t.url = std::move(url);
  t.inactive_since_ms = inactive_since;
  return t;
}

SleepPolicy Policy(int64_t timeout_ms) {
  SleepPolicy p;
  p.timeout_ms = timeout_ms;
  return p;
}

// Covers: MEM-001
TEST(TabSleepTest, AutoTimeoutFollowsInstalledRam) {
  EXPECT_EQ(veyra::tabs::AutoSleepMinutes(0), 15);  // Unknown: conservative.
  EXPECT_EQ(veyra::tabs::AutoSleepMinutes(4 * kGiB), 15);
  EXPECT_EQ(veyra::tabs::AutoSleepMinutes(8 * kGiB), 15);
  EXPECT_EQ(veyra::tabs::AutoSleepMinutes(8 * kGiB - 300 * 1024 * 1024), 15);
  EXPECT_EQ(veyra::tabs::AutoSleepMinutes(12 * kGiB), 15);
  EXPECT_EQ(veyra::tabs::AutoSleepMinutes(16 * kGiB), 30);
  EXPECT_EQ(veyra::tabs::AutoSleepMinutes(16 * kGiB - 200 * 1024 * 1024), 30);
  EXPECT_EQ(veyra::tabs::AutoSleepMinutes(24 * kGiB), 30);
  EXPECT_EQ(veyra::tabs::AutoSleepMinutes(32 * kGiB), 60);
  EXPECT_EQ(veyra::tabs::AutoSleepMinutes(64 * kGiB), 60);
}

// Covers: MEM-001, PERF-044
TEST(TabSleepTest, UserSettingWinsOverRam) {
  EXPECT_EQ(veyra::tabs::SleepAfterMinutes("auto", 8 * kGiB), 15);
  EXPECT_EQ(veyra::tabs::SleepAfterMinutes("auto", 32 * kGiB), 60);
  EXPECT_EQ(veyra::tabs::SleepAfterMinutes("off", 8 * kGiB), 0);
  EXPECT_EQ(veyra::tabs::SleepAfterMinutes("5", 32 * kGiB), 5);
  EXPECT_EQ(veyra::tabs::SleepAfterMinutes("120", 8 * kGiB), 120);
  // Unknown values fall back to auto.
  EXPECT_EQ(veyra::tabs::SleepAfterMinutes("7", 16 * kGiB), 30);
  EXPECT_EQ(veyra::tabs::SleepAfterMinutes("", 16 * kGiB), 30);
  EXPECT_TRUE(veyra::tabs::IsValidSleepAfter("60"));
  EXPECT_FALSE(veyra::tabs::IsValidSleepAfter("61"));
  EXPECT_FALSE(veyra::tabs::IsValidSleepAfter("Auto"));
}

// Covers: MEM-002
TEST(TabSleepTest, SitesAreNormalized) {
  EXPECT_EQ(veyra::tabs::NormalizeSite("example.com"), "example.com");
  EXPECT_EQ(veyra::tabs::NormalizeSite("  Example.COM. "), "example.com");
  EXPECT_EQ(veyra::tabs::NormalizeSite("https://www.example.com/x?y#z"), "www.example.com");
  EXPECT_EQ(veyra::tabs::NormalizeSite("localhost:3000"), "localhost");
  EXPECT_EQ(veyra::tabs::NormalizeSite("http://user:pw@host.test:8080/"), "host.test");
  EXPECT_EQ(veyra::tabs::NormalizeSite("[::1]:80"), "[::1]");
  EXPECT_EQ(veyra::tabs::NormalizeSite(""), "");
  EXPECT_EQ(veyra::tabs::NormalizeSite("exa mple.com"), "");
  EXPECT_EQ(veyra::tabs::NormalizeSite("\"><script>"), "");
  EXPECT_EQ(veyra::tabs::NormalizeSite(".example.com"), "");
  EXPECT_EQ(veyra::tabs::NormalizeSite("a..b"), "");
  EXPECT_EQ(veyra::tabs::NormalizeSite(std::string(300, 'a')), "");
}

// Covers: MEM-002
TEST(TabSleepTest, SiteListParsesAndMatchesSubdomains) {
  const std::vector<std::string> sites =
      veyra::tabs::ParseSiteList("example.com\nbad site\nEXAMPLE.com\nmail.test\n\n");
  ASSERT_EQ(sites, (std::vector<std::string>{"example.com", "mail.test"}));
  EXPECT_EQ(veyra::tabs::JoinSiteList(sites), "example.com\nmail.test");
  EXPECT_TRUE(veyra::tabs::SiteListMatches("https://example.com/a", sites));
  EXPECT_TRUE(veyra::tabs::SiteListMatches("https://www.example.com/a", sites));
  EXPECT_TRUE(veyra::tabs::SiteListMatches("http://inbox.mail.test:8080/", sites));
  EXPECT_FALSE(veyra::tabs::SiteListMatches("https://badexample.com/", sites));
  EXPECT_FALSE(veyra::tabs::SiteListMatches("veyra://settings/", sites));
  EXPECT_FALSE(veyra::tabs::SiteListMatches("https://example.com/", {}));
  // The list is capped.
  std::string many;
  for (int i = 0; i < 300; ++i) many += "s" + std::to_string(i) + ".test\n";
  EXPECT_EQ(veyra::tabs::ParseSiteList(many).size(), veyra::tabs::kMaxNeverSleepSites);
}

// Covers: MEM-001, MEM-002
TEST(TabSleepTest, OnlyRestorablePagesSleep) {
  EXPECT_TRUE(veyra::tabs::IsSleepableUrl("https://example.com/"));
  EXPECT_TRUE(veyra::tabs::IsSleepableUrl("HTTP://example.com/"));
  EXPECT_TRUE(veyra::tabs::IsSleepableUrl("file:///C:/a.html"));
  EXPECT_TRUE(veyra::tabs::IsSleepableUrl("data:text/html,hi"));
  EXPECT_TRUE(veyra::tabs::IsSleepableUrl("veyra://newtab/"));
  EXPECT_FALSE(veyra::tabs::IsSleepableUrl("chrome://settings/"));
  EXPECT_FALSE(veyra::tabs::IsSleepableUrl("devtools://devtools/"));
  EXPECT_FALSE(veyra::tabs::IsSleepableUrl("chrome-extension://abc/popup.html"));
  EXPECT_FALSE(veyra::tabs::IsSleepableUrl("about:blank"));
  EXPECT_FALSE(veyra::tabs::IsSleepableUrl(""));
  EXPECT_FALSE(veyra::tabs::NeedsPageProbe("veyra://settings/"));
  EXPECT_TRUE(veyra::tabs::NeedsPageProbe("https://example.com/"));
  EXPECT_TRUE(veyra::tabs::CanRestoreScroll("https://example.com/"));
  EXPECT_FALSE(veyra::tabs::CanRestoreScroll("file:///C:/a.html"));
  EXPECT_FALSE(veyra::tabs::CanRestoreScroll("veyra://history/"));
}

// Covers: MEM-002, MEM-004
TEST(TabSleepTest, PageCheckDecides) {
  PageProbe p;
  EXPECT_EQ(DecideAfterProbe(p, false), SleepOutcome::kProbeFailed);
  p.ok = true;
  EXPECT_EQ(DecideAfterProbe(p, false), SleepOutcome::kSlept);
  p.audible = true;
  EXPECT_EQ(DecideAfterProbe(p, false), SleepOutcome::kPlayingMedia);
  // "Sleep this tab" is like closing it: playback does not stop it.
  EXPECT_EQ(DecideAfterProbe(p, true), SleepOutcome::kSlept);
  p.audible = false;
  p.picture_in_picture = true;
  EXPECT_EQ(DecideAfterProbe(p, false), SleepOutcome::kPlayingMedia);
  p.picture_in_picture = false;
  p.dirty_form = true;
  EXPECT_EQ(DecideAfterProbe(p, false), SleepOutcome::kUnsavedInput);
  EXPECT_EQ(DecideAfterProbe(p, true), SleepOutcome::kUnsavedInput);
  p.dirty_form = false;
  p.beforeunload = true;
  // A listener alone is common on sites without unsaved changes.
  EXPECT_EQ(DecideAfterProbe(p, false), SleepOutcome::kSlept);
  p.typed = true;
  EXPECT_EQ(DecideAfterProbe(p, false), SleepOutcome::kUnsavedInput);
  EXPECT_EQ(DecideAfterProbe(p, true), SleepOutcome::kUnsavedInput);
  p.beforeunload = false;
  // Typing alone (a search box that was submitted, a chat) is not unsaved.
  EXPECT_EQ(DecideAfterProbe(p, false), SleepOutcome::kSlept);
  // A camera preview or a call: never put to sleep, not even when asked.
  p.live_stream = true;
  EXPECT_EQ(DecideAfterProbe(p, false), SleepOutcome::kCapturing);
  EXPECT_EQ(DecideAfterProbe(p, true), SleepOutcome::kCapturing);
}

// Covers: MEM-001
TEST(TabSleepTest, ScriptsAreSelfContained) {
  const std::string probe = veyra::tabs::ProbeScript();
  EXPECT_NE(probe.find("querySelectorAll('video, audio')"), std::string::npos);
  EXPECT_NE(probe.find("srcObject"), std::string::npos);
  EXPECT_EQ(probe.front(), '(');
  const std::string scroll = veyra::tabs::ScrollRestoreScript(10.4, 2500.6);
  EXPECT_NE(scroll.find("const x = 10, y = 2501;"), std::string::npos);
  // Hostile numbers cannot inject script.
  const std::string clamped = veyra::tabs::ScrollRestoreScript(-5, 1e300);
  EXPECT_NE(clamped.find("const x = 0, y = 10000000;"), std::string::npos);
  const std::string nan = veyra::tabs::ScrollRestoreScript(std::nan(""), std::numeric_limits<double>::infinity());
  EXPECT_NE(nan.find("const x = 0, y = 0;"), std::string::npos);
}

// Covers: MEM-002
TEST(TabSleepTest, ExemptionsForAutomaticSleep) {
  SleepPolicy policy = Policy(10 * kMin);
  policy.never_sleep_sites = {"keep.test"};
  const int64_t now = 100 * kMin;
  SleepCandidate t = Tab(1, 0);
  EXPECT_FALSE(AutomaticExemption(t, policy, now));
  t.active = true;
  EXPECT_EQ(AutomaticExemption(t, policy, now), SleepOutcome::kActive);
  t.active = false;
  t.sleeping = true;
  EXPECT_EQ(AutomaticExemption(t, policy, now), SleepOutcome::kNotLoaded);
  t.sleeping = false;
  t.pinned = true;
  EXPECT_EQ(AutomaticExemption(t, policy, now), SleepOutcome::kPinned);
  policy.sleep_pinned = true;  // Configurable (default: pinned tabs stay awake).
  EXPECT_FALSE(AutomaticExemption(t, policy, now));
  t.pinned = false;
  t.capturing = true;
  EXPECT_EQ(AutomaticExemption(t, policy, now), SleepOutcome::kCapturing);
  t.capturing = false;
  // MEM-009: "Never sleep this tab", also for a pinned tab when pinned tabs may sleep.
  t.keep_awake = true;
  t.pinned = true;
  EXPECT_EQ(AutomaticExemption(t, policy, now), SleepOutcome::kKeptAwake);
  EXPECT_TRUE(veyra::tabs::DueForSleep({t}, policy, now + 60 * kMin).empty());
  t.keep_awake = false;
  t.pinned = false;
  t.url = "https://app.keep.test/x";
  EXPECT_EQ(AutomaticExemption(t, policy, now), SleepOutcome::kNeverSleepSite);
  t.url = "chrome://version/";
  EXPECT_EQ(AutomaticExemption(t, policy, now), SleepOutcome::kUnsupportedPage);
  t.url = "https://example.com/";
  t.retry_after_ms = now + 1;
  EXPECT_EQ(AutomaticExemption(t, policy, now), SleepOutcome::kProbeFailed);
  EXPECT_FALSE(AutomaticExemption(t, policy, now + 1));
}

// Covers: MEM-001
TEST(TabSleepTest, DueTabsOldestFirstAndNextDeadline) {
  const SleepPolicy policy = Policy(10 * kMin);
  std::vector<SleepCandidate> tabs = {Tab(1, 5 * kMin), Tab(2, 1 * kMin), Tab(3, 8 * kMin)};
  tabs.push_back(Tab(4, 0));
  tabs.back().active = true;
  // At 12 min: tab 2 (11 min) and tab 1? (7 min, no).
  EXPECT_EQ(DueForSleep(tabs, policy, 12 * kMin), (std::vector<int>{2}));
  EXPECT_EQ(DueForSleep(tabs, policy, 15 * kMin), (std::vector<int>{2, 1}));
  EXPECT_EQ(DueForSleep(tabs, policy, 30 * kMin), (std::vector<int>{2, 1, 3}));
  EXPECT_EQ(NextSleepDue(tabs, policy, 0), 11 * kMin);
  // Refused tab 2 returns after its back-off.
  tabs[1].retry_after_ms = 20 * kMin;
  EXPECT_EQ(DueForSleep(tabs, policy, 16 * kMin), (std::vector<int>{1}));
  EXPECT_EQ(NextSleepDue(tabs, policy, 0), 15 * kMin);
  tabs[0].sleeping = true;
  tabs[2].pinned = true;
  EXPECT_EQ(NextSleepDue(tabs, policy, 16 * kMin), 20 * kMin);
  // Off: nothing is ever due.
  EXPECT_TRUE(DueForSleep(tabs, Policy(0), 100 * kMin).empty());
  EXPECT_FALSE(NextSleepDue(tabs, Policy(0), 0));
}

// Covers: MEM-003
TEST(TabSleepTest, PressureTakesLeastRecentlyUsedFirst) {
  EXPECT_EQ(PressureBatchSize(0), 0u);
  EXPECT_EQ(PressureBatchSize(1), 1u);
  EXPECT_EQ(PressureBatchSize(3), 1u);
  EXPECT_EQ(PressureBatchSize(4), 2u);
  EXPECT_EQ(PressureBatchSize(9), 3u);
  EXPECT_EQ(PressureBatchSize(50), 4u);
  const SleepPolicy policy = Policy(60 * kMin);
  std::vector<SleepCandidate> tabs;
  for (int i = 1; i <= 6; ++i) tabs.push_back(Tab(i, i * kMin));
  tabs[0].pinned = true;  // Oldest, but exempt.
  tabs[5].active = true;
  // Eligible: 2, 3, 4, 5 -> batch 2, LRU first, long before their timeout.
  EXPECT_EQ(PressureVictims(tabs, policy, 7 * kMin, kMin), (std::vector<int>{2, 3}));
  // Tabs left less than a minute ago are spared.
  EXPECT_EQ(PressureVictims(tabs, policy, 3 * kMin + kMin / 2, kMin), (std::vector<int>{2}));
  // The user turned automatic sleeping off: pressure does not override it.
  EXPECT_TRUE(PressureVictims(tabs, Policy(0), 7 * kMin, kMin).empty());
}

}  // namespace
