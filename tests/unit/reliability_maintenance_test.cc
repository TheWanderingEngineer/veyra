// Covers: REL-002, REL-003 (maintenance schedule, protected files, state),
// PERF-040 (one coalesced daily run, never a polling interval)

#include "app/features/reliability/core/maintenance.h"

#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::reliability {
namespace {

constexpr int64_t kNow = 1795361400000;  // 2026-11-22 15:30 UTC.

TEST(ReliabilityMaintenance, ProtectsOnlyDatabaseFiles) {
  for (const char* name : {"history.db", "bookmarks.db", "prefs.db", "new_tab-2.db"}) {
    EXPECT_TRUE(IsProtectedDatabaseName(name)) << name;
  }
  for (const char* name : {"history.db-wal", "history.db-shm", "history.db.restore", "history.db.tmp",
                           ".db", "history", "my history.db", "../x.db", "x.db.corrupt-1", "History"}) {
    EXPECT_FALSE(IsProtectedDatabaseName(name)) << name;
  }
}

TEST(ReliabilityMaintenance, BackupIsDueOncePerDay) {
  EXPECT_TRUE(BackupDue(kNow, 0));
  EXPECT_FALSE(BackupDue(kNow, kNow - kHourMs));
  EXPECT_FALSE(BackupDue(kNow, kNow - (kDayMs - 2 * kHourMs)));
  EXPECT_TRUE(BackupDue(kNow, kNow - (kDayMs - kBackupSlackMs)));
  EXPECT_TRUE(BackupDue(kNow, kNow - 3 * kDayMs));
  EXPECT_TRUE(BackupDue(kNow, kNow + 2 * kHourMs));  // Clock went back.
  EXPECT_TRUE(CheckDue(kNow, 0));
  EXPECT_FALSE(CheckDue(kNow, kNow - kHourMs));
}

TEST(ReliabilityMaintenance, NextRunIsCoalescedAndClamped) {
  // Everything fresh: a day from now.
  EXPECT_EQ(NextRunDelay(kNow, kNow, {kNow, kNow}), kDayMs);
  // The oldest backup decides: due in 4 hours.
  EXPECT_EQ(NextRunDelay(kNow, kNow, {kNow, kNow - 20 * kHourMs}), 4 * kHourMs);
  // Overdue or missing: never sooner than the minimum interval (no loop).
  EXPECT_EQ(NextRunDelay(kNow, kNow, {0}), kMinIntervalMs);
  EXPECT_EQ(NextRunDelay(kNow, kNow - 3 * kDayMs, {}), kMinIntervalMs);
  EXPECT_EQ(NextRunDelay(kNow, 0, {}), kMinIntervalMs);
  // Never more than a day.
  EXPECT_LE(NextRunDelay(kNow, kNow + 10 * kDayMs, {kNow + 10 * kDayMs}), kDayMs);
}

TEST(ReliabilityMaintenance, BackupLeavesFreeSpace) {
  constexpr uint64_t kMb = 1024 * 1024;
  EXPECT_TRUE(EnoughSpaceForBackup(1024 * kMb, 100 * kMb));
  EXPECT_FALSE(EnoughSpaceForBackup(300 * kMb, 100 * kMb));
  EXPECT_FALSE(EnoughSpaceForBackup(50 * kMb, 100 * kMb));
  EXPECT_TRUE(EnoughSpaceForBackup(kBackupReserveBytes + 1, 1));
}

TEST(ReliabilityMaintenance, StateRoundTripsAndToleratesJunk) {
  State s;
  s.last_run_ms = kNow;
  s.last_check_ms = kNow - 5;
  s.last_check_ok = false;
  s.running = true;
  const State back = ParseState(SerializeState(s));
  EXPECT_EQ(back.last_run_ms, kNow);
  EXPECT_EQ(back.last_check_ms, kNow - 5);
  EXPECT_FALSE(back.last_check_ok);
  EXPECT_TRUE(back.running);
  const State junk = ParseState("garbage\nlastRun=abc\nlastCheck=-7\r\nfuture=1\nrunning=0\n=\n");
  EXPECT_EQ(junk.last_run_ms, 0);
  EXPECT_EQ(junk.last_check_ms, 0);
  EXPECT_TRUE(junk.last_check_ok);
  EXPECT_FALSE(junk.running);
  EXPECT_FALSE(ParseState("").running);
}

TEST(ReliabilityMaintenance, WordsForTheUser) {
  EXPECT_EQ(DatabaseLabel("prefs"), "settings");
  EXPECT_EQ(DatabaseLabel("history"), "history");
  EXPECT_EQ(DatabaseLabel("custom"), "custom");
  EXPECT_EQ(DescribeAge(kNow, kNow - 10 * 60000), "less than an hour ago");
  EXPECT_EQ(DescribeAge(kNow, kNow - kHourMs), "1 hour ago");
  EXPECT_EQ(DescribeAge(kNow, kNow - 5 * kHourMs), "5 hours ago");
  EXPECT_EQ(DescribeAge(kNow, kNow - kDayMs - kHourMs), "yesterday");
  EXPECT_EQ(DescribeAge(kNow, kNow - 3 * kDayMs), "3 days ago");
  EXPECT_EQ(DescribeAge(kNow, 0), "at an unknown time");
  EXPECT_TRUE(IsCrashDumpName("0b5f7c1e-1234.dmp"));
  EXPECT_FALSE(IsCrashDumpName("settings.dat"));
  EXPECT_FALSE(IsCrashDumpName(".dmp"));
}

}  // namespace
}  // namespace veyra::reliability
