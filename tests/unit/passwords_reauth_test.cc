// Covers: PWD-003 (which Windows prompt confirms the user: Windows Hello first, the account password
// as fallback; the decision only, no prompt is ever shown by a test)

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
