// Covers: VLT-004, VLT-015: chunk geometry of Veyra Vault content (docs/VAULT_SPEC.md §4.6) at the edge sizes of
// the vectors group 5, and the HTTP Range mapping of veyra://vault-file (§11.5).

#include "app/features/vault/core/chunk_layout.h"

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::vault;

namespace {

struct Geo {
  uint64_t size;
  uint32_t n;
  uint64_t r;
  uint64_t p;
};

}  // namespace

TEST(VaultChunkLayout, EdgeSizes) {
  const uint64_t cs = kChunkSize;
  const Geo cases[] = {
      {0, 1, 0, 256},
      {1, 1, 1, 256},
      {255, 1, 255, 256},
      {256, 1, 256, 512},
      {65535, 1, 65535, 65536},
      {65536, 1, 65536, 131072},
      {65537, 1, 65537, 131072},
      {cs - 1, 1, cs - 1, cs},
      {cs, 1, cs, cs + 65536},
      {cs + 1, 2, 1, 256},
      {2 * cs + 5, 3, 5, 256},
  };
  for (const Geo& g : cases) {
    EXPECT_EQ(ChunkCount(g.size), g.n) << g.size;
    EXPECT_EQ(LastPlainSize(g.size), g.r) << g.size;
    EXPECT_EQ(LastPaddedSize(g.size), g.p) << g.size;
    EXPECT_EQ(CipherSize(g.size), (g.n - 1) * kChunkStride + g.p + 41) << g.size;
    EXPECT_TRUE(PlausibleGeometry(CipherSize(g.size), g.n)) << g.size;
    for (uint32_t i = 0; i < g.n; ++i) {
      EXPECT_EQ(ChunkPlainSize(g.size, i), i + 1 < g.n ? cs : g.r);
      EXPECT_EQ(ChunkCipherSize(g.size, i), i + 1 < g.n ? kChunkStride : g.p + 41);
      EXPECT_EQ(ChunkCipherOffset(i), i * kChunkStride);
    }
  }
  EXPECT_EQ(CipherSize(0), 297u);
  EXPECT_EQ(kChunkStride, 4194345u);
  EXPECT_EQ(kMaxChunkCipher, 4259881u);
  EXPECT_FALSE(PlausibleGeometry(296, 1));
  EXPECT_FALSE(PlausibleGeometry(kMaxChunkCipher + 1, 1));
  EXPECT_FALSE(PlausibleGeometry(kChunkStride + 296, 2));
  EXPECT_FALSE(PlausibleGeometry(1000, 0));
  EXPECT_FALSE(PlausibleGeometry(1000, kMaxChunks + 1));
}

TEST(VaultChunkLayout, RangeHeader) {
  bool bad = false;
  auto r = ParseRangeHeader("bytes=0-99", 1000, &bad);
  ASSERT_TRUE(r);
  EXPECT_EQ(r->first, 0u);
  EXPECT_EQ(r->last, 99u);
  r = ParseRangeHeader("bytes=500-", 1000, &bad);
  ASSERT_TRUE(r);
  EXPECT_EQ(r->first, 500u);
  EXPECT_EQ(r->last, 999u);
  r = ParseRangeHeader("bytes=-100", 1000, &bad);
  ASSERT_TRUE(r);
  EXPECT_EQ(r->first, 900u);
  EXPECT_EQ(r->last, 999u);
  r = ParseRangeHeader("bytes=-5000", 1000, &bad);
  ASSERT_TRUE(r);
  EXPECT_EQ(r->first, 0u);
  r = ParseRangeHeader("bytes=900-5000", 1000, &bad);
  ASSERT_TRUE(r);
  EXPECT_EQ(r->last, 999u);
  r = ParseRangeHeader("Bytes= 1-2", 1000, &bad);
  ASSERT_TRUE(r);
  EXPECT_EQ(r->first, 1u);
  // Out of range: 416.
  EXPECT_FALSE(ParseRangeHeader("bytes=1000-", 1000, &bad));
  EXPECT_TRUE(bad);
  EXPECT_FALSE(ParseRangeHeader("bytes=-0", 1000, &bad));
  EXPECT_TRUE(bad);
  EXPECT_FALSE(ParseRangeHeader("bytes=0-", 0, &bad));
  EXPECT_TRUE(bad);
  // Ignored (200 with the whole body): multiple ranges, other units, garbage, reversed.
  for (const char* h : {"bytes=0-1,5-6", "items=0-1", "bytes=x-1", "bytes=5-1", "bytes=", ""}) {
    EXPECT_FALSE(ParseRangeHeader(h, 1000, &bad)) << h;
    EXPECT_FALSE(bad) << h;
  }
}

TEST(VaultChunkLayout, RangeToChunks) {
  const uint64_t size = 3ull * kChunkSize + 10;
  ChunkSpan s = ChunksForRange(size, {0, 99});
  EXPECT_EQ(s.first_chunk, 0u);
  EXPECT_EQ(s.last_chunk, 0u);
  EXPECT_EQ(s.skip_in_first, 0u);
  EXPECT_EQ(s.take_total, 100u);
  s = ChunksForRange(size, {kChunkSize - 1, kChunkSize});
  EXPECT_EQ(s.first_chunk, 0u);
  EXPECT_EQ(s.last_chunk, 1u);
  EXPECT_EQ(s.skip_in_first, kChunkSize - 1);
  EXPECT_EQ(s.take_total, 2u);
  s = ChunksForRange(size, {size - 5, size - 1});
  EXPECT_EQ(s.first_chunk, 3u);
  EXPECT_EQ(s.last_chunk, 3u);
  EXPECT_EQ(s.skip_in_first, 5u);
  EXPECT_EQ(s.take_total, 5u);
  s = ChunksForRange(size, {kChunkSize * 2, size + 100});  // Clamped.
  EXPECT_EQ(s.last_chunk, 3u);
  EXPECT_EQ(s.take_total, kChunkSize + 10);
}
