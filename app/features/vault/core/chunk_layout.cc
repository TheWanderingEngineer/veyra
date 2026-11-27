#include "app/features/vault/core/chunk_layout.h"

#include <cctype>
#include <string>

namespace veyra::vault {

namespace {

std::string_view Trim(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
  return s;
}

// Digits only, no sign, fits in uint64.
bool ParseU64(std::string_view s, uint64_t* out) {
  if (s.empty() || s.size() > 19) return false;
  uint64_t v = 0;
  for (char c : s) {
    if (c < '0' || c > '9') return false;
    v = v * 10 + static_cast<uint64_t>(c - '0');
  }
  *out = v;
  return true;
}

}  // namespace

std::optional<ByteRange> ParseRangeHeader(std::string_view header, uint64_t size, bool* unsatisfiable) {
  if (unsatisfiable) *unsatisfiable = false;
  header = Trim(header);
  if (header.size() < 6) return std::nullopt;
  std::string unit(header.substr(0, 6));
  for (char& c : unit) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  if (unit != "bytes=") return std::nullopt;
  std::string_view spec = Trim(header.substr(6));
  if (spec.find(',') != std::string_view::npos) return std::nullopt;  // Multiple ranges: serve it whole.
  const size_t dash = spec.find('-');
  if (dash == std::string_view::npos) return std::nullopt;
  const std::string_view a = Trim(spec.substr(0, dash));
  const std::string_view b = Trim(spec.substr(dash + 1));
  ByteRange r;
  if (a.empty()) {
    uint64_t n = 0;
    if (!ParseU64(b, &n)) return std::nullopt;
    if (n == 0 || size == 0) {
      if (unsatisfiable) *unsatisfiable = true;
      return std::nullopt;
    }
    r.first = n >= size ? 0 : size - n;
    r.last = size - 1;
    return r;
  }
  uint64_t first = 0;
  if (!ParseU64(a, &first)) return std::nullopt;
  uint64_t last = size == 0 ? 0 : size - 1;
  if (!b.empty()) {
    if (!ParseU64(b, &last) || last < first) return std::nullopt;  // Invalid: ignore the header.
    if (size > 0 && last >= size) last = size - 1;
  }
  if (first >= size) {
    if (unsatisfiable) *unsatisfiable = true;
    return std::nullopt;
  }
  r.first = first;
  r.last = last;
  return r;
}

ChunkSpan ChunksForRange(uint64_t plain_size, ByteRange range) {
  ChunkSpan s;
  if (plain_size == 0 || range.first > range.last || range.first >= plain_size) return s;
  if (range.last >= plain_size) range.last = plain_size - 1;
  s.first_chunk = static_cast<uint32_t>(range.first / kChunkSize);
  s.last_chunk = static_cast<uint32_t>(range.last / kChunkSize);
  s.skip_in_first = range.first - static_cast<uint64_t>(s.first_chunk) * kChunkSize;
  s.take_total = range.last - range.first + 1;
  return s;
}

}  // namespace veyra::vault
