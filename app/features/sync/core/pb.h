// Minimal Protocol Buffers wire format (proto3) for the sync API messages (proto/veyra/sync/v1/api.proto):
// a writer that appends fields and a reader that walks them. Only what the API needs: varints
// (uint32/uint64/int64/bool/enum) and length-delimited fields (string, bytes, sub-messages).
// Unknown fields are skipped by the reader. No CEF dependency.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::sync::pb {

using Bytes = std::vector<uint8_t>;

class Writer {
 public:
  // proto3 semantics: default values (0, false, empty) are not written.
  void Varint(uint32_t field, uint64_t v);
  void Int64(uint32_t field, int64_t v) { Varint(field, static_cast<uint64_t>(v)); }
  void Bool(uint32_t field, bool v) { Varint(field, v ? 1 : 0); }
  void String(uint32_t field, std::string_view s);
  void Bytes(uint32_t field, const pb::Bytes& b);
  // A sub-message (written even when empty, so presence is kept).
  void Message(uint32_t field, const pb::Bytes& encoded);

  const pb::Bytes& data() const { return out_; }
  pb::Bytes Take() { return std::move(out_); }

 private:
  void Tag(uint32_t field, int wire_type);
  void Raw(uint64_t v);
  void LengthDelimited(uint32_t field, const uint8_t* p, size_t n);
  pb::Bytes out_;
};

class Reader {
 public:
  Reader(const uint8_t* p, size_t n) : p_(p), end_(p + n) {}
  explicit Reader(const pb::Bytes& b) : Reader(b.data(), b.size()) {}

  // Advances to the next field; false at the end or on malformed input (see ok()).
  bool Next();
  uint32_t field() const { return field_; }
  int wire_type() const { return wire_type_; }

  // Value of the current field (wrong wire types read as 0 / empty and mark the reader bad).
  uint64_t Varint();
  int64_t Int64() { return static_cast<int64_t>(Varint()); }
  bool Bool() { return Varint() != 0; }
  std::string String();
  pb::Bytes Bytes();

  bool ok() const { return ok_; }

 private:
  bool ReadRaw(uint64_t* v);
  const uint8_t* p_;
  const uint8_t* end_;
  uint32_t field_ = 0;
  int wire_type_ = 0;
  bool ok_ = true;
  // Length-delimited value of the current field.
  const uint8_t* value_ = nullptr;
  size_t value_size_ = 0;
  uint64_t varint_ = 0;
};

}  // namespace veyra::sync::pb
