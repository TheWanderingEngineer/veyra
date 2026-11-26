#include "app/features/synctabs/core/sidebar_state.h"

#include <algorithm>

namespace veyra::synctabs {

bool IsDeviceId(std::string_view id) {
  if (id.empty() || id.size() > 64) return false;
  return std::all_of(id.begin(), id.end(), [](char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
  });
}

namespace {

void Put(std::vector<FoldedEntry>& out, std::string_view id, bool folded) {
  out.erase(std::remove_if(out.begin(), out.end(), [&](const FoldedEntry& e) { return e.device_id == id; }),
            out.end());
  out.push_back({std::string(id), folded});
}

void Trim(std::vector<FoldedEntry>& out) {
  if (out.size() > kMaxFoldedEntries) out.erase(out.begin(), out.end() - kMaxFoldedEntries);
}

}  // namespace

std::vector<FoldedEntry> ParseFolded(std::string_view text) {
  std::vector<FoldedEntry> out;
  // Bounded work for any stored text: (64 id + 2) * entries; ignore anything past a generous cap.
  if (text.size() > 16 * 1024) text = text.substr(0, 16 * 1024);
  size_t start = 0;
  while (start <= text.size()) {
    size_t end = text.find(',', start);
    if (end == std::string_view::npos) end = text.size();
    const std::string_view item = text.substr(start, end - start);
    const size_t colon = item.rfind(':');
    if (colon != std::string_view::npos && colon + 2 == item.size()) {
      const std::string_view id = item.substr(0, colon);
      const char v = item[colon + 1];
      if (IsDeviceId(id) && (v == '0' || v == '1')) Put(out, id, v == '1');
    }
    start = end + 1;
  }
  Trim(out);
  return out;
}

std::string SerializeFolded(const std::vector<FoldedEntry>& entries) {
  std::string s;
  for (const FoldedEntry& e : entries) {
    if (!IsDeviceId(e.device_id)) continue;
    if (!s.empty()) s += ',';
    s += e.device_id;
    s += e.folded ? ":1" : ":0";
  }
  return s;
}

std::string WithFolded(std::string_view text, std::string_view device_id, bool folded) {
  std::vector<FoldedEntry> entries = ParseFolded(text);
  if (IsDeviceId(device_id)) {
    Put(entries, device_id, folded);
    Trim(entries);
  }
  return SerializeFolded(entries);
}

}  // namespace veyra::synctabs
