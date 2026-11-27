// Chunk geometry of Veyra Vault content (docs/VAULT_SPEC.md §4.6) and the mapping of plaintext byte
// ranges (HTTP Range of veyra://vault-file, §11.5) onto chunks. Pure arithmetic, constexpr where possible,
// shared by the uploader, the downloader and the scheme handler. Must agree with the Go reference
// (vectors group 5). CONTRACT HEADER (2026-11-27). No CEF. Covers: VLT-004, VLT-015

#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

#include "app/features/vault/core/vault_types.h"

namespace veyra::vault {

// n = max(1, ceil(plain_size / CS)).
constexpr uint32_t ChunkCount(uint64_t plain_size) {
  return plain_size == 0 ? 1u : static_cast<uint32_t>((plain_size + kChunkSize - 1) / kChunkSize);
}

// r = plain_size - (n-1)*CS: plaintext bytes of the last chunk (0..CS).
constexpr uint64_t LastPlainSize(uint64_t plain_size) {
  return plain_size - static_cast<uint64_t>(ChunkCount(plain_size) - 1) * kChunkSize;
}

// P: padded length of the last chunk. L = r + 1; L <= 65536: max(256, next power of two >= L);
// else L rounded up to a multiple of 65536.
constexpr uint64_t LastPaddedSize(uint64_t plain_size) {
  const uint64_t l = LastPlainSize(plain_size) + 1;
  if (l <= 65536) {
    uint64_t p = 256;
    while (p < l) p <<= 1;
    return p;
  }
  return (l + 65535) / 65536 * 65536;
}

// Plaintext bytes of chunk |index| before padding (CS for all but the last).
constexpr uint64_t ChunkPlainSize(uint64_t plain_size, uint32_t index) {
  return index + 1 < ChunkCount(plain_size) ? kChunkSize : LastPlainSize(plain_size);
}

// Ciphertext length of chunk |index|: stride for all but the last, P + 41 for the last.
constexpr uint64_t ChunkCipherSize(uint64_t plain_size, uint32_t index) {
  return index + 1 < ChunkCount(plain_size) ? kChunkStride : LastPaddedSize(plain_size) + kChunkOverhead;
}

// cipher_size = (n-1)*stride + P + 41.
constexpr uint64_t CipherSize(uint64_t plain_size) {
  return static_cast<uint64_t>(ChunkCount(plain_size) - 1) * kChunkStride + LastPaddedSize(plain_size) +
         kChunkOverhead;
}

// Offset of chunk |index| in the stored blob (the server's .part / content file).
constexpr uint64_t ChunkCipherOffset(uint32_t index) { return static_cast<uint64_t>(index) * kChunkStride; }

// Server-side check of CreateUpload (§6.3): is (cipher_size, chunk_count) a possible geometry?
constexpr bool PlausibleGeometry(uint64_t cipher_size, uint32_t chunk_count) {
  if (chunk_count < 1 || chunk_count > kMaxChunks) return false;
  const uint64_t head = static_cast<uint64_t>(chunk_count - 1) * kChunkStride;
  if (cipher_size <= head) return false;
  const uint64_t last = cipher_size - head;
  return last >= kMinLastCipher && last <= kMaxChunkCipher;
}

static_assert(CipherSize(0) == 297);
static_assert(ChunkCount(kChunkSize) == 1 && LastPaddedSize(kChunkSize) == kChunkSize + 65536);
static_assert(ChunkCount(kChunkSize + 1) == 2 && LastPaddedSize(kChunkSize + 1) == 256);

// ---- plaintext ranges (HTTP Range on veyra://vault-file) ----

struct ByteRange {
  uint64_t first = 0;  // inclusive
  uint64_t last = 0;   // inclusive
};

// Parses one "bytes=a-b" | "bytes=a-" | "bytes=-n" against |size|. nullopt: no / unsupported header
// (multiple ranges, other units: serve 200 with the whole body). |*unsatisfiable| set for 416.
std::optional<ByteRange> ParseRangeHeader(std::string_view header, uint64_t size, bool* unsatisfiable);

struct ChunkSpan {
  uint32_t first_chunk = 0;
  uint32_t last_chunk = 0;
  uint64_t skip_in_first = 0;  // plaintext bytes to drop from the first chunk
  uint64_t take_total = 0;     // plaintext bytes to serve
};
ChunkSpan ChunksForRange(uint64_t plain_size, ByteRange range);

}  // namespace veyra::vault
