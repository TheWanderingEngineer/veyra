#include "app/features/agent/core/schema.h"

#include <cmath>
#include <set>

namespace veyra::agent {

namespace {

enum TypeBit : unsigned {
  kObject = 1, kString = 2, kInteger = 4, kNumber = 8, kBoolean = 16, kArray = 32, kNull = 64,
};

unsigned TypeBitOf(std::string_view name) {
  if (name == "object") return kObject;
  if (name == "string") return kString;
  if (name == "integer") return kInteger;
  if (name == "number") return kNumber;
  if (name == "boolean") return kBoolean;
  if (name == "array") return kArray;
  if (name == "null") return kNull;
  return 0;
}

bool IsInteger(const json::Value& v) {
  if (v.type != json::Value::Type::kNumber) return false;
  if (v.integer) return true;
  return std::isfinite(v.number) && std::floor(v.number) == v.number && std::fabs(v.number) < 9.0e15;
}

unsigned TypeBitsOfValue(const json::Value& v) {
  switch (v.type) {
    case json::Value::Type::kNull: return kNull;
    case json::Value::Type::kBool: return kBoolean;
    case json::Value::Type::kNumber: return IsInteger(v) ? (kInteger | kNumber) : kNumber;
    case json::Value::Type::kString: return kString;
    case json::Value::Type::kArray: return kArray;
    case json::Value::Type::kObject: return kObject;
  }
  return 0;
}

std::string TypeNames(unsigned bits) {
  static const std::pair<unsigned, const char*> kNames[] = {{kObject, "object"},   {kString, "string"},
                                                            {kInteger, "integer"}, {kNumber, "number"},
                                                            {kBoolean, "boolean"}, {kArray, "array"},
                                                            {kNull, "null"}};
  std::string out;
  for (const auto& [bit, name] : kNames) {
    if (!(bits & bit)) continue;
    if (bit == kInteger && (bits & kNumber)) continue;  // "number" covers it.
    if (!out.empty()) out += " or ";
    out += name;
  }
  return out;
}

bool SameScalar(const json::Value& a, const json::Value& b) {
  if (a.type != b.type) return false;
  switch (a.type) {
    case json::Value::Type::kString: return a.string == b.string;
    case json::Value::Type::kBool: return a.boolean == b.boolean;
    case json::Value::Type::kNumber: return a.number == b.number;
    case json::Value::Type::kNull: return true;
    default: return false;
  }
}

std::string FormatNumber(double d) {
  json::Value n;
  n.type = json::Value::Type::kNumber;
  n.number = d;
  if (std::floor(d) == d && std::fabs(d) < 9.0e15) n.integer = static_cast<int64_t>(d);
  return json::Write(n);
}

std::string Join(const std::string& path, const std::string& key) { return path.empty() ? key : path + "." + key; }

}  // namespace

struct Schema::Node {
  unsigned types = 0;  // 0: any (only inside "items" without "type"; the compiler requires "type").
  std::vector<std::pair<std::string, std::unique_ptr<Node>>> properties;
  std::set<std::string> required;
  bool additional = false;
  std::vector<json::Value> enum_values;
  std::optional<double> minimum, maximum;
  std::optional<size_t> min_length, max_length, min_items, max_items;
  std::unique_ptr<Node> items;

