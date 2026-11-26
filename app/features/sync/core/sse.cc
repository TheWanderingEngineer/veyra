#include "app/features/sync/core/sse.h"

#include "app/services/update/json.h"

namespace veyra::sync {

namespace {
constexpr size_t kMaxBuffer = 1 << 20;  // An event line never gets near this; drop garbage.
}  // namespace

std::vector<SseEvent> SseParser::Feed(std::string_view chunk, bool* keepalive) {
  std::vector<SseEvent> out;
  buffer_.append(chunk);
  size_t start = 0;
  while (true) {
    const size_t nl = buffer_.find('\n', start);
    if (nl == std::string::npos) break;
    std::string_view line(buffer_.data() + start, nl - start);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    start = nl + 1;
    if (line.empty()) {
      if (!name_.empty() || !data_.empty()) {
        out.push_back({name_.empty() ? "message" : name_, data_});
      }
      name_.clear();
      data_.clear();
    } else if (line[0] == ':') {
      if (keepalive) *keepalive = true;
    } else {
      const size_t colon = line.find(':');
      std::string_view field = line.substr(0, colon);
      std::string_view value = colon == std::string_view::npos ? std::string_view() : line.substr(colon + 1);
      if (!value.empty() && value[0] == ' ') value.remove_prefix(1);
      if (field == "event") {
        name_ = std::string(value);
      } else if (field == "data") {
        if (!data_.empty()) data_ += '\n';
        data_.append(value);
      }
    }
  }
  buffer_.erase(0, start);
  if (buffer_.size() > kMaxBuffer) buffer_.clear();
  return out;
}

namespace {

uint64_t AsU64(const update::json::Value& v) {
  if (v.type != update::json::Value::Type::kNumber || !v.integer || *v.integer < 0) return 0;
  return static_cast<uint64_t>(*v.integer);
}

}  // namespace

bool ParseHelloEvent(std::string_view json, std::map<std::string, uint64_t>* heads) {
  auto v = update::json::Parse(json);
  if (!v || !v->is_object()) return false;
  const update::json::Value* c = v->Find("collections");
  if (!c) return true;  // No collections yet.
  if (c->type == update::json::Value::Type::kNull) return true;
  if (!c->is_object()) return false;
  for (const auto& [name, seq] : c->object) (*heads)[name] = AsU64(seq);
  return true;
}

bool ParseChangeEvent(std::string_view json, std::string* collection, uint64_t* seq) {
  auto v = update::json::Parse(json);
  if (!v || !v->is_object()) return false;
  const update::json::Value* c = v->Find("collection");
  const update::json::Value* s = v->Find("seq");
  if (!c || !c->is_string() || !s) return false;
  *collection = c->string;
  *seq = AsU64(*s);
  return true;
}

bool ParsePairingEvent(std::string_view json, std::string* pairing_id, std::string* state) {
  auto v = update::json::Parse(json);
  if (!v || !v->is_object()) return false;
  const update::json::Value* id = v->Find("pairing_id");
  const update::json::Value* st = v->Find("state");
  if (!id || !id->is_string()) return false;
  *pairing_id = id->string;
  if (st && st->is_string()) *state = st->string;
  return true;
}

}  // namespace veyra::sync
