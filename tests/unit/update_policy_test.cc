// Covers: UPD-001 (6 h checks, a check a few seconds after every launch,
// background schedule), UPD-005 (quiet failure with backoff, retry later),
// UPD-006 (channel setting), privacy rule: no feed URL = updates off.

#include "app/services/update/update_policy.h"

#include <string>

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::update;

namespace {
constexpr int64_t kStart = 1'800'000'000'000;
}

TEST(UpdatePolicy, FirstCheckWaitsAfterStartup) {
  ClientState s;
  Schedule sch;
  EXPECT_EQ(NextCheckDelay(s, sch, kStart, kStart), sch.first_delay);
  EXPECT_EQ(NextCheckDelay(s, sch, kStart + sch.first_delay + 1, kStart), 0);
  // Even if the last check is long overdue.
  s.last_check = s.last_attempt = kStart - 30 * kHour;
  EXPECT_EQ(NextCheckDelay(s, sch, kStart, kStart), sch.first_delay);
}

TEST(UpdatePolicy, EveryLaunchChecksAfterAFewSeconds) {
  Schedule sch;
  // 0.2.9: within ~3-5 s of every launch.
  EXPECT_GE(sch.first_delay, 3 * 1000);
  EXPECT_LE(sch.first_delay, 5 * 1000);
  ClientState s;
  // The previous run checked a minute before this launch (well inside the 6 h
  // interval): this launch still checks once, first_delay after startup.
  s.last_check = s.last_attempt = kStart - kMinute;
  EXPECT_EQ(NextCheckDelay(s, sch, kStart, kStart), sch.first_delay);
  EXPECT_EQ(NextCheckDelay(s, sch, kStart + 2 * 1000, kStart), sch.first_delay - 2 * 1000);
  EXPECT_EQ(NextCheckDelay(s, sch, kStart + sch.first_delay, kStart), 0);
  // Failures of the previous run do not hold the launch check back either.
  s.failures = 4;
  s.last_attempt = kStart - kMinute;
  EXPECT_EQ(NextCheckDelay(s, sch, kStart, kStart), sch.first_delay);
  // Once this run has checked, the normal schedule applies.
  s.failures = 0;
  s.last_check = s.last_attempt = kStart + sch.first_delay;
  EXPECT_EQ(NextCheckDelay(s, sch, kStart + sch.first_delay, kStart), sch.interval);
  // A failed launch check backs off from that attempt.
  s.failures = 1;
  s.last_check = kStart - kMinute;
  EXPECT_EQ(NextCheckDelay(s, sch, kStart + sch.first_delay, kStart), 15 * kMinute);
  // The next launch checks again.
  const int64_t next_start = kStart + 30 * kMinute;
  EXPECT_EQ(NextCheckDelay(s, sch, next_start, next_start), sch.first_delay);
}

TEST(UpdatePolicy, EverySixHours) {
  ClientState s;
  Schedule sch;
  s.last_check = s.last_attempt = kStart + 10 * kMinute;
  EXPECT_EQ(NextCheckDelay(s, sch, kStart + 10 * kMinute, kStart), 6 * kHour);
  EXPECT_EQ(NextCheckDelay(s, sch, kStart + 10 * kMinute + 7 * kHour, kStart), 0);
}

TEST(UpdatePolicy, BackoffAfterFailures) {
  Schedule sch;
  EXPECT_EQ(RetryDelay(sch, 1), 15 * kMinute);
  EXPECT_EQ(RetryDelay(sch, 2), 30 * kMinute);
  EXPECT_EQ(RetryDelay(sch, 3), 60 * kMinute);
  EXPECT_EQ(RetryDelay(sch, 6), 6 * kHour);  // Capped at the normal interval.
  EXPECT_EQ(RetryDelay(sch, 500), 6 * kHour);
  ClientState s;
  s.last_attempt = kStart + 20 * kMinute;
  s.failures = 2;
  EXPECT_EQ(NextCheckDelay(s, sch, kStart + 20 * kMinute, kStart), 30 * kMinute);
}

