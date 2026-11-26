// Username and password rules of sync accounts (docs/SYNC_PROTOCOL.md 2 / SYNC_ACCOUNTS_SPEC.md B.1):
// usernames [a-z0-9][a-z0-9._-]{2,31} after lowercasing ASCII; passwords ≥ 10 characters (code points
// of the NFC form) and not weak (a simple strength estimate: length, character classes, a list of
// common passwords and patterns, not the username). The password never leaves the device. No CEF.

#pragma once

#include <string>
#include <string_view>

namespace veyra::sync {

// Lowercases ASCII letters and checks the format. "" if invalid.
std::string NormalizeUsername(std::string_view username);

struct PasswordCheck {
  bool ok = false;
  int score = 0;        // 0 (very weak) .. 4 (strong)
  std::string problem;  // user-visible reason when !ok, else ""
};

// |password| as typed (UTF-8); |username| normalized or "".
PasswordCheck CheckPassword(std::string_view password, std::string_view username);

}  // namespace veyra::sync
