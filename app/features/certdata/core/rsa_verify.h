// RSA signature verification for Google-signed component CRX files
// (PRIV-004, docs/adr/0016-certificate-data-via-own-feed.md). Only what a CRX3
// proof needs: an X.509 SubjectPublicKeyInfo holding an rsaEncryption key and
// an RSASSA-PKCS1-v1_5 signature over a SHA-256 digest. The arithmetic is the
// operating system's (Windows CNG / BCrypt, macOS Security.framework); this
// file only parses the public key. No CEF dependency (unit tested in
// tests/unit/certdata_test.cc).

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace veyra::certdata {

using Digest = std::array<uint8_t, 32>;

struct RsaPublicKey {
  std::string_view modulus;    // Big-endian, no leading zero byte.
  std::string_view exponent;   // Big-endian, no leading zero byte.
  std::string_view pkcs1;      // The RSAPublicKey DER inside the SPKI's BIT STRING.
  int bits = 0;
};

// Parses a DER SubjectPublicKeyInfo with the rsaEncryption algorithm (NULL
// parameters). Views point into |spki|. nullopt for anything else, trailing
// bytes, moduli outside 2048..8192 bits or exponents longer than 4 bytes.
std::optional<RsaPublicKey> ParseRsaSpki(std::string_view spki);

// True only if |signature| is a valid RSASSA-PKCS1-v1_5 / SHA-256 signature of
// |digest| under the key in |spki| (and the signature is exactly as long as
// the modulus).
bool VerifyRsaPkcs1Sha256(std::string_view spki, const Digest& digest,
                          std::string_view signature);

}  // namespace veyra::certdata
