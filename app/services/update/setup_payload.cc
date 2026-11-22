#include "app/services/update/setup_payload.h"

#include <algorithm>
#include <cstring>

#include "app/services/update/manifest.h"
#include "app/services/update/version.h"

namespace veyra::update {
namespace {

// Layout (little endian), zero padded:
//   0  magic[16]   16 offset u64   24 size u64   32 version[16]
//   48 platform[16]   64 sha256 hex[64]   128 signature[64]   192 reserved
void PutU64(std::string& out, size_t at, uint64_t v) {
  for (int i = 0; i < 8; ++i) out[at + i] = static_cast<char>((v >> (8 * i)) & 0xff);
}
uint64_t GetU64(std::string_view in, size_t at) {
  uint64_t v = 0;
  for (int i = 7; i >= 0; --i) v = (v << 8) | static_cast<uint8_t>(in[at + i]);
  return v;
}
void PutStr(std::string& out, size_t at, size_t len, std::string_view s) {
  std::memcpy(out.data() + at, s.data(), std::min(len, s.size()));
}
std::string GetStr(std::string_view in, size_t at, size_t len) {
  std::string_view f = in.substr(at, len);
  return std::string(f.substr(0, f.find('\0')));
}

}  // namespace

std::string SerializeTrailer(const SetupTrailer& t) {
  std::string out(kTrailerSize, '\0');
  PutStr(out, 0, 16, kTrailerMagic);
  PutU64(out, 16, t.payload_offset);
  PutU64(out, 24, t.payload_size);
  PutStr(out, 32, 16, t.version);
  PutStr(out, 48, 16, t.platform);
  PutStr(out, 64, 64, t.sha256);
  std::memcpy(out.data() + 128, t.signature.data(), 64);
  return out;
}

std::optional<SetupTrailer> ParseTrailer(std::string_view tail, uint64_t file_size) {
  if (tail.size() != kTrailerSize || file_size < kTrailerSize) return std::nullopt;
  if (GetStr(tail, 0, 16) != kTrailerMagic) return std::nullopt;
  SetupTrailer t;
  t.payload_offset = GetU64(tail, 16);
  t.payload_size = GetU64(tail, 24);
  t.version = GetStr(tail, 32, 16);
  t.platform = GetStr(tail, 48, 16);
  t.sha256 = GetStr(tail, 64, 64);
  std::memcpy(t.signature.data(), tail.data() + 128, 64);
  // The payload must sit exactly between the launcher and the trailer.
  if (t.payload_offset == 0 || t.payload_size == 0 ||
      t.payload_size > static_cast<uint64_t>(kMaxPackageBytes) ||
      t.payload_offset + t.payload_size + kTrailerSize != file_size || !IsVersion(t.version) ||
      t.sha256.size() != 64) {
    return std::nullopt;
  }
  return t;
}

}  // namespace veyra::update
