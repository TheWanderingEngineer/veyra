// OS pieces of the password manager (PWD-003): re-authentication of the computer's user before a
// password is shown, copied, edited or exported, and the clipboard for copied passwords.
//
// Windows (os_auth_win.cc; which prompt: core/reauth_policy.h): Windows Hello (UserConsentVerifier
// through IUserConsentVerifierInterop, parented to the browser window: PIN, fingerprint or face)
// when Windows says it is available for the user; otherwise, or when Hello cannot ask, the Windows
// Security credential prompt (CredUIPromptForWindowsCredentials, current user only), the typed
// password checked with LogonUser and wiped right away; an account without a password passes
// (nothing to ask), as in Chromium. Cancelling Hello, or too many wrong tries, is the answer. No
// automated test shows either prompt (the test switch skips re-authentication). macOS (os_auth_mac.mm):
// LocalAuthentication, LAPolicyDeviceOwnerAuthentication (Touch ID or the login password); a Mac
// without a login password passes.
//
// Clipboard: copied passwords are excluded from Windows clipboard history and cloud clipboard
// (and marked concealed on macOS), and cleared after 30 s if the clipboard still holds them.

#pragma once

#include <cstdint>
#include <string>

namespace veyra::passwords {

enum class AuthResult { kOk, kCancelled, kFailed };

// Blocks until the user answered: call it off the UI thread. |parent| is the native window the
// prompt belongs to (HWND on Windows), or null. Never logs what was typed.
AuthResult AuthenticateUser(void* parent, const std::string& reason_utf8);

// "windows", "mac" or "none" (no prompt on this platform: re-auth always fails).
const char* ReauthPlatform();

// The native window in front if it belongs to this process (the prompt's parent), or null.
void* ForegroundWindowOfThisProcess();

// Changes whenever the screen locked or the computer went to sleep since the process started (macOS: the
// screensaver/lock and sleep notifications, watched from the first call on; Windows: always 0, see KNOWN_GAPS).
// A re-authentication granted in another epoch no longer counts (core/reauth_policy.h GraceCovers). UI thread.
uint64_t ReauthLockEpoch();

// UI thread. Returns a token for ClearClipboardIfUnchanged, 0 on failure.
uint64_t CopyToClipboard(const std::string& text_utf8, bool sensitive);
// Clears the clipboard if nothing was copied since |token|.
void ClearClipboardIfUnchanged(uint64_t token);

}  // namespace veyra::passwords
