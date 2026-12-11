#include "app/features/agent/core/json_write.h"

#include <cmath>
#include <cstdio>

namespace veyra::agent::json {
namespace {

void WriteTo(const Value& v, std::string* out) {
  switch (v.type) {
    case Value::Type::kNull: *out += "null"; return;
    case Value::Type::kBool: *out += v.boolean ? "true" : "false"; return;
    case Value::Type::kNumber: {
      if (v.integer) {
        *out += std::to_string(*v.integer);
      } else if (!std::isfinite(v.number)) {
        *out += "null";
      } else {
        char buf[40];
        std::snprintf(buf, sizeof(buf), "%.17g", v.number);
        *out += buf;
      }
      return;
    }
    case Value::Type::kString: *out += Quote(v.string); return;
    case Value::Type::kArray: {
      out->push_back('[');
      for (size_t i = 0; i < v.array.size(); ++i) {
        if (i) out->push_back(',');
        WriteTo(v.array[i], out);
      }
      out->push_back(']');
      return;
    }
    case Value::Type::kObject: {
      out->push_back('{');
      for (size_t i = 0; i < v.object.size(); ++i) {
        if (i) out->push_back(',');
        *out += Quote(v.object[i].first);
        out->push_back(':');
        WriteTo(v.object[i].second, out);
      }
      out->push_back('}');
      return;
    }
  }
}

}  // namespace

std::string Write(const Value& v) {
  std::string out;
  WriteTo(v, &out);
  return out;
}

bool TruncateUtf8(std::string* s, size_t max_bytes) {
  if (s->size() <= max_bytes) return false;
  size_t cut = max_bytes;
  // Step back over continuation bytes (10xxxxxx) so a sequence is never split.
  while (cut > 0 && (static_cast<unsigned char>((*s)[cut]) & 0xC0) == 0x80) --cut;
  s->resize(cut);
  return true;
}

}  // namespace veyra::agent::json
