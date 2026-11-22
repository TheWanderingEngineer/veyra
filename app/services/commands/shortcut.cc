#include "app/services/commands/shortcut.h"

#include <array>
#include <cctype>
#include <vector>

namespace veyra::commands {
namespace {

struct NamedKey {
  std::string_view name;     // Parse name (lowercase).
  int key;
  std::string_view win;      // Windows display text.
  std::string_view mac;      // macOS display text.
};

// Named keys other than letters, digits and F-keys. The first entry for a
// key code is its display form.
constexpr std::array<NamedKey, 30> kNamedKeys = {{
    {"tab", vk::kTab, "Tab", "⇥"},
    {"esc", vk::kEscape, "Esc", "Esc"},
    {"escape", vk::kEscape, "Esc", "Esc"},
    {"enter", vk::kReturn, "Enter", "↩"},
    {"return", vk::kReturn, "Enter", "↩"},
    {"space", vk::kSpace, "Space", "Space"},
    {"backspace", vk::kBack, "Backspace", "⌫"},
    {"delete", vk::kDelete, "Delete", "⌦"},
    {"home", vk::kHome, "Home", "↖"},
    {"end", vk::kEnd, "End", "↘"},
    {"pageup", vk::kPageUp, "PgUp", "⇞"},
    {"pagedown", vk::kPageDown, "PgDn", "⇟"},
    {"left", vk::kLeft, "Left", "←"},
    {"right", vk::kRight, "Right", "→"},
    {"up", vk::kUp, "Up", "↑"},
    {"down", vk::kDown, "Down", "↓"},
    {"numpad0", vk::kNumpad0, "Num 0", "Num 0"},
    {"numpadplus", vk::kAdd, "Num +", "Num +"},
    {"numpadminus", vk::kSubtract, "Num -", "Num -"},
    {"=", vk::kOemPlus, "=", "="},
    {"plus", vk::kOemPlus, "=", "="},
    {"-", vk::kOemMinus, "-", "-"},
    {"minus", vk::kOemMinus, "-", "-"},
    {",", vk::kOemComma, ",", ","},
    {"comma", vk::kOemComma, ",", ","},
    {".", vk::kOemPeriod, ".", "."},
    {"/", vk::kOem2, "/", "/"},
    {"[", vk::kOem4, "[", "["},
    {"]", vk::kOem6, "]", "]"},
    {"slash", vk::kOem2, "/", "/"},
}};

std::string Lower(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

std::string_view Trim(std::string_view s) {
  while (!s.empty() && s.front() == ' ') s.remove_prefix(1);
  while (!s.empty() && s.back() == ' ') s.remove_suffix(1);
  return s;
}

// Splits on '+'. The "+" key itself cannot be written as "Ctrl++" (that
// yields an empty part and fails): it is the "=" key, "Ctrl+Plus" or
// "Ctrl+Shift+=".
std::vector<std::string_view> SplitPlus(std::string_view text) {
  std::vector<std::string_view> parts;
  size_t start = 0;
  while (start <= text.size()) {
    const size_t end = text.find('+', start);
    if (end == std::string_view::npos) {
      parts.push_back(text.substr(start));
      break;
    }
    parts.push_back(text.substr(start, end - start));
    start = end + 1;
  }
  return parts;
}

std::optional<int> ParseKey(std::string_view raw) {
  const std::string name = Lower(raw);
  if (name.size() == 1) {
    const char c = name[0];
    if (c >= 'a' && c <= 'z') return c - 'a' + 'A';
    if (c >= '0' && c <= '9') return static_cast<int>(c);
  }
  if (name.size() >= 2 && name.size() <= 3 && name[0] == 'f') {
    int n = 0;
    for (size_t i = 1; i < name.size(); ++i) {
      if (!std::isdigit(static_cast<unsigned char>(name[i]))) return std::nullopt;
      n = n * 10 + (name[i] - '0');
    }
    if (n >= 1 && n <= 24) return vk::kF1 + n - 1;
    return std::nullopt;
  }
  for (const NamedKey& k : kNamedKeys) {
    if (k.name == name) return k.key;
  }
  return std::nullopt;
}

std::string KeyText(int key, Platform platform) {
  if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) {
    return std::string(1, static_cast<char>(key));
  }
  if (key >= vk::kF1 && key < vk::kF1 + 24) return "F" + std::to_string(key - vk::kF1 + 1);
  for (const NamedKey& k : kNamedKeys) {
    if (k.key == key) return std::string(platform == Platform::kMac ? k.mac : k.win);
  }
  return {};
}

}  // namespace

Platform CurrentPlatform() {
#if defined(__APPLE__)
  return Platform::kMac;
#else
  return Platform::kWindows;
#endif
}

std::optional<Chord> ParseChord(std::string_view text, Platform platform) {
  text = Trim(text);
  if (text.empty() || text.size() > 64) return std::nullopt;
  const std::vector<std::string_view> parts = SplitPlus(text);
  Chord chord;
  for (size_t i = 0; i < parts.size(); ++i) {
    const std::string_view part = Trim(parts[i]);
    if (part.empty()) return std::nullopt;
    const bool last = i + 1 == parts.size();
    if (last) {
      const std::optional<int> key = ParseKey(part);
      if (!key) return std::nullopt;
      chord.key = *key;
      break;
    }
    const std::string name = Lower(part);
    uint8_t bit = 0;
    if (name == "ctrl" || name == "control") {
      bit = kCtrl;
    } else if (name == "shift") {
      bit = kShift;
    } else if (name == "alt" || name == "option" || name == "opt") {
      bit = kAlt;
    } else if (name == "cmd" || name == "command" || name == "meta") {
      if (platform != Platform::kMac) return std::nullopt;  // Windows key: OS-reserved.
      bit = kMeta;
    } else if (name == "mod") {
      bit = platform == Platform::kMac ? kMeta : kCtrl;
    } else {
      return std::nullopt;
    }
    if (chord.mods & bit) return std::nullopt;  // "Ctrl+Mod+T" on Windows, ...
    chord.mods |= bit;
  }
  if (!chord.valid()) return std::nullopt;
  return chord;
}

std::string FormatChord(const Chord& chord, Platform platform) {
  if (!chord.valid()) return {};
  const std::string key = KeyText(chord.key, platform);
  if (key.empty()) return {};
  std::string out;
  if (platform == Platform::kMac) {
    if (chord.mods & kCtrl) out += "⌃";
    if (chord.mods & kAlt) out += "⌥";
    if (chord.mods & kShift) out += "⇧";
    if (chord.mods & kMeta) out += "⌘";
    return out + key;
  }
  if (chord.mods & kCtrl) out += "Ctrl+";
  if (chord.mods & kShift) out += "Shift+";
  if (chord.mods & kAlt) out += "Alt+";
  if (chord.mods & kMeta) out += "Win+";
  return out + key;
}

Chord ChordFromEvent(int windows_key_code, bool ctrl, bool shift, bool alt,
                     bool meta) {
  Chord chord;
  chord.key = windows_key_code;
  chord.mods = static_cast<uint8_t>((ctrl ? kCtrl : 0) | (shift ? kShift : 0) |
                                    (alt ? kAlt : 0) | (meta ? kMeta : 0));
  return chord;
}

}  // namespace veyra::commands
