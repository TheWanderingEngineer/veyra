// Covers: UPD-002 (Ed25519 signatures per RFC 8032, SHA-256 package hashes,
// fail-closed key handling).

#include "app/services/update/crypto.h"
#include "app/services/update/sha256.h"

#include <string>
#include <vector>

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::update;

namespace {

std::string Hex(const Sha256Digest& d) { return ToHex(d); }

std::string Bytes(const std::string& hex) {
  std::vector<uint8_t> v;
  EXPECT_TRUE(FromHex(hex, &v));
  return std::string(v.begin(), v.end());
}

struct Rfc8032Vector {
  const char* secret;
  const char* pub;
  const char* message;  // hex
  const char* signature;
};

// RFC 8032 section 7.1, TEST 1, 2, 3 and SHA(abc).
const Rfc8032Vector kVectors[] = {
    {"9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60",
     "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", "",
     "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9"
     "b46bd25bf5f0595bbe24655141438e7a100b"},
    {"4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb",
     "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "72",
     "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f1"
     "1d8c387b2eaeb4302aeeb00d291612bb0c00"},
    {"c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7",
     "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025", "af82",
     "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac18ff9b538d16f290ae67f760984d"
     "c6594a7c15e9716ed28dc027beceea1ec40a"},
    {"833fe62409237b9d62ec77587520911e9a759cec1d19755b7da901b96dca3d42",
     "ec172b93ad5e563bf4932c70e1245034c35467ef2efd4d64ebf819683467e2bf",
     "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3fe"
     "ebbd454d4423643ce80e2a9ac94fa54ca49f",
     "dc2a4459e7369633a52b1bf277839a00201009a3efbf3ecb69bea2186c26b58909351fc9ac90b3ecfdfbc7c66431"
     "e0303dca179c138ac17ad9bef1177331a704"},
};

}  // namespace

