#include "app/features/sync/core/pb.h"

namespace veyra::sync::pb {

namespace {
constexpr int kVarint = 0;
constexpr int kFixed64 = 1;
constexpr int kLength = 2;
constexpr int kFixed32 = 5;
}  // namespace

void Writer::Raw(uint64_t v) {
  while (v >= 0x80) {
    out_.push_back(static_cast<uint8_t>(v | 0x80));
    v >>= 7;
  }
  out_.push_back(static_cast<uint8_t>(v));
}

void Writer::Tag(uint32_t field, int wire_type) {
  Raw((static_cast<uint64_t>(field) << 3) | static_cast<uint64_t>(wire_type));
}

void Writer::Varint(uint32_t field, uint64_t v) {
  if (v == 0) return;
  Tag(field, kVarint);
  Raw(v);
}

void Writer::LengthDelimited(uint32_t field, const uint8_t* p, size_t n) {
  Tag(field, kLength);
  Raw(n);
  out_.insert(out_.end(), p, p + n);
}

void Writer::String(uint32_t field, std::string_view s) {
  if (s.empty()) return;
  LengthDelimited(field, reinterpret_cast<const uint8_t*>(s.data()), s.size());
}

void Writer::Bytes(uint32_t field, const pb::Bytes& b) {
  if (b.empty()) return;
  LengthDelimited(field, b.data(), b.size());
}

void Writer::Message(uint32_t field, const pb::Bytes& encoded) {
  LengthDelimited(field, encoded.data(), encoded.size());
}

bool Reader::ReadRaw(uint64_t* v) {
  uint64_t result = 0;
  for (int shift = 0; shift < 64; shift += 7) {
    if (p_ >= end_) return false;
    const uint8_t b = *p_++;
    result |= static_cast<uint64_t>(b & 0x7f) << shift;
    if (!(b & 0x80)) {
      *v = result;
      return true;
    }
  }
  return false;
}

bool Reader::Next() {
  if (!ok_ || p_ >= end_) return false;
  uint64_t tag = 0;
  if (!ReadRaw(&tag) || (tag >> 3) == 0 || (tag >> 3) > 0x1fffffff) {
    ok_ = false;
    return false;
  }
  field_ = static_cast<uint32_t>(tag >> 3);
  wire_type_ = static_cast<int>(tag & 7);
  value_ = nullptr;
  value_size_ = 0;
  varint_ = 0;
  switch (wire_type_) {
    case kVarint:
      if (!ReadRaw(&varint_)) ok_ = false;
      break;
    case kFixed64:
      if (end_ - p_ < 8) ok_ = false;
      else p_ += 8;
      break;
    case kFixed32:
      if (end_ - p_ < 4) ok_ = false;
      else p_ += 4;
      break;
    case kLength: {
      uint64_t n = 0;
      if (!ReadRaw(&n) || n > static_cast<uint64_t>(end_ - p_)) {
        ok_ = false;
      } else {
        value_ = p_;
        value_size_ = static_cast<size_t>(n);
        p_ += n;
      }
      break;
    }
    default:
      ok_ = false;  // Groups (3, 4) and unknown wire types are not used by the API.
  }
  return ok_;
}

uint64_t Reader::Varint() {
  if (wire_type_ != kVarint) {
    ok_ = false;
    return 0;
  }
  return varint_;
}

std::string Reader::String() {
  if (wire_type_ != kLength) {
    ok_ = false;
    return {};
  }
  return std::string(reinterpret_cast<const char*>(value_), value_size_);
}

pb::Bytes Reader::Bytes() {
  if (wire_type_ != kLength) {
    ok_ = false;
    return {};
  }
  return pb::Bytes(value_, value_ + value_size_);
}

}  // namespace veyra::sync::pb
