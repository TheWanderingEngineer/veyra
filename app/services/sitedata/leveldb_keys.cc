#include "app/services/sitedata/leveldb_keys.h"

#include <array>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <system_error>

namespace veyra::sitedata {
namespace {

// LevelDB's formats (third_party/leveldatabase/src/db/log_format.h,
// table/format.h, db/write_batch.cc).
constexpr size_t kLogBlockSize = 32768;
constexpr size_t kLogHeaderSize = 7;  // crc32c (4), length (2), type (1)
enum LogType : uint8_t { kZeroType = 0, kFullType = 1, kFirstType = 2, kMiddleType = 3, kLastType = 4 };
constexpr size_t kFooterSize = 48;  // two block handles (padded to 40) + magic
constexpr uint64_t kTableMagicNumber = 0xdb4775248b80fb57ull;
constexpr size_t kBlockTrailerSize = 5;  // compression type (1) + crc32c (4)
constexpr size_t kMaxUncompressed = 256u << 20;
constexpr uintmax_t kMaxFileSize = 1024ull << 20;

uint32_t Fixed32(const char* p) {
  const auto* u = reinterpret_cast<const unsigned char*>(p);
  return uint32_t{u[0]} | (uint32_t{u[1]} << 8) | (uint32_t{u[2]} << 16) | (uint32_t{u[3]} << 24);
}

uint64_t Fixed64(const char* p) { return uint64_t{Fixed32(p)} | (uint64_t{Fixed32(p + 4)} << 32); }

bool Varint64(std::string_view* in, uint64_t* v) {
  uint64_t result = 0;
  for (unsigned shift = 0; shift <= 63 && !in->empty(); shift += 7) {
    const auto byte = static_cast<unsigned char>(in->front());
    in->remove_prefix(1);
    result |= uint64_t{byte & 0x7fu} << shift;
    if (!(byte & 0x80u)) {
      *v = result;
      return true;
    }
  }
  return false;
}

bool Varint32(std::string_view* in, uint32_t* v) {
  uint64_t x = 0;
  if (!Varint64(in, &x) || x > UINT32_MAX) return false;
  *v = static_cast<uint32_t>(x);
  return true;
}

bool LengthPrefixed(std::string_view* in, std::string_view* out) {
  uint32_t n = 0;
  if (!Varint32(in, &n) || n > in->size()) return false;
  *out = in->substr(0, n);
  in->remove_prefix(n);
  return true;
}

// CRC-32C (Castagnoli), as LevelDB stores it: masked.
const std::array<uint32_t, 256>& Crc32cTable() {
  static const std::array<uint32_t, 256> table = [] {
    std::array<uint32_t, 256> t{};
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i;
      for (int k = 0; k < 8; ++k) c = (c & 1) ? (c >> 1) ^ 0x82f63b78u : c >> 1;
      t[i] = c;
    }
    return t;
  }();
  return table;
}

uint32_t Crc32cExtend(uint32_t crc, std::string_view data) {
  const auto& table = Crc32cTable();
  crc = ~crc;
  for (char ch : data) crc = table[(crc ^ static_cast<unsigned char>(ch)) & 0xffu] ^ (crc >> 8);
  return ~crc;
}

uint32_t Unmask(uint32_t masked) {
  const uint32_t rot = masked - 0xa282ead8u;
  return (rot >> 17) | (rot << 15);
}

// The keys of one WriteBatch: sequence (8), count (4), then records
// (1 = value: key, value; 0 = deletion: key).
bool ParseBatchKeys(std::string_view batch, std::vector<std::string>* keys) {
  if (batch.size() < 12) return false;
  batch.remove_prefix(12);
  while (!batch.empty()) {
    const char tag = batch.front();
    batch.remove_prefix(1);
    std::string_view key, value;
    if (!LengthPrefixed(&batch, &key)) return false;
    if (tag == 1) {
      if (!LengthPrefixed(&batch, &value)) return false;
    } else if (tag != 0) {
      return false;
    }
    keys->emplace_back(key);
  }
  return true;
}

// Contents of the block at |handle| (offset, size) of a table, uncompressed.
bool ReadBlock(std::string_view table, std::string_view* handle, std::string* out) {
  uint64_t offset = 0, size = 0;
  if (!Varint64(handle, &offset) || !Varint64(handle, &size)) return false;
  if (offset > table.size() || size > table.size() - offset ||
      kBlockTrailerSize > table.size() - offset - size) {
    return false;
  }
  const std::string_view raw = table.substr(static_cast<size_t>(offset), static_cast<size_t>(size));
  const char* trailer = table.data() + offset + size;
  // The checksum covers the contents and the type byte.
  if (Unmask(Fixed32(trailer + 1)) != Crc32cExtend(Crc32cExtend(0, raw), std::string_view(trailer, 1))) {
    return false;
  }
  switch (static_cast<unsigned char>(trailer[0])) {
    case 0:
      out->assign(raw);
      return true;
    case 1:
      return SnappyUncompress(raw, out);
    default:  // zstd or unknown: not used by Chromium.
      return false;
  }
}

// Calls |entry| with every key and value of a block (prefix-compressed keys,
// then the restart array and its length).
template <typename Fn>
bool ForEachBlockEntry(std::string_view block, Fn entry) {
  if (block.size() < 4) return false;
  const uint32_t restarts = Fixed32(block.data() + block.size() - 4);
  if (restarts > (block.size() - 4) / 4) return false;
  std::string_view in = block.substr(0, block.size() - 4 - size_t{restarts} * 4);
  std::string key;
  while (!in.empty()) {
    uint32_t shared = 0, non_shared = 0, value_size = 0;
    if (!Varint32(&in, &shared) || !Varint32(&in, &non_shared) || !Varint32(&in, &value_size)) return false;
    if (shared > key.size() || non_shared > in.size() || value_size > in.size() - non_shared) return false;
    key.resize(shared);
    key.append(in.substr(0, non_shared));
    in.remove_prefix(non_shared);
    entry(std::string_view(key), in.substr(0, value_size));
    in.remove_prefix(value_size);
  }
  return true;
}

bool ReadFile(const std::filesystem::path& path, std::string* out) {
  std::error_code ec;
  const uintmax_t size = std::filesystem::file_size(path, ec);
  if (ec || size > kMaxFileSize) return false;
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  out->assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  return !in.bad();
}

bool EndsWith(const std::string& s, std::string_view suffix) {
  return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

}  // namespace

bool SnappyUncompress(std::string_view in, std::string* out) {
  uint32_t length = 0;
  if (!Varint32(&in, &length) || length > kMaxUncompressed) return false;
  out->clear();
  out->reserve(length);
  while (!in.empty()) {
    const auto tag = static_cast<unsigned char>(in.front());
    in.remove_prefix(1);
    size_t len = 0, offset = 0;
    switch (tag & 3u) {
      case 0: {  // Literal: length - 1 in the tag, or in 1-4 following bytes.
        len = tag >> 2;
        if (len >= 60) {
          const size_t bytes = len - 59;
          if (in.size() < bytes) return false;
          len = 0;
          for (size_t i = 0; i < bytes; ++i) len |= size_t{static_cast<unsigned char>(in[i])} << (8 * i);
          in.remove_prefix(bytes);
        }
        len += 1;
        if (len > in.size() || out->size() + len > length) return false;
        out->append(in.substr(0, len));
        in.remove_prefix(len);
        continue;
      }
      case 1:  // Copy, 1-byte offset: 4..11 bytes, 11-bit offset.
        if (in.empty()) return false;
        len = 4 + ((tag >> 2) & 7u);
        offset = (static_cast<size_t>(tag >> 5) << 8) | static_cast<unsigned char>(in[0]);
        in.remove_prefix(1);
        break;
      case 2:  // Copy, 2-byte offset.
        if (in.size() < 2) return false;
        len = (tag >> 2) + 1;
        offset = size_t{static_cast<unsigned char>(in[0])} | (size_t{static_cast<unsigned char>(in[1])} << 8);
        in.remove_prefix(2);
        break;
      default:  // Copy, 4-byte offset.
        if (in.size() < 4) return false;
        len = (tag >> 2) + 1;
        offset = Fixed32(in.data());
        in.remove_prefix(4);
        break;
    }
    if (offset == 0 || offset > out->size() || out->size() + len > length) return false;
    // Byte by byte: a copy may overlap what it produces (runs).
    const size_t from = out->size() - offset;
    for (size_t i = 0; i < len; ++i) out->push_back((*out)[from + i]);
  }
  return out->size() == length;
}

bool ParseLogKeys(std::string_view data, std::vector<std::string>* keys) {
  bool ok = true;
  bool damage_pending = false;  // Damage is fine only if nothing valid follows.
  std::string record;
  bool in_record = false;
  size_t pos = 0;
  while (pos < data.size()) {
    const size_t block_left = kLogBlockSize - pos % kLogBlockSize;
    if (block_left < kLogHeaderSize) {  // Trailer: zero padding.
      pos += block_left;
      continue;
    }
    if (data.size() - pos < kLogHeaderSize) break;  // A header being written.
    const char* header = data.data() + pos;
    const size_t length = static_cast<unsigned char>(header[4]) | (size_t{static_cast<unsigned char>(header[5])} << 8);
    const auto type = static_cast<unsigned char>(header[6]);
    if (type == kZeroType && length == 0) {  // Preallocated space.
      pos += block_left;
      continue;
    }
    if (kLogHeaderSize + length > block_left || kLogHeaderSize + length > data.size() - pos) {
      if (kLogHeaderSize + length > data.size() - pos) break;  // A record being written.
      damage_pending = true;
      in_record = false;
      pos += block_left;
      continue;
    }
    const std::string_view payload = data.substr(pos + kLogHeaderSize, length);
    pos += kLogHeaderSize + length;
    if (Unmask(Fixed32(header)) != Crc32cExtend(Crc32cExtend(0, std::string_view(header + 6, 1)), payload)) {
      damage_pending = true;
      in_record = false;
      continue;
    }
    if (damage_pending) {
      ok = false;
      damage_pending = false;
    }
    switch (type) {
      case kFullType:
        if (!ParseBatchKeys(payload, keys)) ok = false;
        in_record = false;
        break;
      case kFirstType:
        record.assign(payload);
        in_record = true;
        break;
      case kMiddleType:
        if (in_record) record.append(payload);
        break;
      case kLastType:
        if (in_record) {
          record.append(payload);
          if (!ParseBatchKeys(record, keys)) ok = false;
        }
        in_record = false;
        break;
      default:
        ok = false;
        in_record = false;
        break;
    }
  }
  return ok;
}

bool ParseTableKeys(std::string_view data, std::vector<std::string>* keys) {
  if (data.size() < kFooterSize) return false;
  const std::string_view footer = data.substr(data.size() - kFooterSize);
  if (Fixed64(footer.data() + kFooterSize - 8) != kTableMagicNumber) return false;
  std::string_view handles = footer.substr(0, kFooterSize - 8);
  uint64_t skip = 0;
  // The metaindex handle (filters), then the index handle.
  if (!Varint64(&handles, &skip) || !Varint64(&handles, &skip)) return false;
  std::string index;
  if (!ReadBlock(data, &handles, &index)) return false;
  bool ok = true;
  const bool parsed = ForEachBlockEntry(index, [&](std::string_view, std::string_view handle) {
    std::string block;
    if (!ReadBlock(data, &handle, &block) ||
        !ForEachBlockEntry(block, [&](std::string_view internal_key, std::string_view) {
          // Internal key: user key + (sequence << 8 | type), 8 bytes.
          if (internal_key.size() >= 8) keys->emplace_back(internal_key.substr(0, internal_key.size() - 8));
        })) {
      ok = false;
    }
  });
  return parsed && ok;
}

bool ReadLevelDbKeys(const std::filesystem::path& dir, std::vector<std::string>* keys) {
  std::error_code ec;
  if (!std::filesystem::is_directory(dir, ec)) return false;
  bool ok = true;
  bool any = false;
  for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
    std::error_code type_ec;
    if (!entry.is_regular_file(type_ec)) continue;
    const std::string name = entry.path().filename().string();
    const bool log = EndsWith(name, ".log") && name != "LOG";
    const bool table = EndsWith(name, ".ldb") || EndsWith(name, ".sst");
    if (name == "CURRENT") any = true;
    if (!log && !table) continue;
    any = true;
    std::string data;
    if (!ReadFile(entry.path(), &data)) {
      // Removed while listing (a finished compaction): its keys are elsewhere.
      if (std::filesystem::exists(entry.path(), type_ec)) ok = false;
      continue;
    }
    if (!(log ? ParseLogKeys(data, keys) : ParseTableKeys(data, keys))) ok = false;
  }
  return !ec && any && ok;
}

}  // namespace veyra::sitedata
