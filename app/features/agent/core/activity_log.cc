#include "app/features/agent/core/activity_log.h"

#include <array>
#include <cctype>

namespace veyra::agent {

int64_t ActivityLog::Add(ActivityEntry entry) {
  entry.id = next_id_++;
  entries_.push_back(std::move(entry));
  while (entries_.size() > kMaxEntries) entries_.pop_front();
  return entries_.back().id;
}

std::vector<ActivityEntry> ActivityLog::Recent(size_t limit) const {
  std::vector<ActivityEntry> out;
  for (auto it = entries_.rbegin(); it != entries_.rend() && out.size() < limit; ++it) out.push_back(*it);
  return out;
}

namespace {

bool IsSecretKey(const std::string& key) {
  std::string k;
  for (char c : key) k.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  static constexpr std::array<std::string_view, 11> kWords = {
      "text", "value", "password", "token", "secret", "key", "code", "note", "content", "body", "query",
  };
  for (std::string_view w : kWords) {
    if (k.find(w) != std::string::npos) return true;
  }
  return false;
}

std::string Short(const json::Value& v) {
  switch (v.type) {
    case json::Value::Type::kString: {
      std::string s = v.string;
      if (json::TruncateUtf8(&s, 60)) s += "…";
      return json::Quote(s);
    }
    case json::Value::Type::kArray: return "[" + std::to_string(v.array.size()) + " items]";
    case json::Value::Type::kObject: return "{…}";
    default: return json::Write(v);
  }
}

}  // namespace

std::string ArgsSummary(const json::Value& args) {
  if (!args.is_object() || args.object.empty()) return {};
  std::string out;
  for (const auto& [key, value] : args.object) {
    if (!out.empty()) out += ", ";
    out += key + "=" + (IsSecretKey(key) ? std::string("•••") : Short(value));
    if (out.size() > 240) break;
  }
  if (json::TruncateUtf8(&out, 240)) out += "…";
  return out;
}

}  // namespace veyra::agent
