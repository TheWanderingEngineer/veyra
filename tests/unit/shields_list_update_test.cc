// Covers: SHLD-003 (24 h updates, first check >= 5 min after startup, retry
// after failures, ETag / If-Modified-Since, keep the last good copy).

#include "app/services/shields/list_update.h"

#include <string>

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::shields;

namespace {
constexpr int64_t kStart = 1'800'000'000'000;  // Some wall-clock ms.
}

TEST(ShieldsUpdate, FirstCheckWaitsFiveMinutes) {
  UpdateState s;
  EXPECT_EQ(NextCheckDelay(s, kStart, kStart), kFirstCheckDelay);
  EXPECT_EQ(NextCheckDelay(s, kStart + 4 * kMinute, kStart), 1 * kMinute);
  EXPECT_EQ(NextCheckDelay(s, kStart + 6 * kMinute, kStart), 0);
}

TEST(ShieldsUpdate, DailyInterval) {
  UpdateState s;
  s.last_check = kStart - 2 * kHour;
  s.last_attempt = s.last_check;
  // Checked 2 h ago: due in 22 h.
  EXPECT_EQ(NextCheckDelay(s, kStart + 10 * kMinute, kStart),
            kUpdateInterval - 2 * kHour - 10 * kMinute);
  // Checked 30 h ago: due, but never before the startup delay.
  s.last_check = kStart - 30 * kHour;
  s.last_attempt = s.last_check;
  EXPECT_EQ(NextCheckDelay(s, kStart, kStart), kFirstCheckDelay);
  EXPECT_EQ(NextCheckDelay(s, kStart + kFirstCheckDelay, kStart), 0);
}

TEST(ShieldsUpdate, RetryAfterFailure) {
  UpdateState s;
  s.last_check = kStart - 30 * kHour;
  s.last_attempt = kStart + 10 * kMinute;  // Failed 0 min ago.
  EXPECT_EQ(NextCheckDelay(s, kStart + 10 * kMinute, kStart), kRetryInterval);
}

TEST(ShieldsUpdate, OffAndClockSkew) {
  UpdateState s;
  s.auto_update = false;
  EXPECT_EQ(NextCheckDelay(s, kStart, kStart), -1);
  s.auto_update = true;
  s.last_check = kStart + 400 * 24 * kHour;  // Clock went backwards a year.
  s.last_attempt = s.last_check;
  EXPECT_LE(NextCheckDelay(s, kStart + 6 * kMinute, kStart), kRetryInterval);
}

TEST(ShieldsUpdate, ConditionalHeadersOnlyForDownloadedCopies) {
  ListUpdateState l;
  l.etag = "\"abc\"";
  l.last_modified = "Sun, 22 Nov 2026 03:40:45 GMT";
  EXPECT_TRUE(ConditionalHeaders(l).empty());  // Bundled snapshot.
  l.downloaded = true;
  const auto h = ConditionalHeaders(l);
  ASSERT_EQ(h.size(), 2u);
  EXPECT_EQ(h[0].first, "If-None-Match");
  EXPECT_EQ(h[0].second, "\"abc\"");
  EXPECT_EQ(h[1].first, "If-Modified-Since");
  l.etag.clear();
  ASSERT_EQ(ConditionalHeaders(l).size(), 1u);
}

TEST(ShieldsUpdate, EvaluateFetch) {
  std::string list = "! Title: x\n";
  for (int i = 0; i < 40; ++i) list += "||t" + std::to_string(i) + ".example^\n";
  EXPECT_EQ(EvaluateFetch(304, "", "").outcome, FetchOutcome::kNotModified);
  EXPECT_EQ(EvaluateFetch(200, list, "").outcome, FetchOutcome::kUpdated);
  FetchDecision d = EvaluateFetch(200, "<html>login</html>", "");
  EXPECT_EQ(d.outcome, FetchOutcome::kFailed);
  EXPECT_EQ(d.error, "not a filter list");
  d = EvaluateFetch(503, list, "");
  EXPECT_EQ(d.outcome, FetchOutcome::kFailed);
  EXPECT_EQ(d.error, "HTTP 503");
  d = EvaluateFetch(0, "", "network error -106");
  EXPECT_EQ(d.outcome, FetchOutcome::kFailed);
  EXPECT_EQ(d.error, "network error -106");
  EXPECT_EQ(EvaluateFetch(200, list, "aborted").outcome, FetchOutcome::kFailed);
}

TEST(ShieldsUpdate, StateRoundTrip) {
  UpdateState s;
  s.auto_update = false;
  s.last_check = 123;
  s.last_attempt = 456;
  ListUpdateState& a = s.lists["easylist"];
  a.enabled = true;
  a.downloaded = true;
  a.etag = "W/\"6b02643d-1fc98c\"";
  a.last_modified = "Sun, 22 Nov 2026 03:40:45 GMT";
  a.updated = 789;
  ListUpdateState& b = s.lists["fanboy-annoyance"];
  b.enabled = false;
  b.error = "HTTP\t500\nbad";  // Tabs/newlines are flattened.
  const UpdateState r = ParseUpdateState(SerializeUpdateState(s));
  EXPECT_FALSE(r.auto_update);
  EXPECT_EQ(r.last_check, 123);
  EXPECT_EQ(r.last_attempt, 456);
  ASSERT_EQ(r.lists.size(), 2u);
  EXPECT_TRUE(r.lists.at("easylist").downloaded);
  EXPECT_EQ(r.lists.at("easylist").etag, a.etag);
  EXPECT_EQ(r.lists.at("easylist").last_modified, a.last_modified);
  EXPECT_EQ(r.lists.at("easylist").updated, 789);
  EXPECT_FALSE(r.lists.at("fanboy-annoyance").enabled);
  EXPECT_EQ(r.lists.at("fanboy-annoyance").error, "HTTP 500 bad");
}

TEST(ShieldsUpdate, ParseIgnoresGarbage) {
  const UpdateState r = ParseUpdateState("garbage\n# comment\nlastCheck\tnope\nlist.\tx\nlist.a\tb\n");
  EXPECT_TRUE(r.auto_update);
  EXPECT_EQ(r.last_check, 0);
  EXPECT_TRUE(r.lists.empty());
}
