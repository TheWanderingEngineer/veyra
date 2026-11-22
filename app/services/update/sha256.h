// Streaming SHA-256 (FIPS 180-4) for update package hashes (UPD-002).
// Package hashes are public data, so a plain portable implementation is
// enough (no secrets, no timing concerns); it is checked against the FIPS
// test vectors in tests/unit/update_crypto_test.cc. No CEF dependency.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace veyra::update {

using Sha256Digest = std::array<uint8_t, 32>;

class Sha256 {
 public:
  Sha256();
  void Update(const void* data, size_t size);
  void Update(std::string_view data) { Update(data.data(), data.size()); }
  // Finishes and returns the digest; the object must not be used afterwards
  // except through Reset().
  Sha256Digest Final();
  void Reset();

 private:
  void Block(const uint8_t* p);
  uint32_t h_[8];
  uint8_t buffer_[64];
  size_t buffered_ = 0;
  uint64_t total_ = 0;
};

Sha256Digest Sha256Of(std::string_view data);
// Hashes a whole file in chunks. False if it cannot be read.
bool Sha256File(const std::string& path, Sha256Digest* out, uint64_t* size = nullptr);

}  // namespace veyra::update
