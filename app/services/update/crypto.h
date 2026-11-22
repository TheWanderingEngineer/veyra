// Ed25519 signatures (RFC 8032, via Monocypher 4.0.2) and the text encodings
// used by update manifests (UPD-002, ADR-0004). No CEF dependency; shared by
// the browser, the launcher/installer and veyra_release_tool.
//
// Every signed message starts with a domain-separation prefix so a signature
// made for one purpose (a manifest) can never be replayed as another (a
// package): see kManifestDomain / kPackageDomain in manifest.h / package.h.

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::update {

using PublicKey = std::array<uint8_t, 32>;
using SecretSeed = std::array<uint8_t, 32>;
using Signature = std::array<uint8_t, 64>;

// Lowercase hex. Decoding accepts both cases and fails on anything else.
std::string ToHex(const uint8_t* data, size_t size);
template <size_t N>
std::string ToHex(const std::array<uint8_t, N>& a) {
  return ToHex(a.data(), N);
}
bool FromHex(std::string_view hex, std::vector<uint8_t>* out);
template <size_t N>
bool FromHexExact(std::string_view hex, std::array<uint8_t, N>* out) {
  std::vector<uint8_t> v;
  if (hex.size() != 2 * N || !FromHex(hex, &v)) return false;
  std::copy(v.begin(), v.end(), out->begin());
  return true;
}

// Standard base64 with padding (RFC 4648). Decoding is strict: no
// whitespace, correct padding, no trailing bits.
std::string Base64Encode(const uint8_t* data, size_t size);
bool Base64Decode(std::string_view text, std::vector<uint8_t>* out);

// Derives the public key of |seed| (the 32-byte private key of RFC 8032).
PublicKey Ed25519PublicKey(const SecretSeed& seed);
Signature Ed25519Sign(const SecretSeed& seed, std::string_view message);
bool Ed25519Verify(const PublicKey& key, std::string_view message,
                   const Signature& signature);

// Short key identifier shown in errors and written next to signatures:
// first 8 bytes of SHA-256(public key), hex.
std::string KeyId(const PublicKey& key);

// The keys a build trusts. |hex_keys| is the build's embedded list
// (VEYRA_UPDATE_PUBLIC_KEYS, null-terminated). Invalid entries are skipped.
std::vector<PublicKey> ParseTrustedKeys(const char* const* hex_keys);
// Parses a public-key file (resources/update/update_public_key.txt format:
// "ed25519:<hex>" lines, '#' comments). Placeholder or invalid -> empty.
std::vector<PublicKey> ParsePublicKeyFile(std::string_view text);
std::string FormatPublicKeyFile(const PublicKey& key);
// Secret-key file written by `veyra_release_tool keygen`.
std::optional<SecretSeed> ParseSecretKeyFile(std::string_view text);
std::string FormatSecretKeyFile(const SecretSeed& seed);

// Verifies |signature| over |message| with any of |keys|.
bool VerifyWithAny(const std::vector<PublicKey>& keys, std::string_view message,
                   const Signature& signature);

}  // namespace veyra::update