  std::string Check(const json::Value& v, const std::string& path) const {
    const std::string where = path.empty() ? "arguments" : path;
    if (types && !(TypeBitsOfValue(v) & types)) return where + ": expected " + TypeNames(types);
    if (!enum_values.empty()) {
      bool found = false;
      for (const json::Value& e : enum_values) found = found || SameScalar(e, v);
      if (!found) {
        std::string allowed;
        for (const json::Value& e : enum_values) {
          if (!allowed.empty()) allowed += ", ";
          allowed += json::Write(e);
        }
        return where + ": must be one of " + allowed;
      }
    }
    switch (v.type) {
      case json::Value::Type::kNumber:
        if (minimum && v.number < *minimum) return where + ": must be at least " + FormatNumber(*minimum);
        if (maximum && v.number > *maximum) return where + ": must be at most " + FormatNumber(*maximum);
        break;
      case json::Value::Type::kString:
        if (min_length && v.string.size() < *min_length) {
          return where + ": must be at least " + std::to_string(*min_length) + " bytes";
        }
        if (max_length && v.string.size() > *max_length) {
          return where + ": must be at most " + std::to_string(*max_length) + " bytes";
        }
        break;
      case json::Value::Type::kArray:
        if (min_items && v.array.size() < *min_items) {
          return where + ": needs at least " + std::to_string(*min_items) + " items";
        }
        if (max_items && v.array.size() > *max_items) {
          return where + ": takes at most " + std::to_string(*max_items) + " items";
        }
        if (items) {
          for (size_t i = 0; i < v.array.size(); ++i) {
            std::string e = items->Check(v.array[i], where + "[" + std::to_string(i) + "]");
            if (!e.empty()) return e;
          }
        }
        break;
      case json::Value::Type::kObject: {
        std::set<std::string> seen;
        for (const auto& [key, value] : v.object) {
          seen.insert(key);
          const Node* prop = nullptr;
          for (const auto& [name, node] : properties) {
            if (name == key) prop = node.get();
          }
          if (!prop) {
            if (!additional) return Join(path, key) + ": unknown argument";
            continue;
          }
          std::string e = prop->Check(value, Join(path, key));
          if (!e.empty()) return e;
        }
        for (const std::string& r : required) {
          if (!seen.count(r)) return Join(path, r) + ": required";
        }
        break;
      }
      default:
        break;
    }
    return {};
  }
};

Schema::Schema() = default;
Schema::~Schema() = default;

namespace {

std::optional<double> NumberOf(const json::Value& v) {
  if (v.type != json::Value::Type::kNumber) return std::nullopt;
  return v.number;
}

std::optional<size_t> CountOf(const json::Value& v) {
  if (!IsInteger(v) || v.number < 0) return std::nullopt;
  return static_cast<size_t>(v.number);
}

bool CompileNode(const json::Value& s, Schema::Node* out, std::string* error, const std::string& path, int depth) {
  auto fail = [&](const std::string& why) {
    *error = (path.empty() ? std::string("schema") : path) + ": " + why;
    return false;
  };
  if (depth > 6) return fail("nested too deep");
  if (!s.is_object()) return fail("expected an object");
  static const std::set<std::string> kInformational = {"description", "title", "default", "examples", "format",
                                                       "$schema"};
  for (const auto& [key, value] : s.object) {
    if (kInformational.count(key)) continue;
    if (key == "type") {
      if (value.is_string()) {
        out->types = TypeBitOf(value.string);
        if (!out->types) return fail("unknown type " + value.string);
      } else if (value.type == json::Value::Type::kArray && !value.array.empty()) {
        for (const json::Value& t : value.array) {
          const unsigned bit = t.is_string() ? TypeBitOf(t.string) : 0;
          if (!bit) return fail("bad type list");
          out->types |= bit;
        }
      } else {
        return fail("bad type");
      }
    } else if (key == "properties") {
      if (!value.is_object()) return fail("properties must be an object");
      for (const auto& [name, sub] : value.object) {
        auto node = std::make_unique<Schema::Node>();
        if (!CompileNode(sub, node.get(), error, Join(path, name), depth + 1)) return false;
        out->properties.emplace_back(name, std::move(node));
      }
    } else if (key == "required") {
      if (value.type != json::Value::Type::kArray) return fail("required must be a list");
      for (const json::Value& r : value.array) {
        if (!r.is_string()) return fail("required must list names");
        out->required.insert(r.string);
      }
    } else if (key == "additionalProperties") {
      if (!value.is_bool()) return fail("additionalProperties must be a boolean");
      out->additional = value.boolean;
    } else if (key == "enum") {
      if (value.type != json::Value::Type::kArray || value.array.empty()) return fail("enum must be a list");
      for (const json::Value& e : value.array) {
        if (e.type == json::Value::Type::kArray || e.type == json::Value::Type::kObject) {
          return fail("enum values must be scalars");
        }
        out->enum_values.push_back(e);
      }
    } else if (key == "minimum" || key == "maximum") {
      auto n = NumberOf(value);
      if (!n) return fail(key + " must be a number");
      (key == "minimum" ? out->minimum : out->maximum) = n;
    } else if (key == "minLength" || key == "maxLength" || key == "minItems" || key == "maxItems") {
      auto n = CountOf(value);
      if (!n) return fail(key + " must be a non-negative integer");
      if (key == "minLength") out->min_length = n;
      if (key == "maxLength") out->max_length = n;
      if (key == "minItems") out->min_items = n;
      if (key == "maxItems") out->max_items = n;
    } else if (key == "items") {
      out->items = std::make_unique<Schema::Node>();
      if (!CompileNode(value, out->items.get(), error, path + "[]", depth + 1)) return false;
    } else {
      return fail("unsupported keyword " + key);
    }
  }
  if (!out->types) return fail("missing type");
  for (const std::string& r : out->required) {
    bool known = false;
    for (const auto& [name, node] : out->properties) known = known || name == r;
    if (!known) return fail("required names an undeclared property " + r);
  }
  return true;
}

}  // namespace

std::unique_ptr<Schema> Schema::Compile(std::string_view schema_json, std::string* error) {
  std::string parse_error;
  std::optional<json::Value> v = json::Parse(schema_json, &parse_error);
  if (!v) {
    if (error) *error = "schema is not valid JSON: " + parse_error;
    return nullptr;
  }
  return CompileValue(*v, error);
}

std::unique_ptr<Schema> Schema::CompileValue(const json::Value& schema, std::string* error) {
  std::string e;
  std::unique_ptr<Schema> out(new Schema());
  out->root_ = std::make_unique<Node>();
  if (!CompileNode(schema, out->root_.get(), &e, "", 0)) {
    if (error) *error = e;
    return nullptr;
  }
  if (out->root_->types != kObject) {
    if (error) *error = "schema: the root must be {\"type\":\"object\"}";
    return nullptr;
  }
  return out;
}

std::string Schema::Validate(const json::Value& value) const { return root_->Check(value, ""); }

}  // namespace veyra::agent
