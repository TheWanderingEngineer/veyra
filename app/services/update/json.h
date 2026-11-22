// Minimal strict JSON (RFC 8259) reader and string escaper for update
// manifests. Manifests are only parsed AFTER their Ed25519 signature was
// verified (manifest.cc), so this parser never sees attacker-chosen bytes in
// normal operation; it is still strict and bounded (depth, sizes, duplicate
// keys rejected, UTF-8 validated) and fuzzed with malformed input in
// tests/unit/update_manifest_test.cc. No CEF dependency.

#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace veyra::update::json {

struct Value {
  enum class Type { kNull, kBool, kNumber, kString, kArray, kObject };
  Type type = Type::kNull;
  bool boolean = false;
  double number = 0;
  // Set when the number literal is an integer that fits in int64.
  std::optional<int64_t> integer;
  std::string string;
  std::vector<Value> array;
  std::vector<std::pair<std::string, Value>> object;

  // Member lookup (objects only); nullptr if absent.
  const Value* Find(std::string_view key) const;
  bool is_string() const { return type == Type::kString; }
  bool is_bool() const { return type == Type::kBool; }
  bool is_object() const { return type == Type::kObject; }
};

inline constexpr size_t kMaxDepth = 8;

// Parses one JSON document (surrounding whitespace allowed). nullopt on any
// error; |error| (optional) gets a short reason.
std::optional<Value> Parse(std::string_view text, std::string* error = nullptr);

// "..." with JSON escapes (control characters as \u00XX).
std::string Quote(std::string_view s);

}  // namespace veyra::update::json
