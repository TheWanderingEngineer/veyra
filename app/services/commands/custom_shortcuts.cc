#include "app/services/commands/custom_shortcuts.h"

#include <algorithm>
#include <utility>

#include "app/services/commands/command_registry.h"

namespace veyra::commands {
namespace {

std::string_view Trim(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\r' || s.front() == '\t')) s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\r' || s.back() == '\t')) s.remove_suffix(1);
  return s;
}

bool IsFunctionKey(int key) { return key >= vk::kF1 && key < vk::kF1 + 24; }

struct Reserved {
  int key;
  uint8_t mods;
  const char* reason;
};

constexpr char kSwitchApps[] = "the system switches apps with it";
constexpr char kTextEdit[] = "text fields need it for editing";
constexpr char kCaret[] = "text fields move the cursor with it";

// Taken by Windows, or by text editing in every field (Chrome does not let
// pages or extensions have these either).
constexpr Reserved kWindowsReserved[] = {
    {vk::kTab, kAlt, kSwitchApps},
    {vk::kTab, kAlt | kShift, kSwitchApps},
    {vk::kTab, kCtrl | kAlt, kSwitchApps},
    {vk::kEscape, kAlt, "Windows switches windows with it"},
    {vk::kEscape, kCtrl, "Windows opens Start with it"},
    {vk::kEscape, kCtrl | kShift, "Windows opens Task Manager with it"},
    {vk::kDelete, kCtrl | kAlt, "Windows opens its security screen with it"},
    {vk::kSpace, kAlt, "Windows opens the window menu with it"},
    {vk::kF1 + 3, kAlt, "Windows closes the window with it"},  // Alt+F4
    {'C', kCtrl, kTextEdit},
    {'V', kCtrl, kTextEdit},
    {'X', kCtrl, kTextEdit},
    {'A', kCtrl, kTextEdit},
    {'Z', kCtrl, kTextEdit},
    {'Y', kCtrl, kTextEdit},
    {'Z', kCtrl | kShift, kTextEdit},
    {'V', kCtrl | kShift, kTextEdit},
    {vk::kBack, kCtrl, kTextEdit},
    {vk::kDelete, kCtrl, kTextEdit},
    {vk::kLeft, kCtrl, kCaret},
    {vk::kRight, kCtrl, kCaret},
    {vk::kUp, kCtrl, kCaret},
    {vk::kDown, kCtrl, kCaret},
    {vk::kHome, kCtrl, kCaret},
    {vk::kEnd, kCtrl, kCaret},
    {vk::kLeft, kCtrl | kShift, kCaret},
    {vk::kRight, kCtrl | kShift, kCaret},
    {vk::kUp, kCtrl | kShift, kCaret},
    {vk::kDown, kCtrl | kShift, kCaret},
    {vk::kHome, kCtrl | kShift, kCaret},
    {vk::kEnd, kCtrl | kShift, kCaret},
};

constexpr Reserved kMacReserved[] = {
    {vk::kTab, kMeta, kSwitchApps},
    {vk::kTab, kMeta | kShift, kSwitchApps},
    {vk::kSpace, kMeta, "Spotlight opens with it"},
    {vk::kSpace, kCtrl, "macOS switches the input source with it"},
    {vk::kSpace, kCtrl | kMeta, "macOS opens the emoji picker with it"},
    {vk::kEscape, kMeta | kAlt, "macOS opens Force Quit with it"},
    {'Q', kCtrl | kMeta, "macOS locks the screen with it"},
    {'Q', kMeta, "macOS quits the app with it"},
    {'Q', kMeta | kShift, "macOS logs out with it"},
    {'H', kMeta, "macOS hides the app with it"},
    {'H', kMeta | kAlt, "macOS hides the other apps with it"},
    {'M', kMeta, "macOS minimizes the window with it"},
    {'D', kMeta | kAlt, "macOS shows or hides the Dock with it"},
    {'F', kCtrl | kMeta, "macOS uses it for full screen"},
    {'3', kMeta | kShift, "macOS takes screenshots with it"},
    {'4', kMeta | kShift, "macOS takes screenshots with it"},
    {'5', kMeta | kShift, "macOS takes screenshots with it"},
    {'6', kMeta | kShift, "macOS takes screenshots with it"},
    {vk::kLeft, kCtrl, "Mission Control uses it"},
    {vk::kRight, kCtrl, "Mission Control uses it"},
    {vk::kUp, kCtrl, "Mission Control uses it"},
    {vk::kDown, kCtrl, "Mission Control uses it"},
    {'C', kMeta, kTextEdit},
    {'V', kMeta, kTextEdit},
    {'X', kMeta, kTextEdit},
    {'A', kMeta, kTextEdit},
    {'Z', kMeta, kTextEdit},
    {'Z', kMeta | kShift, kTextEdit},
    {'V', kMeta | kShift | kAlt, kTextEdit},
    {vk::kBack, kMeta, kTextEdit},
    {vk::kBack, kAlt, kTextEdit},
    {vk::kDelete, kAlt, kTextEdit},
    {vk::kLeft, kMeta, kCaret},
    {vk::kRight, kMeta, kCaret},
    {vk::kUp, kMeta, kCaret},
    {vk::kDown, kMeta, kCaret},
    {vk::kLeft, kMeta | kShift, kCaret},
    {vk::kRight, kMeta | kShift, kCaret},
    {vk::kUp, kMeta | kShift, kCaret},
    {vk::kDown, kMeta | kShift, kCaret},
    {vk::kLeft, kAlt, kCaret},
    {vk::kRight, kAlt, kCaret},
    {vk::kLeft, kAlt | kShift, kCaret},
    {vk::kRight, kAlt | kShift, kCaret},
    // The Emacs keys every macOS text field understands (Ctrl+A start of the
    // line, Ctrl+E end, Ctrl+K delete to the end, ...).
    {'A', kCtrl, kCaret},
    {'E', kCtrl, kCaret},
    {'B', kCtrl, kCaret},
    {'F', kCtrl, kCaret},
    {'N', kCtrl, kCaret},
    {'P', kCtrl, kCaret},
    {'K', kCtrl, kTextEdit},
    {'D', kCtrl, kTextEdit},
    {'H', kCtrl, kTextEdit},
    {'Y', kCtrl, kTextEdit},
    {'T', kCtrl, kTextEdit},
    {'O', kCtrl, kTextEdit},
};

}  // namespace

