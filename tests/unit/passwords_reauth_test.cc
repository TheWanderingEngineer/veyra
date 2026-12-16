// Covers: PWD-003 (which Windows prompt confirms the user: Windows Hello first, the account password
// as fallback; the decision only, no prompt is ever shown by a test), OSM-004 (the reason per action, the grace
// period choices and when a success stops counting)

#include <cctype>
#include <string>

#include "app/features/passwords/core/reauth_policy.h"

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::passwords;

TEST(PasswordsReauth, FirstStep) {
  EXPECT_EQ(FirstStep(HelloAvailability::kAvailable), ReauthStep::kUseHello);
  // No Hello for this user or computer: the account password prompt.
  EXPECT_EQ(FirstStep(HelloAvailability::kNotConfiguredForUser), ReauthStep::kUsePasswordPrompt);
  EXPECT_EQ(FirstStep(HelloAvailability::kDeviceNotPresent), ReauthStep::kUsePasswordPrompt);
  EXPECT_EQ(FirstStep(HelloAvailability::kDisabledByPolicy), ReauthStep::kUsePasswordPrompt);
  EXPECT_EQ(FirstStep(HelloAvailability::kDeviceBusy), ReauthStep::kUsePasswordPrompt);
  EXPECT_EQ(FirstStep(HelloAvailability::kError), ReauthStep::kUsePasswordPrompt);
}

TEST(PasswordsReauth, AfterHello) {
  EXPECT_EQ(AfterHello(HelloResult::kVerified), ReauthStep::kSucceeded);
  // The user's answer stands: no second prompt after cancelling or too many wrong tries.
  EXPECT_EQ(AfterHello(HelloResult::kCanceled), ReauthStep::kCancelled);
  EXPECT_EQ(AfterHello(HelloResult::kRetriesExhausted), ReauthStep::kFailed);
  // Hello could not ask: fall back to the account password.
  EXPECT_EQ(AfterHello(HelloResult::kDeviceNotPresent), ReauthStep::kUsePasswordPrompt);
  EXPECT_EQ(AfterHello(HelloResult::kNotConfiguredForUser), ReauthStep::kUsePasswordPrompt);
  EXPECT_EQ(AfterHello(HelloResult::kDisabledByPolicy), ReauthStep::kUsePasswordPrompt);
  EXPECT_EQ(AfterHello(HelloResult::kDeviceBusy), ReauthStep::kUsePasswordPrompt);
  EXPECT_EQ(AfterHello(HelloResult::kError), ReauthStep::kUsePasswordPrompt);
}

TEST(PasswordsReauth, ReasonPerAction) {
  // macOS completes "Veyra is trying to …": lowercase, no full stop.
  EXPECT_EQ(ReauthReason(ReauthAction::kShow, true), "show a saved password");
  EXPECT_EQ(ReauthReason(ReauthAction::kCopy, true), "copy a saved password");
  EXPECT_EQ(ReauthReason(ReauthAction::kEdit, true), "change a saved password");
  EXPECT_EQ(ReauthReason(ReauthAction::kExport, true), "export your saved passwords");
  // Windows shows the text alone: a whole sentence.
  EXPECT_EQ(ReauthReason(ReauthAction::kShow, false), "Veyra needs to confirm it's you to show a saved password.");
  EXPECT_EQ(ReauthReason(ReauthAction::kExport, false),
            "Veyra needs to confirm it's you to export your saved passwords.");
  for (ReauthAction a : {ReauthAction::kShow, ReauthAction::kCopy, ReauthAction::kEdit, ReauthAction::kExport}) {
    const std::string mac = ReauthReason(a, true);
    EXPECT_TRUE(!mac.empty() && mac.back() != '.' && std::islower(static_cast<unsigned char>(mac[0])));
    EXPECT_NE(ReauthReason(a, false).find(mac), std::string::npos);  // the same words on both
  }
}

TEST(PasswordsReauth, GraceChoices) {
  EXPECT_EQ(kDefaultGraceMinutes, 5);
  for (int m : {1, 5, 15}) {
    EXPECT_TRUE(IsGraceChoice(m));
    EXPECT_EQ(NormalizeGraceMinutes(m), m);
  }
  for (int64_t m : {int64_t{0}, int64_t{-1}, int64_t{2}, int64_t{10}, int64_t{60}, int64_t{1} << 40}) {
    EXPECT_FALSE(IsGraceChoice(m));
    EXPECT_EQ(NormalizeGraceMinutes(m), 5);
  }
}

TEST(PasswordsReauth, GraceCovers) {
  const int64_t t = 1'000'000;
  EXPECT_EQ(GraceEnds(t, 1), t + 60'000);
  EXPECT_EQ(GraceEnds(t, 15), t + 900'000);
  EXPECT_EQ(GraceEnds(t, 7), t + 300'000);  // not a choice: the default
  const int64_t until = GraceEnds(t, 5);
  EXPECT_TRUE(GraceCovers(t, until, 3, 3));
  EXPECT_TRUE(GraceCovers(until - 1, until, 3, 3));
  EXPECT_FALSE(GraceCovers(until, until, 3, 3));  // ran out
  EXPECT_FALSE(GraceCovers(t, until, 3, 4));      // the screen locked (or the Mac slept) since
  EXPECT_FALSE(GraceCovers(t, 0, 0, 0));          // never confirmed
}
