// A small JSON reader for the files of other browsers (IMP-001): Chromium's "Bookmarks" and "Local State". They are
// untrusted local files of any size, so the reader is strict about syntax, bounded (input size, nesting depth, number
// of values) and never throws. Nested deeper than the depth limit is an error (the caller reports the file as
// unreadable). Strings are decoded to UTF-8 (\uXXXX and surrogate pairs; lone surrogates become U+FFFD); invalid
// UTF-8 in the input is replaced by U+FFFD. Duplicate keys: the last one wins (as Chromium writes none).
// No CEF; unit tested in tests/unit/import_chromium_test.cc. Covers: IMP-001

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace veyra::importer {

struct JsonValue {
  enum class Type { kNull, kBool, kNumber, kString, kArray, kObject };
  Type type = Type::kNull;
  bool boolean = false;
  double number = 0;
  std::string string;
  std::vector<JsonValue> array;
  std::vector<std::pair<std::string, JsonValue>> object;

  const JsonValue* Find(std::string_view key) const;
  // The member's string ("" if absent or not a string).
  std::string StringOf(std::string_view key) const;
  bool is_object() const { return type == Type::kObject; }
  bool is_array() const { return type == Type::kArray; }
  bool is_string() const { return type == Type::kString; }
};

struct JsonLimits {
  size_t max_bytes = 256u * 1024 * 1024;  // Input size.
  // Arrays / objects nested: a bookmark folder is two levels, so about 200 folders (Veyra keeps 64); small enough
  // for a 512 KB thread stack (macOS secondary threads).
  size_t max_depth = 400;
  size_t max_values = 20'000'000;         // Every value counted.
};

// nullopt on a syntax error or a limit; |error| (optional) gets a short reason.
std::optional<JsonValue> ParseJson(std::string_view text, const JsonLimits& limits = {},
                                   std::string* error = nullptr);

}  // namespace veyra::importer
