// Covers: SYNC-030 (libsodium primitives: XChaCha20-Poly1305, HKDF-SHA256), ARC-022 (OS keystore),
// PWD-003 (keystore part). Vectors: RFC 5869 and server/veyra-sync/synccrypto/testdata/vectors.json
// (the Go reference of docs/SYNC_PROTOCOL.md).

#include "app/services/crypto/crypto.h"

#include <cstdlib>
#include <filesystem>
#include <string>

#include "app/services/util/utf8_path.h"
#include "tests/gtest/include/gtest/gtest.h"

using veyra::crypto::Bytes;

namespace {

Bytes FromHex(std::string_view hex) {
  Bytes out;
  for (size_t i = 0; i + 1 < hex.size(); i += 2) {
    out.push_back(static_cast<uint8_t>(std::stoi(std::string(hex.substr(i, 2)), nullptr, 16)));
  }
  return out;
}

std::string ToHex(const Bytes& b) {
  static const char* kDigits = "0123456789abcdef";
  std::string s;
  for (uint8_t c : b) {
    s += kDigits[c >> 4];
    s += kDigits[c & 15];
  }
  return s;
}

Bytes Str(std::string_view s) { return Bytes(s.begin(), s.end()); }

// vectors.json values used below.
constexpr char kArk[] = "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f";
constexpr char kRecoveryMaster[] =
    "4baa1f192c69430e59f24f5b8f1deeefe9238656f7fa9b43619db0f3b7167675";
constexpr char kRecoveryWrapKey[] =
    "d163b11db766e1ff5b51ef7f7babf967a07ff7e8ba4a9d98a410cde5d5dcabb2";
constexpr char kRecoveryWrappedArk[] =
    "d0d1d2d3d4d5d6d7d8d9dadbdcdddedfe0e1e2e3e4e5e6e7ba8a2025c013d46bfb18b12e3a67db07150225021c22ba"
    "87876652923b554b9c79537e1eab3a3f68140ad7a87ad24893";

}  // namespace

TEST(Crypto, InitAndRandom) {
  ASSERT_TRUE(veyra::crypto::Init());
  const Bytes a = veyra::crypto::RandomBytes(32);
  const Bytes b = veyra::crypto::RandomBytes(32);
  EXPECT_EQ(a.size(), 32u);
  EXPECT_NE(a, b);
  EXPECT_TRUE(veyra::crypto::RandomBytes(0).empty());
}

TEST(Crypto, KdfMatchesRfc5869EmptySalt) {
  // RFC 5869 test case 3 (SHA-256, zero-length salt and info): first 32 bytes of the OKM.
  const Bytes ikm(22, 0x0b);
  EXPECT_EQ(ToHex(veyra::crypto::Kdf(ikm, "")),
            "8da4e775a563c18f715f802a063c5a31b8a11f5c5ee1879ec3454e5f3c738d2d");
}

TEST(Crypto, KdfMatchesSyncVectors) {
  EXPECT_EQ(ToHex(veyra::crypto::Kdf(FromHex(kArk), "veyra-sync/v1/collection/bookmarks/epoch/1/enc")),
            "15d1531c5f56b65f34426fbf281160b8e2582233afe8abfd388619580a659627");
  EXPECT_EQ(ToHex(veyra::crypto::Kdf(FromHex(kArk), "veyra-sync/v1/collection/bookmarks/epoch/1/id")),
            "8ef7dfc8888dd911576294f90e1f69287aded063b1763af5470486cdd099c182");
  EXPECT_EQ(ToHex(veyra::crypto::Kdf(FromHex(kRecoveryMaster), "veyra-sync/v1/recovery/wrap")),
            kRecoveryWrapKey);
}

TEST(Crypto, AeadOpensSyncVectorRecoveryWrap) {
  // wrapped_ark = nonce(24) || XChaCha20-Poly1305(wrap key, ARK, "veyra-sync/v1/recovery-wrap" || u32(1)).
  Bytes aad = Str("veyra-sync/v1/recovery-wrap");
  aad.insert(aad.end(), {0, 0, 0, 1});
  const auto ark = veyra::crypto::AeadDecrypt(FromHex(kRecoveryWrapKey), FromHex(kRecoveryWrappedArk), aad);
  ASSERT_TRUE(ark.has_value());
  EXPECT_EQ(ToHex(*ark), kArk);
  // Wrong epoch in the AAD, wrong key, altered byte: all rejected.
  Bytes bad_aad = aad;
  bad_aad.back() = 2;
  EXPECT_FALSE(veyra::crypto::AeadDecrypt(FromHex(kRecoveryWrapKey), FromHex(kRecoveryWrappedArk), bad_aad));
  EXPECT_FALSE(veyra::crypto::AeadDecrypt(FromHex(kArk), FromHex(kRecoveryWrappedArk), aad));
  Bytes altered = FromHex(kRecoveryWrappedArk);
  altered[30] ^= 1;
  EXPECT_FALSE(veyra::crypto::AeadDecrypt(FromHex(kRecoveryWrapKey), altered, aad));
}

