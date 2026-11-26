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

}  // namespace veyra::passwords
