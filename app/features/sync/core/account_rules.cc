#include "app/features/sync/core/account_rules.h"

#include <cmath>
#include <set>

namespace veyra::sync {

namespace {

// Lowercased; checked against the password with its trailing digits/symbols removed as well.
constexpr const char* kCommon[] = {
    "password", "passw0rd", "123456789", "1234567890", "12345678", "qwertyuiop", "qwerty",
    "letmein", "iloveyou", "welcome", "admin", "administrator", "monkey", "dragon", "football",
    "baseball", "sunshine", "princess", "shadow", "superman", "master", "michael", "trustno1",
    "starwars", "whatever", "freedom", "password1", "qwerty123", "abc123", "1q2w3e4r", "zaq12wsx",
    "asdfghjkl", "zxcvbnm", "changeme", "secret", "veyra", "veyrasync", "computer", "internet",
    "hello", "loveyou", "charlie", "jordan", "liverpool", "chelsea", "arsenal", "pokemon",
    "minecraft", "batman", "summer", "winter", "spring", "autumn", "access", "login", "default",
    "qazwsx", "111111", "000000", "123123", "654321", "987654321", "aaaaaa", "google", "facebook",
};

size_t CodePoints(std::string_view s) {
  size_t n = 0;
  for (unsigned char c : s) {
    if ((c & 0xc0) != 0x80) ++n;
  }
  return n;
}

std::string Lower(std::string_view s) {
  std::string out(s);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

// "aaaa", "1234", "abcd", "4321": runs of repeated or sequential characters only.
bool IsTrivialRun(std::string_view s) {
  if (s.size() < 2) return true;
  const int d = static_cast<unsigned char>(s[1]) - static_cast<unsigned char>(s[0]);
  if (d < -1 || d > 1) return false;
  for (size_t i = 2; i < s.size(); ++i) {
    if (static_cast<unsigned char>(s[i]) - static_cast<unsigned char>(s[i - 1]) != d) return false;
  }
  return true;
}

}  // namespace

std::string NormalizeUsername(std::string_view in) {
  std::string u = Lower(in);
  if (u.size() < 3 || u.size() > 32) return {};
  for (size_t i = 0; i < u.size(); ++i) {
    const char c = u[i];
    const bool alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    if (i == 0 ? !alnum : !(alnum || c == '.' || c == '_' || c == '-')) return {};
  }
  return u;
}

PasswordCheck CheckPassword(std::string_view password, std::string_view username) {
  PasswordCheck r;
  const size_t len = CodePoints(password);
  if (len < 10) {
    r.problem = "Use at least 10 characters.";
    return r;
  }
  if (len > 1024) {
    r.problem = "That password is too long.";
    return r;
  }
  const std::string lower = Lower(password);
  if (!username.empty() && lower.find(username) != std::string::npos) {
    r.problem = "Don't use your username in the password.";
    return r;
  }
  // Strip trailing digits and symbols ("password123!" -> "password").
  std::string core = lower;
  while (!core.empty() && !((core.back() >= 'a' && core.back() <= 'z') ||
                            static_cast<unsigned char>(core.back()) >= 0x80)) {
    core.pop_back();
  }
  for (const char* common : kCommon) {
    if (lower == common || core == common) {
      r.problem = "That password is too common.";
      return r;
    }
  }
  if (IsTrivialRun(lower)) {
    r.problem = "That password is too easy to guess.";
    return r;
  }
  std::set<char32_t> distinct;
  bool lowerc = false, upperc = false, digit = false, symbol = false, other = false;
  for (unsigned char c : password) {
    if (c >= 0x80) {
      other = true;
    } else if (c >= 'a' && c <= 'z') {
      lowerc = true;
    } else if (c >= 'A' && c <= 'Z') {
      upperc = true;
    } else if (c >= '0' && c <= '9') {
      digit = true;
    } else {
      symbol = true;
    }
    distinct.insert(c);
  }
  if (distinct.size() < 5) {
    r.problem = "Use more different characters.";
    return r;
  }
  // Rough entropy estimate: length x log2(pool size), capped by the distinct characters.
  int pool = (lowerc ? 26 : 0) + (upperc ? 26 : 0) + (digit ? 10 : 0) + (symbol ? 33 : 0) +
             (other ? 100 : 0);
  const double bits = static_cast<double>(len) * std::log2(static_cast<double>(pool > 1 ? pool : 2)) *
                      (distinct.size() < len ? 0.5 + 0.5 * static_cast<double>(distinct.size()) /
                                                         static_cast<double>(len)
                                             : 1.0);
  r.score = bits < 40 ? 1 : bits < 55 ? 2 : bits < 75 ? 3 : 4;
  if (r.score < 2) {
    r.problem = "Make it longer or mix letters, numbers and symbols.";
    return r;
  }
  r.ok = true;
  return r;
}

}  // namespace veyra::sync
