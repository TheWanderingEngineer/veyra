#include "app/features/vault/core/json_util.h"

namespace veyra::vault::jsonu {

void Obj::Key(std::string_view key) {
  if (!body_.empty()) body_ += ',';
  body_ += update::json::Quote(key);
  body_ += ':';
}

Obj& Obj::S(std::string_view key, std::string_view v) {
  Key(key);
  body_ += update::json::Quote(v);
  return *this;
}

Obj& Obj::I(std::string_view key, int64_t v) {
  Key(key);
  body_ += std::to_string(v);
  return *this;
}

Obj& Obj::B(std::string_view key, bool v) {
  Key(key);
  body_ += v ? "true" : "false";
  return *this;
}

Obj& Obj::A(std::string_view key, const std::vector<std::string>& v) {
  Key(key);
  body_ += '[';
  for (size_t i = 0; i < v.size(); ++i) {
    if (i) body_ += ',';
    body_ += update::json::Quote(v[i]);
  }
  body_ += ']';
  return *this;
}

std::string Pack(const std::string& json, std::string_view blob) {
  std::string out = json;
  out += '\n';
  out += blob;
  return out;
}

void Unpack(std::string_view packed, std::string* json, std::string* blob) {
  const size_t nl = packed.find('\n');
  if (nl == std::string_view::npos) {
    *json = std::string(packed);
    blob->clear();
    return;
  }
  *json = std::string(packed.substr(0, nl));
  *blob = std::string(packed.substr(nl + 1));
}

std::optional<update::json::Value> Parse(std::string_view json) {
  auto v = update::json::Parse(json);
  if (!v || !v->is_object()) return std::nullopt;
  return v;
}

std::string GetS(const update::json::Value& v, std::string_view key) {
  const update::json::Value* f = v.Find(key);
  return f && f->is_string() ? f->string : std::string();
}

int64_t GetI(const update::json::Value& v, std::string_view key) {
  const update::json::Value* f = v.Find(key);
  if (!f || f->type != update::json::Value::Type::kNumber) return 0;
  return f->integer ? *f->integer : static_cast<int64_t>(f->number);
}

bool GetB(const update::json::Value& v, std::string_view key) {
  const update::json::Value* f = v.Find(key);
  return f && f->is_bool() && f->boolean;
}

std::vector<std::string> GetA(const update::json::Value& v, std::string_view key) {
  std::vector<std::string> out;
  const update::json::Value* f = v.Find(key);
  if (!f || f->type != update::json::Value::Type::kArray) return out;
  for (const update::json::Value& e : f->array) {
    if (e.is_string()) out.push_back(e.string);
  }
  return out;
}

}  // namespace veyra::vault::jsonu