TEST(UpdateSha256, FipsVectors) {
  EXPECT_EQ(Hex(Sha256Of("")), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  EXPECT_EQ(Hex(Sha256Of("abc")), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  EXPECT_EQ(Hex(Sha256Of("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")),
            "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
  EXPECT_EQ(Hex(Sha256Of(std::string(1000000, 'a'))),
            "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

TEST(UpdateSha256, StreamingMatchesOneShot) {
  std::string data;
  for (int i = 0; i < 1000; ++i) data += static_cast<char>(i * 7);
  for (size_t chunk : {1u, 3u, 63u, 64u, 65u, 1000u}) {
    Sha256 h;
    for (size_t i = 0; i < data.size(); i += chunk) h.Update(std::string_view(data).substr(i, chunk));
    EXPECT_EQ(Hex(h.Final()), Hex(Sha256Of(data))) << chunk;
  }
}

TEST(UpdateEd25519, Rfc8032Vectors) {
  for (const auto& v : kVectors) {
    SecretSeed seed;
    PublicKey pub;
    Signature sig;
    ASSERT_TRUE(FromHexExact(v.secret, &seed));
    ASSERT_TRUE(FromHexExact(v.pub, &pub));
    ASSERT_TRUE(FromHexExact(v.signature, &sig));
    const std::string msg = Bytes(v.message);
    EXPECT_EQ(ToHex(Ed25519PublicKey(seed)), v.pub);
    EXPECT_EQ(ToHex(Ed25519Sign(seed, msg)), v.signature);
    EXPECT_TRUE(Ed25519Verify(pub, msg, sig));
  }
}

TEST(UpdateEd25519, RejectsTamperedMessageSignatureAndKey) {
  const auto& v = kVectors[2];
  SecretSeed seed;
  PublicKey pub;
  Signature sig;
  ASSERT_TRUE(FromHexExact(v.secret, &seed));
  ASSERT_TRUE(FromHexExact(v.pub, &pub));
  ASSERT_TRUE(FromHexExact(v.signature, &sig));
  const std::string msg = Bytes(v.message);
  EXPECT_FALSE(Ed25519Verify(pub, msg + "x", sig));
  std::string flipped = msg;
  flipped[0] ^= 1;
  EXPECT_FALSE(Ed25519Verify(pub, flipped, sig));
  for (size_t i : {0u, 31u, 32u, 63u}) {
    Signature bad = sig;
    bad[i] ^= 0x80;
    EXPECT_FALSE(Ed25519Verify(pub, msg, bad)) << i;
  }
  PublicKey other;
  ASSERT_TRUE(FromHexExact(kVectors[0].pub, &other));
  EXPECT_FALSE(Ed25519Verify(other, msg, sig));
  EXPECT_FALSE(Ed25519Verify(PublicKey{}, msg, sig));
}

TEST(UpdateEncoding, HexAndBase64) {
  std::vector<uint8_t> out;
  EXPECT_TRUE(FromHex("00ffA0", &out));
  EXPECT_EQ(out, (std::vector<uint8_t>{0, 255, 160}));
  EXPECT_FALSE(FromHex("0", &out));
  EXPECT_FALSE(FromHex("zz", &out));
  const uint8_t foobar[] = {'f', 'o', 'o', 'b', 'a', 'r'};
  // RFC 4648 section 10.
  const char* expected[] = {"", "Zg==", "Zm8=", "Zm9v", "Zm9vYg==", "Zm9vYmE=", "Zm9vYmFy"};
  for (size_t n = 0; n <= 6; ++n) {
    EXPECT_EQ(Base64Encode(foobar, n), expected[n]);
    ASSERT_TRUE(Base64Decode(expected[n], &out));
    EXPECT_EQ(out, std::vector<uint8_t>(foobar, foobar + n));
  }
  for (const char* bad : {"Zg=", "Zg", "Z===", "Zm9v\n", "Zm 9v", "Zh==", "Zm9=", "=Zm9", "Zg==Zg==", "Zm9v!"}) {
    EXPECT_FALSE(Base64Decode(bad, &out)) << bad;
  }
}

TEST(UpdateKeys, PlaceholderFileTrustsNothing) {
  EXPECT_TRUE(ParsePublicKeyFile("# comment\nPLACEHOLDER\n").empty());
  EXPECT_TRUE(ParsePublicKeyFile("").empty());
  EXPECT_TRUE(ParsePublicKeyFile("ed25519:1234\n").empty());
  const std::string good = std::string("ed25519:") + kVectors[0].pub;
  EXPECT_EQ(ParsePublicKeyFile(good + "\n").size(), 1u);
  // One bad line poisons the file: never "partly" trusted.
  EXPECT_TRUE(ParsePublicKeyFile(good + "\nPLACEHOLDER\n").empty());
  const char* const embedded[] = {kVectors[0].pub, "nothex", nullptr};
  EXPECT_EQ(ParseTrustedKeys(embedded).size(), 1u);
  const char* const none[] = {nullptr};
  EXPECT_TRUE(ParseTrustedKeys(none).empty());
}

TEST(UpdateKeys, KeyFilesRoundTrip) {
  SecretSeed seed;
  ASSERT_TRUE(FromHexExact(kVectors[1].secret, &seed));
  const std::optional<SecretSeed> parsed = ParseSecretKeyFile(FormatSecretKeyFile(seed));
  ASSERT_TRUE(parsed.has_value());
  EXPECT_EQ(*parsed, seed);
  const auto keys = ParsePublicKeyFile(FormatPublicKeyFile(Ed25519PublicKey(seed)));
  ASSERT_EQ(keys.size(), 1u);
  EXPECT_EQ(ToHex(keys[0]), kVectors[1].pub);
  EXPECT_EQ(KeyId(keys[0]).size(), 16u);
  EXPECT_FALSE(ParseSecretKeyFile("ed25519-secret:00\n").has_value());
  EXPECT_FALSE(ParseSecretKeyFile(FormatSecretKeyFile(seed) + "extra\n").has_value());
}