TEST(UpdatePolicy, AutoCheckOffAndClockSkew) {
  ClientState s;
  Schedule sch;
  s.auto_check = false;
  EXPECT_EQ(NextCheckDelay(s, sch, kStart, kStart), -1);
  s.auto_check = true;
  s.last_check = s.last_attempt = kStart + 1000 * kHour;  // Clock went back.
  EXPECT_LE(NextCheckDelay(s, sch, kStart + kHour, kStart), sch.interval);
}

TEST(UpdatePolicy, StateRoundTripAndSanitizing) {
  ClientState s;
  s.feed_url = "http://127.0.0.1:8080/feed";
  s.channel = Channel::kDev;
  s.auto_check = false;
  s.last_check = 123;
  s.last_attempt = 456;
  s.failures = 3;
  s.last_error = "bad\tthing\nhere";
  const ClientState p = ParseClientState(SerializeClientState(s));
  EXPECT_EQ(p.feed_url, s.feed_url);
  EXPECT_EQ(p.channel, Channel::kDev);
  EXPECT_FALSE(p.auto_check);
  EXPECT_EQ(p.last_check, 123);
  EXPECT_EQ(p.last_attempt, 456);
  EXPECT_EQ(p.failures, 3);
  EXPECT_EQ(p.last_error, "bad thing here");
  const ClientState g = ParseClientState("feed_url\tjavascript:x\nchannel\tbeta\nfailures\tx\n");
  EXPECT_EQ(g.feed_url, "");
  EXPECT_EQ(g.channel, Channel::kStable);
  EXPECT_EQ(g.failures, 0);
}

TEST(UpdatePolicy, OffReasons) {
  EXPECT_EQ(ComputeOffReason(true, true, true, ""), OffReason::kNoFeed);
  EXPECT_EQ(OffMessage(OffReason::kNoFeed), "Update server not configured");
  EXPECT_EQ(ComputeOffReason(true, true, true, "http://h/"), OffReason::kNone);
  EXPECT_EQ(ComputeOffReason(true, true, false, "http://h/"), OffReason::kNoKey);
  EXPECT_EQ(ComputeOffReason(true, false, true, "http://h/"), OffReason::kNotInstalled);
  EXPECT_EQ(ComputeOffReason(false, true, true, "http://h/"), OffReason::kUnsupported);
  EXPECT_EQ(OffReasonName(OffReason::kNoFeed), "no-feed");
  // macOS: why a copy that is not installed cannot update itself.
  EXPECT_EQ(ComputeOffReason(true, false, true, "http://h/", OffReason::kTranslocated),
            OffReason::kTranslocated);
  EXPECT_EQ(ComputeOffReason(true, false, true, "http://h/", OffReason::kNotWritable),
            OffReason::kNotWritable);
  EXPECT_EQ(ComputeOffReason(true, false, true, "http://h/", OffReason::kNone),
            OffReason::kNotInstalled);
  EXPECT_EQ(ComputeOffReason(true, true, true, "http://h/", OffReason::kNotWritable),
            OffReason::kNone);  // Only when not installed.
  EXPECT_EQ(OffReasonName(OffReason::kTranslocated), "translocated");
  EXPECT_FALSE(OffMessage(OffReason::kNotWritable).empty());
}

TEST(UpdatePolicy, Offers) {
  const Version running = *ParseVersion("0.2.0");
  EXPECT_EQ(EvaluateOffer(*ParseVersion("0.2.0"), running, {}, ""), Offer::kUpToDate);
  EXPECT_EQ(EvaluateOffer(*ParseVersion("0.1.9"), running, {}, ""), Offer::kUpToDate);  // No downgrade.
  EXPECT_EQ(EvaluateOffer(*ParseVersion("0.3.0"), running, {}, ""), Offer::kInstall);
  EXPECT_EQ(EvaluateOffer(*ParseVersion("0.3.0"), running, {"0.3.0"}, ""), Offer::kSkipped);
  EXPECT_EQ(EvaluateOffer(*ParseVersion("0.3.0"), running, {}, "0.3.0"), Offer::kAlreadyStaged);
}
