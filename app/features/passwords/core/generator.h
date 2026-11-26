// Password generator and strength checks (PWD-002 generated passwords, PWD-006 health). No CEF
// dependency (unit tested: tests/unit/passwords_generator_test.cc). Randomness comes from the
// caller (the feature passes crypto::RandomBytes, libsodium's CSPRNG); every character is drawn
// without modulo bias.

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace veyra::passwords {

inline constexpr int kMinGeneratedLength = 8;
inline constexpr int kMaxGeneratedLength = 64;
inline constexpr int kDefaultGeneratedLength = 20;

// Fills |n| random bytes.
using RandomSource = std::function<std::vector<uint8_t>(size_t n)>;

// |length| is clamped to [8, 64]. Lowercase, uppercase and digits (without the look-alikes
// l, I, O, 0, 1), plus symbols when |symbols|; at least one character of every class.
std::string GeneratePassword(int length, bool symbols, const RandomSource& random);

// Rough strength in bits: length times log2 of the character pool, with penalties for repeats,
// sequences and dictionary-like passwords. Common passwords (a built-in list of the most used
// ones) score 0.
double EstimateBits(const std::string& password);
// Shorter than 8 characters, a common password, or under 40 estimated bits.
bool IsWeak(const std::string& password);

// Printable ASCII only (generated passwords sent back from the UI).
bool IsPrintableAscii(const std::string& s);

// Reuse: for each password the number of entries holding it (keys are the passwords; callers
// wipe the map).
std::map<std::string, int> CountPasswords(const std::vector<std::string>& passwords);

}  // namespace veyra::passwords