TEST(Crypto, AeadRoundTrip) {
  const Bytes key = veyra::crypto::RandomBytes(32);
  const Bytes msg = Str("hello vault");
  const Bytes aad = Str("ctx");
  const Bytes sealed = veyra::crypto::AeadEncrypt(key, msg, aad);
  ASSERT_EQ(sealed.size(), 24 + msg.size() + 16);
  EXPECT_EQ(veyra::crypto::AeadDecrypt(key, sealed, aad), msg);
  // Fresh nonce per call.
  EXPECT_NE(veyra::crypto::AeadEncrypt(key, msg, aad), sealed);
  // Empty plaintext works; short input and bad keys fail.
  const Bytes empty = veyra::crypto::AeadEncrypt(key, {}, {});
  EXPECT_EQ(veyra::crypto::AeadDecrypt(key, empty, {}), Bytes{});
  EXPECT_FALSE(veyra::crypto::AeadDecrypt(key, Bytes(39, 0), aad));
  EXPECT_TRUE(veyra::crypto::AeadEncrypt(Bytes(31, 1), msg, aad).empty());
  EXPECT_FALSE(veyra::crypto::AeadDecrypt(Bytes(31, 1), sealed, aad));
}

TEST(Crypto, Wipe) {
  Bytes b = {1, 2, 3};
  veyra::crypto::Wipe(b);
  EXPECT_TRUE(b.empty());
  std::string s = "secret";
  veyra::crypto::Wipe(s);
  EXPECT_TRUE(s.empty());
}

TEST(Crypto, KeystoreRejectsBadNames) {
  EXPECT_FALSE(veyra::crypto::KeystorePut("", {1}));
  EXPECT_FALSE(veyra::crypto::KeystorePut("..", {1}));
  EXPECT_FALSE(veyra::crypto::KeystorePut("a/b", {1}));
  EXPECT_FALSE(veyra::crypto::KeystorePut("a\\b", {1}));
  EXPECT_FALSE(veyra::crypto::KeystorePut(std::string(129, 'a'), {1}));
  EXPECT_FALSE(veyra::crypto::KeystoreGet("a:b").has_value());
  EXPECT_FALSE(veyra::crypto::KeystoreDelete("a b"));
}

#if defined(_WIN32)
TEST(Crypto, KeystoreRoundTripWindows) {
  const auto dir = std::filesystem::temp_directory_path() / "veyra_keystore_test";
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);
  veyra::crypto::SetKeystoreRoot(veyra::PathToUtf8(dir));

  const Bytes secret = veyra::crypto::RandomBytes(32);
  ASSERT_TRUE(veyra::crypto::KeystorePut("test.item-1", secret));
  EXPECT_TRUE(std::filesystem::exists(dir / "Keystore" / "item-test.item-1.dpapi"));
  EXPECT_EQ(veyra::crypto::KeystoreGet("test.item-1"), secret);
  // Replacing keeps one file and returns the new value.
  const Bytes other = {9, 8, 7};
  ASSERT_TRUE(veyra::crypto::KeystorePut("test.item-1", other));
  EXPECT_EQ(veyra::crypto::KeystoreGet("test.item-1"), other);
  EXPECT_FALSE(std::filesystem::exists(dir / "Keystore" / "item-test.item-1.dpapi.tmp"));
  // The file is not the secret in the clear.
  EXPECT_GT(std::filesystem::file_size(dir / "Keystore" / "item-test.item-1.dpapi"), 3u);
  // A blob copied to another item name does not open (entropy bound to the name).
  std::filesystem::copy_file(dir / "Keystore" / "item-test.item-1.dpapi",
                             dir / "Keystore" / "item-test.item-2.dpapi");
  EXPECT_FALSE(veyra::crypto::KeystoreGet("test.item-2").has_value());
  // Delete, also of an item that does not exist.
  EXPECT_TRUE(veyra::crypto::KeystoreDelete("test.item-1"));
  EXPECT_FALSE(veyra::crypto::KeystoreGet("test.item-1").has_value());
  EXPECT_TRUE(veyra::crypto::KeystoreDelete("test.item-1"));
  EXPECT_TRUE(veyra::crypto::KeystoreDelete("never.there"));

  veyra::crypto::SetKeystoreRoot("");
  EXPECT_FALSE(veyra::crypto::KeystorePut("test.item-3", other));
  std::filesystem::remove_all(dir);
}
#endif

#if defined(__APPLE__)
// Touches the login Keychain, so only on request (VEYRA_TEST_KEYCHAIN=1).
TEST(Crypto, KeystoreRoundTripMac) {
  if (!std::getenv("VEYRA_TEST_KEYCHAIN")) GTEST_SKIP() << "set VEYRA_TEST_KEYCHAIN=1";
  const Bytes secret = veyra::crypto::RandomBytes(32);
  ASSERT_TRUE(veyra::crypto::KeystorePut("test.veyra-unit", secret));
  EXPECT_EQ(veyra::crypto::KeystoreGet("test.veyra-unit"), secret);
  EXPECT_TRUE(veyra::crypto::KeystoreDelete("test.veyra-unit"));
  EXPECT_FALSE(veyra::crypto::KeystoreGet("test.veyra-unit").has_value());
}
#endif
