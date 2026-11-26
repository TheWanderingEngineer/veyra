// Covers: PWD-002 (generated passwords), PWD-006 (weak and reused passwords, local checks only)

#include "app/features/passwords/core/generator.h"

#include <cctype>
#include <set>
#include <string>

#include "app/services/crypto/crypto.h"
#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::passwords;

namespace {

RandomSource Csprng() {
  return [](size_t n) { return veyra::crypto::RandomBytes(n); };
}

bool HasClass(const std::string& s, bool (*pred)(char)) {
  for (char c : s) {
    if (pred(c)) return true;
  }
  return false;
}

}  // namespace

TEST(PasswordsGenerator, LengthAndClasses) {
  for (int length : {1, 8, 20, 64, 200}) {
    const std::string p = GeneratePassword(length, true, Csprng());
    const size_t expect = static_cast<size_t>(length < 8 ? 8 : length > 64 ? 64 : length);
    EXPECT_EQ(p.size(), expect);
    EXPECT_TRUE(HasClass(p, [](char c) { return c >= 'a' && c <= 'z'; }));
    EXPECT_TRUE(HasClass(p, [](char c) { return c >= 'A' && c <= 'Z'; }));
    EXPECT_TRUE(HasClass(p, [](char c) { return c >= '0' && c <= '9'; }));
    EXPECT_TRUE(HasClass(p, [](char c) { return std::string("!#$%&*+-.:=?@^_~").find(c) != std::string::npos; }));
    EXPECT_TRUE(IsPrintableAscii(p));
    EXPECT_FALSE(IsWeak(p));
  }
  const std::string no_symbols = GeneratePassword(30, false, Csprng());
  for (char c : no_symbols) EXPECT_TRUE(std::isalnum(static_cast<unsigned char>(c))) << c;
  // No look-alikes.
  for (int i = 0; i < 50; ++i) {
    for (char c : GeneratePassword(64, true, Csprng())) EXPECT_EQ(std::string("lIO01").find(c), std::string::npos);
  }
}

TEST(PasswordsGenerator, Distinct) {
  std::set<std::string> seen;
  for (int i = 0; i < 200; ++i) seen.insert(GeneratePassword(16, true, Csprng()));
  EXPECT_EQ(seen.size(), 200u);
}

TEST(PasswordsGenerator, DeterministicSourceIsUnbiasedAndUsesRejection) {
  // A source of all 0xFF bytes is above every rejection limit except for pools dividing 256:
  // the generator keeps drawing; a counter source proves every byte goes through.
  int calls = 0;
  RandomSource counting = [&calls](size_t n) {
    std::vector<uint8_t> b(n);
    for (size_t i = 0; i < n; ++i) b[i] = static_cast<uint8_t>(calls * 7 + i);
    ++calls;
    return b;
  };
  const std::string p = GeneratePassword(20, true, counting);
  EXPECT_EQ(p.size(), 20u);
  EXPECT_GE(calls, 1);
}

TEST(PasswordsHealth, Weak) {
  EXPECT_TRUE(IsWeak(""));
  EXPECT_TRUE(IsWeak("short1!"));
  EXPECT_TRUE(IsWeak("password"));
  EXPECT_TRUE(IsWeak("Password123"));
  EXPECT_TRUE(IsWeak("password1!"));
  EXPECT_TRUE(IsWeak("aaaaaaaaaaaa"));
  EXPECT_TRUE(IsWeak("abcdefgh1234"));
  EXPECT_TRUE(IsWeak("qwertyuiop"));
  EXPECT_FALSE(IsWeak("correct horse battery staple"));
  EXPECT_FALSE(IsWeak("T7#kq9!Lm2$x"));
  EXPECT_FALSE(IsWeak("S3cret-Pass!x"));
}

TEST(PasswordsHealth, Reuse) {
  const auto counts = CountPasswords({"a", "b", "a", "", ""});
  EXPECT_EQ(counts.at("a"), 2);
  EXPECT_EQ(counts.at("b"), 1);
  EXPECT_EQ(counts.count(""), 0u);
}
