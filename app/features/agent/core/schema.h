// A strict subset of JSON Schema (draft 2020-12 keywords) for agent tool inputs (CEF-free, unit tested).
//
// Supported keywords: type ("object" | "string" | "integer" | "number" | "boolean" | "array", or a list of
// them, "null" allowed in a list), properties, required, additionalProperties (boolean only; ABSENT MEANS
// FALSE: unknown arguments are refused), enum (strings, integers, booleans), minimum, maximum, minLength,
// maxLength (in UTF-8 bytes), items, minItems, maxItems, description, title, default, examples, format
// (informational). Anything else ($ref, oneOf, pattern, ...) is a compile error, so a tool cannot declare a rule
// that would silently not be checked.

#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "app/features/agent/core/json_write.h"

namespace veyra::agent {

class Schema {
 public:
  // Parses and checks a schema. The root must be {"type":"object", ...}. nullptr with |error| on failure.
  static std::unique_ptr<Schema> Compile(std::string_view schema_json, std::string* error);
  static std::unique_ptr<Schema> CompileValue(const json::Value& schema, std::string* error);

  // Checks |value| against the schema. Empty string = valid, else a short message for the agent naming the
  // path ("tab_id: expected integer").
  std::string Validate(const json::Value& value) const;

  ~Schema();

  struct Node;  // Internal (schema.cc).

 private:
  Schema();
  std::unique_ptr<Node> root_;
};

}  // namespace veyra::agent
