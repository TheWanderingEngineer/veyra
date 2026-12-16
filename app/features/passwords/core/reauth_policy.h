// Which OS prompt confirms the computer's user before a saved password is shown, copied, edited or
// exported (PWD-003), and what its answer means. No OS or CEF dependency (unit tested:
// tests/unit/passwords_reauth_test.cc); os_auth_win.cc does the calls.
//
// Windows: Windows Hello first (UserConsentVerifier: PIN, fingerprint or face, the way an account
// that signs in with Hello is used to confirm), when Windows says it is available for this user;
// otherwise, and when Hello fails for a reason other than the user's answer, the Windows Security
// credential prompt for the account password (CredUIPromptForWindowsCredentials, verified with
// LogonUser). The user cancelling Hello, or Hello giving up after too many wrong tries, is the
// answer: no second prompt.

#pragma once

#include <cstdint>
#include <string>

namespace veyra::passwords {

// UserConsentVerifierAvailability, plus kError for a failed call.
enum class HelloAvailability {
  kAvailable,
  kDeviceNotPresent,
  kNotConfiguredForUser,
  kDisabledByPolicy,
  kDeviceBusy,
  kError,
};

// UserConsentVerificationResult, plus kError for a failed call.
enum class HelloResult {
  kVerified,
  kDeviceNotPresent,
  kNotConfiguredForUser,
  kDisabledByPolicy,
  kDeviceBusy,
  kRetriesExhausted,
  kCanceled,
  kError,
};

// What to do next.
enum class ReauthStep {
  kUseHello,           // Ask Windows Hello.
  kUsePasswordPrompt,  // Ask for the account password (CredUI + LogonUser).
  kSucceeded,
  kCancelled,
  kFailed,
};

// Before any prompt: Hello when available, else the password prompt.
ReauthStep FirstStep(HelloAvailability availability);
// After Hello answered.
ReauthStep AfterHello(HelloResult result);

// ---- What is asked for, and for how long a success counts (PWD-003, OSM-004).

// What the user is about to do with saved passwords.
enum class ReauthAction { kShow, kCopy, kEdit, kExport };

// The text of the prompt. macOS (LocalAuthentication) shows "Veyra is trying to <reason>." next to the Touch ID
// picture, so its text ends that sentence; Windows Hello and the Windows Security prompt show the text alone.
std::string ReauthReason(ReauthAction action, bool mac);

// Settings: "Ask again after" 1, 5 or 15 minutes (pref passwords.reauthGraceMinutes, default 5). A success is
// remembered for that long for the profile, unless the screen locks or the computer sleeps first (the lock epoch,
// os_auth.h ReauthLockEpoch).
inline constexpr int kGraceChoicesMinutes[] = {1, 5, 15};
inline constexpr int kDefaultGraceMinutes = 5;
// A stored value that is not one of the choices counts as the default.
int NormalizeGraceMinutes(int64_t minutes);
bool IsGraceChoice(int64_t minutes);

// Whether an earlier success still covers an action at |now_ms|: it ended at |until_ms| (0: none) and was
// granted in lock epoch |granted_epoch|; the screen has been locked or the computer asleep since when the epoch
// changed.
bool GraceCovers(int64_t now_ms, int64_t until_ms, uint64_t granted_epoch, uint64_t current_epoch);
// When a success at |now_ms| stops counting.
int64_t GraceEnds(int64_t now_ms, int grace_minutes);

}  // namespace veyra::passwords
