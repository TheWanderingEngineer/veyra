#include "app/services/shields/scriptlet_payload.h"

#include <zstd.h>

namespace veyra::shields {
namespace {

constexpr size_t kMaxDecoded = 64u * 1024 * 1024;
constexpr int kZstdLevel = 9;

void PutU32(std::string* out, uint32_t v) {
  for (int i = 0; i < 4; ++i) out->push_back(static_cast<char>((v >> (8 * i)) & 0xff));
}

uint32_t GetU32(std::string_view s, size_t at) {
  uint32_t v = 0;
  for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(static_cast<uint8_t>(s[at + i])) << (8 * i);
  return v;
}

}  // namespace

std::string EncodeScriptletPayload(const std::vector<ScriptletSection>& sections) {
  std::string raw;
  for (const ScriptletSection& s : sections) {
    if (s.text.empty()) continue;
    raw.push_back(static_cast<char>(s.level));
    raw.push_back(static_cast<char>(s.trusted ? 1 : 0));
    PutU32(&raw, static_cast<uint32_t>(s.text.size()));
    raw += s.text;
  }
  if (raw.empty()) return {};
  std::string out(ZSTD_compressBound(raw.size()), '\0');
  const size_t n = ZSTD_compress(out.data(), out.size(), raw.data(), raw.size(), kZstdLevel);
  if (ZSTD_isError(n)) return {};
  out.resize(n);
  return out;
}

std::optional<std::vector<ScriptletSection>> DecodeScriptletPayload(std::string_view payload) {
  std::vector<ScriptletSection> sections;
  if (payload.empty()) return sections;
  const unsigned long long size = ZSTD_getFrameContentSize(payload.data(), payload.size());
  if (size == ZSTD_CONTENTSIZE_ERROR || size == ZSTD_CONTENTSIZE_UNKNOWN || size > kMaxDecoded) {
    return std::nullopt;
  }
  std::string raw(static_cast<size_t>(size), '\0');
  const size_t n = ZSTD_decompress(raw.data(), raw.size(), payload.data(), payload.size());
  if (ZSTD_isError(n) || n != raw.size()) return std::nullopt;
  size_t pos = 0;
  while (pos < raw.size()) {
    if (raw.size() - pos < 6) return std::nullopt;
    ScriptletSection s;
    s.level = static_cast<uint8_t>(raw[pos]);
    s.trusted = raw[pos + 1] != 0;
    const uint32_t len = GetU32(raw, pos + 2);
    pos += 6;
    if (len > raw.size() - pos || (s.level != 1 && s.level != 2)) return std::nullopt;
    s.text.assign(raw, pos, len);
    pos += len;
    sections.push_back(std::move(s));
  }
  return sections;
}

}  // namespace veyra::shields
