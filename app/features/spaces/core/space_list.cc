#include "app/features/spaces/core/space_list.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <set>

#include "app/core/tabs/tab_strip_model.h"

namespace veyra::spaces {
namespace {

bool IsLowerHex(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }

// Cuts |s| to at most |max_bytes| without splitting a UTF-8 sequence.
void CutUtf8(std::string& s, size_t max_bytes) {
  if (s.size() <= max_bytes) return;
  size_t end = max_bytes;
  while (end > 0 && (static_cast<unsigned char>(s[end]) & 0xC0) == 0x80) --end;
  s.resize(end);
}

std::vector<std::string_view> Split(std::string_view s, char sep) {
  std::vector<std::string_view> out;
  size_t start = 0;
  while (true) {
    const size_t at = s.find(sep, start);
    out.push_back(s.substr(start, at == std::string_view::npos ? std::string_view::npos : at - start));
    if (at == std::string_view::npos) break;
    start = at + 1;
  }
  return out;
}

bool Less(const Space& a, const Space& b) { return a.order != b.order ? a.order < b.order : a.id < b.id; }

void Renumber(std::vector<Space>& spaces) {
  for (size_t i = 0; i < spaces.size(); ++i) spaces[i].order = static_cast<int64_t>(i);
}

}  // namespace

bool IsValidSpaceId(std::string_view id) {
  if (id == kDefaultSpaceId) return true;
  return id.size() == 32 && std::all_of(id.begin(), id.end(), IsLowerHex);
}

std::string NewSpaceId(const std::function<void(uint8_t* out, size_t n)>& random16) {
  uint8_t bytes[16] = {};
  if (random16) random16(bytes, sizeof(bytes));
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(32);
  for (uint8_t b : bytes) {
    out.push_back(kHex[b >> 4]);
    out.push_back(kHex[b & 15]);
  }
  return out;
}

std::string SanitizeSpaceName(std::string_view name) {
  std::string line;
  line.reserve(name.size());
  for (char c : name) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u == '\n' || u == '\r' || u == '\t') {
      line.push_back(' ');
    } else if (u >= 0x20 && u != 0x7F) {
      line.push_back(c);
    }
  }
  const size_t first = line.find_first_not_of(' ');
  if (first == std::string::npos) return "Space";
  std::string out;
  size_t chars = 0;
  for (size_t i = first; i < line.size(); ++i) {
    const unsigned char u = static_cast<unsigned char>(line[i]);
    if ((u & 0xC0) != 0x80 && chars++ == kMaxNameChars) break;
    out.push_back(line[i]);
  }
  out.erase(out.find_last_not_of(' ') + 1);
  return out.empty() ? std::string("Space") : out;
}

std::string SanitizeSpaceIcon(std::string_view icon) {
  std::string out;
  for (char c : icon) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u > 0x20 && u != 0x7F) out.push_back(c);
  }
  if (out.rfind("i:", 0) == 0) {
    const std::string_view name = std::string_view(out).substr(2);
    const bool ok = !name.empty() && name.size() <= 24 &&
                    std::all_of(name.begin(), name.end(), [](char c) {
                      return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
                    });
    return ok ? out : std::string();
  }
  CutUtf8(out, kMaxIconBytes);
  return out;
}