const char* ShortcutsPrefFor(Platform platform) {
  return platform == Platform::kMac ? kShortcutsMacPref : kShortcutsWinPref;
}

// static
CustomShortcuts CustomShortcuts::Parse(std::string_view stored, Platform platform) {
  CustomShortcuts out;
  if (stored.size() > kMaxShortcutsPrefBytes) stored = stored.substr(0, kMaxShortcutsPrefBytes);
  while (!stored.empty()) {
    const size_t nl = stored.find('\n');
    const std::string_view line = Trim(stored.substr(0, nl));
    stored = nl == std::string_view::npos ? std::string_view() : stored.substr(nl + 1);
    const size_t eq = line.find('=');
    if (eq == std::string_view::npos) continue;
    const std::string_view id = Trim(line.substr(0, eq));
    if (!Registry::IsValidId(id) || out.Find(id)) continue;
    std::vector<Chord> chords;
    std::string_view keys = line.substr(eq + 1);
    const bool had_keys = !Trim(keys).empty();
    while (!keys.empty()) {
      const size_t sp = keys.find(' ');
      const std::string_view key = Trim(keys.substr(0, sp));
      keys = sp == std::string_view::npos ? std::string_view() : keys.substr(sp + 1);
      if (key.empty()) continue;
      const std::optional<Chord> chord = ParseChord(key, platform);
      if (chord && std::find(chords.begin(), chords.end(), *chord) == chords.end() &&
          chords.size() < kMaxKeysPerCommand) {
        chords.push_back(*chord);
      }
    }
    // Keys this version cannot read (all of them): the command keeps its defaults.
    if (had_keys && chords.empty()) continue;
    if (out.entries_.size() >= kMaxCustomCommands) break;
    out.entries_.emplace(std::string(id), std::move(chords));
  }
  return out;
}

std::string CustomShortcuts::Serialize(Platform platform) const {
  std::string out;
  for (const auto& [id, chords] : entries_) {
    out += id;
    out += '=';
    bool first = true;
    for (const Chord& c : chords) {
      const std::string spec = ChordSpec(c, platform);
      if (spec.empty()) continue;
      if (!first) out += ' ';
      out += spec;
      first = false;
    }
    out += '\n';
  }
  return out;
}

bool CustomShortcuts::Set(std::string_view id, std::vector<Chord> chords) {
  if (!Registry::IsValidId(id) || chords.size() > kMaxKeysPerCommand) return false;
  std::vector<Chord> unique;
  for (const Chord& c : chords) {
    if (!c.valid()) return false;
    if (std::find(unique.begin(), unique.end(), c) == unique.end()) unique.push_back(c);
  }
  const auto it = entries_.find(id);
  if (it != entries_.end()) {
    it->second = std::move(unique);
    return true;
  }
  if (entries_.size() >= kMaxCustomCommands) return false;
  entries_.emplace(std::string(id), std::move(unique));
  return true;
}

void CustomShortcuts::Reset(std::string_view id) {
  const auto it = entries_.find(id);
  if (it != entries_.end()) entries_.erase(it);
}

const std::vector<Chord>* CustomShortcuts::Find(std::string_view id) const {
  const auto it = entries_.find(id);
  return it == entries_.end() ? nullptr : &it->second;
}

std::string ReservedReason(const Chord& chord, Platform platform) {
  if (platform == Platform::kMac) {
    for (const Reserved& r : kMacReserved) {
      if (r.key == chord.key && r.mods == chord.mods) return r.reason;
    }
  } else {
    for (const Reserved& r : kWindowsReserved) {
      if (r.key == chord.key && r.mods == chord.mods) return r.reason;
    }
  }
  return {};
}

ChordCheck CheckUserChord(const Chord& chord, Platform platform) {
  if (!chord.valid() || !IsBindableKey(chord.key) || ChordSpec(chord, platform).empty()) {
    return ChordCheck::kUnsupportedKey;
  }
  // Keys that type or edit text without a command modifier: Option (Alt) on
  // macOS types characters too (Option+E, Option+2).
  const uint8_t command_mods = platform == Platform::kMac ? (kMeta | kCtrl) : (kCtrl | kAlt);
  if (!IsFunctionKey(chord.key) && !(chord.mods & command_mods)) return ChordCheck::kNeedsModifier;
  if (!ReservedReason(chord, platform).empty()) return ChordCheck::kReserved;
  return ChordCheck::kOk;
}

}  // namespace veyra::commands
