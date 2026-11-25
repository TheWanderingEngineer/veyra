#include "app/services/branding/pak_rebrand.h"

namespace veyra::branding {
namespace {

// Version 5 layout (ui/base/resource/data_pack.cc): uint32 version, uint8
// encoding, 3 bytes padding, uint16 resource count, uint16 alias count; then
// (count + 1) x {uint16 id, uint32 offset} (the extra entry marks the end of
// the last resource), alias_count x {uint16 id, uint16 entry index}, data.
constexpr uint32_t kVersion = 5;
constexpr size_t kHeaderSize = 12;
constexpr size_t kEntrySize = 6;
constexpr size_t kAliasSize = 4;

constexpr std::string_view kOld = "Chromium";
constexpr std::string_view kNew = "Veyra";

uint16_t Read16(std::string_view b, size_t at) {
  return static_cast<uint16_t>(static_cast<uint8_t>(b[at]) | (static_cast<uint8_t>(b[at + 1]) << 8));
}
uint32_t Read32(std::string_view b, size_t at) {
  return static_cast<uint32_t>(Read16(b, at)) | (static_cast<uint32_t>(Read16(b, at + 2)) << 16);
}
void Put16(std::string& out, uint16_t v) {
  out.push_back(static_cast<char>(v & 0xff));
  out.push_back(static_cast<char>(v >> 8));
}
void Put32(std::string& out, uint32_t v) {
  Put16(out, static_cast<uint16_t>(v & 0xffff));
  Put16(out, static_cast<uint16_t>(v >> 16));
}

bool IsCompressed(std::string_view data) {
  if (data.size() < 2) return false;
  const auto a = static_cast<uint8_t>(data[0]), b = static_cast<uint8_t>(data[1]);
  return (a == 0x1f && b == 0x8b) || (a == 0x1e && b == 0x9b);  // gzip, Chromium's brotli header
}

bool Contains(std::string_view s, std::string_view part) { return s.find(part) != std::string_view::npos; }

}  // namespace

bool ParsePak(std::string_view b, Pak& out) {
  out = Pak{};
  if (b.size() < kHeaderSize || Read32(b, 0) != kVersion) return false;
  out.encoding = static_cast<uint8_t>(b[4]);
  const size_t count = Read16(b, 8), alias_count = Read16(b, 10);
  const size_t table_end = kHeaderSize + (count + 1) * kEntrySize;
  const size_t aliases_end = table_end + alias_count * kAliasSize;
  if (b.size() < aliases_end) return false;
  out.entries.reserve(count);
  for (size_t i = 0; i < count; ++i) {
    const size_t at = kHeaderSize + i * kEntrySize;
    const uint32_t begin = Read32(b, at + 2), end = Read32(b, at + kEntrySize + 2);
    if (begin < aliases_end || end < begin || end > b.size()) return false;
    out.entries.push_back({Read16(b, at), std::string(b.substr(begin, end - begin))});
  }
  for (size_t i = 0; i < alias_count; ++i) {
    const size_t at = table_end + i * kAliasSize;
    const Pak::Alias alias{Read16(b, at), Read16(b, at + 2)};
    if (alias.index >= count) return false;
    out.aliases.push_back(alias);
  }
  return true;
}

std::string SerializePak(const Pak& pak) {
  std::string out;
  Put32(out, kVersion);
  out.push_back(static_cast<char>(pak.encoding));
  out.append(3, '\0');
  Put16(out, static_cast<uint16_t>(pak.entries.size()));
  Put16(out, static_cast<uint16_t>(pak.aliases.size()));
  uint32_t offset = static_cast<uint32_t>(kHeaderSize + (pak.entries.size() + 1) * kEntrySize +
                                          pak.aliases.size() * kAliasSize);
  for (const auto& e : pak.entries) {
    Put16(out, e.id);
    Put32(out, offset);
    offset += static_cast<uint32_t>(e.data.size());
  }
  Put16(out, 0);
  Put32(out, offset);
  for (const auto& a : pak.aliases) {
    Put16(out, a.id);
    Put16(out, a.index);
  }
  for (const auto& e : pak.entries) out += e.data;
  return out;
}

std::set<uint16_t> ProtectedIds(const Pak& english) {
  std::set<uint16_t> ids;
  for (const auto& e : english.entries) {
    const std::string_view s = e.data;
    if (!Contains(s, kOld)) continue;
    if (Contains(s, "open source") || Contains(s, "Authors") || Contains(s, "Chromium Embedded") ||
        Contains(s, "Chromium OS") || Contains(s, "ChromiumOS") || Contains(s, "Chromium project")) {
      ids.insert(e.id);
    }
  }
  return ids;
}

bool IsCredit(std::string_view after) {
  // Skip a closing link or placeholder between the name and what follows it:
  // "<a ...>Chromium</a> open source project", "$2Chromium$3 open source".
  if (after.starts_with("</a>")) after.remove_prefix(4);
  if (after.size() >= 2 && after[0] == '$' && after[1] >= '0' && after[1] <= '9') after.remove_prefix(2);
  for (std::string_view credit : {" open source", " Authors", " Embedded", " OS", " project"}) {
    if (after.starts_with(credit)) return true;
  }
  return false;
}

int Rebrand(Pak& pak, const std::set<uint16_t>& skip, bool english) {
  if (pak.encoding > 1) return 0;
  int changed = 0;
  for (auto& e : pak.entries) {
    if (IsCompressed(e.data)) continue;
    // Credit strings: in English only the product name changes ("Veyra is made possible by the
    // Chromium open source project"); other languages keep them as they are.
    const bool credit_string = skip.count(e.id) > 0;
    if (credit_string && !english) continue;
    std::string& s = e.data;
    bool any = false;
    for (size_t at = s.find(kOld); at != std::string::npos; at = s.find(kOld, at + 1)) {
      if (credit_string && IsCredit(std::string_view(s).substr(at + kOld.size()))) continue;
      s.replace(at, kOld.size(), kNew);
      any = true;
    }
    if (any) ++changed;
  }
  return changed;
}

}  // namespace veyra::branding
