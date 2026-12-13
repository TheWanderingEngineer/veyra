// CRX3 checks for the certificate data components (PRIV-004,
// docs/adr/0017-certificate-data-via-own-feed.md). A CRX3 file is
//   "Cr24" | uint32 LE 3 | uint32 LE header size | CrxFileHeader (protobuf) | ZIP archive
// and every proof in the header signs
//   "CRX3 SignedData\0" | uint32 LE size of signed_header_data | signed_header_data | archive.
// Veyra accepts a file only when the proof made with the component's pinned
// public key (its SHA-256, the same constant Chromium's installer policy
// pins) verifies over the whole archive, and the signed header names the
// component's ID. That is the part of Chromium's crx_file::Verify that makes
// the file trustworthy; the other proofs Google adds (publisher RSA/ECDSA)
// prove nothing more to Veyra and are not checked. No CEF dependency.

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

#include "app/features/certdata/core/rsa_verify.h"

namespace veyra::certdata {

using KeyHash = std::array<uint8_t, 32>;

struct CrxCheck {
  bool ok = false;
  std::string error;           // Short reason when !ok.
  std::string_view archive;    // The signed ZIP archive (points into the input).
};

// Checks |crx| (the whole file) against |key_hash|.
CrxCheck VerifyCrx3(std::string_view crx, const KeyHash& key_hash);

// Chromium's component/extension ID: the first 16 bytes of |key_hash|, each
// nibble written as 'a' + value ("hfnkpimlhhgieaddgfemjhofmfblmnib").
std::string CrxIdFromKeyHash(const KeyHash& key_hash);

}  // namespace veyra::certdata
