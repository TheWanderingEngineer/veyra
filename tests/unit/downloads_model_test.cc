// Covers: DL-001 (download states), DL-005 (progress event throttling)

#include "app/features/downloads/core/download_model.h"

#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::downloads {
namespace {

TEST(DownloadsModelTest, StateNamesRoundTrip) {
  for (State s : {State::kInProgress, State::kPaused, State::kComplete, State::kCancelled,
                  State::kInterrupted}) {
    EXPECT_EQ(StateFromName(StateName(s)), s);
  }
  EXPECT_FALSE(StateFromName("bogus").has_value());
  EXPECT_EQ(StateName(State::kInProgress), "in_progress");
  EXPECT_TRUE(IsActive(State::kInProgress));
  EXPECT_TRUE(IsActive(State::kPaused));
  EXPECT_FALSE(IsActive(State::kComplete));
  EXPECT_FALSE(IsActive(State::kInterrupted));
}

TEST(DownloadsModelTest, DangerFromIntIsCautious) {
  EXPECT_EQ(DangerFromInt(0), Danger::kSafe);
  EXPECT_EQ(DangerFromInt(1), Danger::kArchive);
  EXPECT_EQ(DangerFromInt(2), Danger::kDangerous);
  EXPECT_EQ(DangerFromInt(42), Danger::kDangerous);
  EXPECT_EQ(DangerFromInt(-1), Danger::kDangerous);
  EXPECT_EQ(DangerName(Danger::kArchive), "archive");
}

TEST(DownloadsModelTest, BaseName) {
  EXPECT_EQ(BaseName("C:\\Users\\x\\Downloads\\a.txt"), "a.txt");
  EXPECT_EQ(BaseName("/tmp/dl/b.zip"), "b.zip");
  EXPECT_EQ(BaseName("c.pdf"), "c.pdf");
  EXPECT_EQ(BaseName("dir/"), "");
}

TEST(DownloadsModelTest, ThrottleLimitsProgressPerDownload) {
  ProgressThrottle t(250);
  EXPECT_TRUE(t.ShouldEmit(1, 1000, false));
  EXPECT_FALSE(t.ShouldEmit(1, 1100, false));
  EXPECT_FALSE(t.ShouldEmit(1, 1249, false));
  EXPECT_TRUE(t.ShouldEmit(1, 1250, false));
  EXPECT_EQ(t.NextAllowed(1), 1500);
  // Another download has its own budget.
  EXPECT_TRUE(t.ShouldEmit(2, 1260, false));
  // State changes always pass and restart the interval.
  EXPECT_TRUE(t.ShouldEmit(1, 1300, true));
  EXPECT_FALSE(t.ShouldEmit(1, 1400, false));
  // A clock that went backwards does not block events forever.
  EXPECT_TRUE(t.ShouldEmit(1, 10, false));
  t.Forget(1);
  EXPECT_EQ(t.NextAllowed(1), 0);
  EXPECT_TRUE(t.ShouldEmit(1, 11, false));
}

}  // namespace
}  // namespace veyra::downloads
