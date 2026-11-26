#include "app/features/passwords/core/generator.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

namespace veyra::passwords {
namespace {

constexpr std::string_view kLower = "abcdefghijkmnopqrstuvwxyz";   // no l
constexpr std::string_view kUpper = "ABCDEFGHJKLMNPQRSTUVWXYZ";    // no I, O
constexpr std::string_view kDigits = "23456789";                   // no 0, 1
constexpr std::string_view kSymbols = "!#$%&*+-.:=?@^_~";

// Most used passwords (lowercase); a weak password whatever its length.
constexpr std::array<std::string_view, 60> kCommon = {
    "123456",     "password",   "123456789",  "12345678",   "12345",      "qwerty",
    "1234567",    "111111",     "1234567890", "123123",     "abc123",     "1234",
    "password1",  "iloveyou",   "1q2w3e4r",   "000000",     "qwerty123",  "zaq12wsx",
    "dragon",     "sunshine",   "princess",   "letmein",    "654321",     "monkey",
    "27653",      "1qaz2wsx",   "123321",     "qwertyuiop", "superman",   "asdfghjkl",
    "football",   "baseball",   "welcome",    "admin",      "login",      "master",
    "passw0rd",   "trustno1",   "shadow",     "michael",    "starwars",   "whatever",
    "qazwsx",     "password123", "hello",     "freedom",    "charlie",    "aa123456",
    "donald",     "secret",     "access",     "flower",     "hottie",     "loveme",
    "zxcvbnm",    "121212",     "batman",     "666666",     "7777777",    "q1w2e3r4t5",
};

// Uniform index in [0, bound) from a random byte stream, without modulo bias.
class Picker {
 public:
  explicit Picker(const RandomSource& random) : random_(random) {}
  size_t Next(size_t bound) {
    const uint32_t limit = static_cast<uint32_t>(256 - (256 % bound));
    for (;;) {
      if (pos_ >= buffer_.size()) {
        buffer_ = random_(64);
        pos_ = 0;
        if (buffer_.empty()) return 0;  // Broken source: callers check the result.
      }
      const uint32_t b = buffer_[pos_++];
      if (b < limit) return b % bound;
    }
  }

 private:
  const RandomSource& random_;
  std::vector<uint8_t> buffer_;
  size_t pos_ = 0;
};

std::string Lower(const std::string& s) {
  std::string out = s;
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

}  // namespace

std::string GeneratePassword(int length, bool symbols, const RandomSource& random) {
  length = std::clamp(length, kMinGeneratedLength, kMaxGeneratedLength);
  std::vector<std::string_view> classes = {kLower, kUpper, kDigits};
  if (symbols) classes.push_back(kSymbols);
  std::string all;
  for (std::string_view c : classes) all += c;
  Picker pick(random);
  std::string out;
  out.reserve(static_cast<size_t>(length));
  // One of each class, the rest from the whole pool, then shuffled (Fisher-Yates).
  for (std::string_view c : classes) out.push_back(c[pick.Next(c.size())]);
  while (static_cast<int>(out.size()) < length) out.push_back(all[pick.Next(all.size())]);
  for (size_t i = out.size() - 1; i > 0; --i) std::swap(out[i], out[pick.Next(i + 1)]);
  return out;
}

double EstimateBits(const std::string& password) {
  if (password.empty()) return 0;
  const std::string lower = Lower(password);
  for (std::string_view c : kCommon) {
    if (lower == c) return 0;
  }
  bool has_lower = false, has_upper = false, has_digit = false, has_symbol = false,
       has_other = false;
  for (unsigned char c : password) {
    if (c >= 'a' && c <= 'z') has_lower = true;
    else if (c >= 'A' && c <= 'Z') has_upper = true;
    else if (c >= '0' && c <= '9') has_digit = true;
    else if (c >= 0x20 && c < 0x7F) has_symbol = true;
    else has_other = true;
  }
  int pool = 0;
  if (has_lower) pool += 26;
  if (has_upper) pool += 26;
  if (has_digit) pool += 10;
  if (has_symbol) pool += 33;
  if (has_other) pool += 100;
  // Effective length: repeated characters and runs (abc, 123, aaa) count half.
  double effective = 1;
  for (size_t i = 1; i < password.size(); ++i) {
    const int d = static_cast<unsigned char>(password[i]) - static_cast<unsigned char>(password[i - 1]);
    effective += (d == 0 || d == 1 || d == -1) ? 0.5 : 1.0;
  }
  // A common password with a few characters around it ("password1!") is still weak.
  for (std::string_view c : kCommon) {
    if (c.size() >= 5 && lower.find(c) != std::string::npos) {
      effective -= static_cast<double>(c.size()) * 0.75;
    }
  }
  if (effective < 1) effective = 1;
  return effective * std::log2(static_cast<double>(pool));
}

bool IsWeak(const std::string& password) {
  return password.size() < 8 || EstimateBits(password) < 40;
}

bool IsPrintableAscii(const std::string& s) {
  for (unsigned char c : s) {
    if (c < 0x20 || c > 0x7E) return false;
  }
  return true;
}

std::map<std::string, int> CountPasswords(const std::vector<std::string>& passwords) {
  std::map<std::string, int> counts;
  for (const std::string& p : passwords) {
    if (!p.empty()) ++counts[p];
  }
  return counts;
}

}  // namespace veyra::passwords