std::string SanitizeSpaceColor(std::string_view color) {
  std::string c(color);
  if (c.size() == 7 && c[0] == '#') {
    for (char& ch : c) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  return tabs::IsValidGroupColor(c) ? c : std::string(kDefaultColor);
}

std::vector<Space> DefaultSpaces() {
  return {Space{kDefaultSpaceId, kDefaultName, "", kDefaultColor, 0}};
}

std::vector<Space> NormalizeSpaces(std::vector<Space> spaces) {
  std::vector<Space> out;
  std::set<std::string, std::less<>> seen;
  std::stable_sort(spaces.begin(), spaces.end(), Less);
  for (Space& s : spaces) {
    if (!IsValidSpaceId(s.id) || !seen.insert(s.id).second) continue;
    s.name = SanitizeSpaceName(s.name);
    s.icon = SanitizeSpaceIcon(s.icon);
    s.color = SanitizeSpaceColor(s.color);
    out.push_back(std::move(s));
    if (out.size() == kMaxSpaces) break;
  }
  if (out.empty()) return DefaultSpaces();
  return out;
}

std::string EncodeSpaces(const std::vector<Space>& spaces) {
  std::string out = "v1\n";
  for (const Space& s : spaces) {
    out += s.id;
    out += '\t';
    out += SanitizeSpaceName(s.name);
    out += '\t';
    out += SanitizeSpaceIcon(s.icon);
    out += '\t';
    out += SanitizeSpaceColor(s.color);
    out += '\t';
    out += std::to_string(s.order);
    out += '\n';
  }
  return out;
}

std::vector<Space> DecodeSpaces(std::string_view text) {
  std::vector<Space> out;
  const std::vector<std::string_view> lines = Split(text, '\n');
  if (lines.empty() || lines[0] != "v1") return DefaultSpaces();
  for (size_t i = 1; i < lines.size(); ++i) {
    const std::vector<std::string_view> f = Split(lines[i], '\t');
    if (f.size() < 5 || !IsValidSpaceId(f[0])) continue;
    int64_t order = 0;
    const auto r = std::from_chars(f[4].data(), f[4].data() + f[4].size(), order);
    if (r.ec != std::errc() || r.ptr != f[4].data() + f[4].size()) continue;
    out.push_back(Space{std::string(f[0]), std::string(f[1]), std::string(f[2]), std::string(f[3]), order});
  }
  return NormalizeSpaces(std::move(out));
}

bool AddSpace(std::vector<Space>& spaces, std::string_view name, std::string_view icon, std::string_view color,
              const std::function<void(uint8_t*, size_t)>& random16, std::string* id) {
  if (spaces.size() >= kMaxSpaces) return false;
  Space s;
  for (int tries = 0; tries < 4; ++tries) {
    s.id = NewSpaceId(random16);
    if (s.id != std::string(32, '0') && !FindSpace(spaces, s.id)) break;
    s.id.clear();
  }
  if (s.id.empty()) return false;
  s.name = SanitizeSpaceName(name);
  s.icon = SanitizeSpaceIcon(icon);
  s.color = SanitizeSpaceColor(color);
  s.order = spaces.empty() ? 0 : spaces.back().order + 1;
  if (id) *id = s.id;
  spaces.push_back(std::move(s));
  spaces = NormalizeSpaces(std::move(spaces));
  return true;
}

bool UpdateSpace(std::vector<Space>& spaces, std::string_view id, const std::optional<std::string>& name,
                 const std::optional<std::string>& icon, const std::optional<std::string>& color) {
  auto it = std::find_if(spaces.begin(), spaces.end(), [&](const Space& s) { return s.id == id; });
  if (it == spaces.end()) return false;
  if (name) it->name = SanitizeSpaceName(*name);
  if (icon) it->icon = SanitizeSpaceIcon(*icon);
  if (color) it->color = SanitizeSpaceColor(*color);
  return true;
}

bool MoveSpace(std::vector<Space>& spaces, std::string_view id, int index) {
  const int from = IndexOfSpace(spaces, id);
  if (from < 0) return false;
  index = std::clamp(index, 0, static_cast<int>(spaces.size()) - 1);
  Space s = spaces[static_cast<size_t>(from)];
  spaces.erase(spaces.begin() + from);
  spaces.insert(spaces.begin() + index, std::move(s));
  Renumber(spaces);
  return true;
}

bool RemoveSpace(std::vector<Space>& spaces, std::string_view id) {
  if (spaces.size() <= 1) return false;
  const auto before = spaces.size();
  std::erase_if(spaces, [&](const Space& s) { return s.id == id; });
  return spaces.size() != before;
}

const Space* FindSpace(const std::vector<Space>& spaces, std::string_view id) {
  for (const Space& s : spaces) {
    if (s.id == id) return &s;
  }
  return nullptr;
}

int IndexOfSpace(const std::vector<Space>& spaces, std::string_view id) {
  for (size_t i = 0; i < spaces.size(); ++i) {
    if (spaces[i].id == id) return static_cast<int>(i);
  }
  return -1;
}

std::string AdjacentSpace(const std::vector<Space>& spaces, std::string_view id, int delta) {
  if (spaces.empty()) return std::string(id);
  const int n = static_cast<int>(spaces.size());
  const int i = IndexOfSpace(spaces, id);
  if (i < 0) return spaces.front().id;
  const int j = ((i + delta) % n + n) % n;
  return spaces[static_cast<size_t>(j)].id;
}

}  // namespace veyra::spaces
