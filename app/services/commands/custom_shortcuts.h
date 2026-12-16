// Custom keyboard shortcuts (KEY-002): the user's own bindings, which replace
// a command's default shortcuts (KEY-001) on one platform, and the rules for
// which key combinations a user may bind.
//
// Storage: one string pref per platform in the profile's prefs, synced with
// the settings collection like any other synced pref (bindings sync per
// platform: a Windows binding never applies on a Mac and back):
//   shortcuts.win   "<id>=<key> <key>\n..."  e.g. "tab.new=Ctrl+K\ntab.sleep="
//   shortcuts.mac   the same with macOS keys ("Cmd+K")
// Keys are ChordSpec strings; "<id>=" (no keys) removes a command's
// shortcuts. A command without an entry has its defaults.
//
// Rules for a binding (CheckUserChord): never a key that types text without
// a modifier (single letters, digits, punctuation, Space, arrows, Enter ...
// would break typing in text fields; F1..F24 alone are fine), never a
// combination the OS takes (Alt+Tab, Cmd+Space, ...) or that text editing
// needs everywhere (Ctrl/Cmd+C, V, X, A, Z ...), unless it is that command's
// own default.
//
// CEF-free (unit tested in tests/unit/commands_custom_test.cc).

#pragma once

#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "app/services/commands/shortcut.h"

namespace veyra::commands {

inline constexpr char kShortcutsWinPref[] = "shortcuts.win";
inline constexpr char kShortcutsMacPref[] = "shortcuts.mac";
// At most this many keys per command and commands per platform; longer
// stored values are cut (a synced value from a newer version, a bad edit).
inline constexpr size_t kMaxKeysPerCommand = 4;
inline constexpr size_t kMaxCustomCommands = 400;
inline constexpr size_t kMaxShortcutsPrefBytes = 32 * 1024;

// The pref of |platform|'s custom shortcuts.
const char* ShortcutsPrefFor(Platform platform);

class CustomShortcuts {
 public:
  CustomShortcuts() = default;
  // Parses a stored value for |platform|. Lines with an invalid id, and keys
  // that do not parse, are dropped (a line whose keys all fail keeps the
  // defaults); a command's duplicate keys are kept once.
  static CustomShortcuts Parse(std::string_view stored, Platform platform);
  // The stored form (sorted by id, so equal sets serialize equally).
  std::string Serialize(Platform platform) const;

  // Replaces |id|'s shortcuts (an empty list: none at all). False for an
  // invalid id or too many keys / commands.
  bool Set(std::string_view id, std::vector<Chord> chords);
  // Back to |id|'s defaults.
  void Reset(std::string_view id);
  void Clear() { entries_.clear(); }

  // |id|'s custom keys, or null when it has its defaults.
  const std::vector<Chord>* Find(std::string_view id) const;
  const std::map<std::string, std::vector<Chord>, std::less<>>& entries() const { return entries_; }
  bool empty() const { return entries_.empty(); }

 private:
  std::map<std::string, std::vector<Chord>, std::less<>> entries_;
};

enum class ChordCheck {
  kOk,
  kUnsupportedKey,  // A key the registry cannot name (ParseChord).
  kNeedsModifier,   // It would type text (or move the caret) in a field.
  kReserved,        // The OS or text editing takes it (see ReservedReason).
};

// Whether a user may bind |chord| on |platform| (KEY-002). A command's own
// default keys are always allowed back (e.g. Ctrl+Z for "Undo tab action"):
// the caller checks that first.
ChordCheck CheckUserChord(const Chord& chord, Platform platform);

// Why |chord| is reserved, for the settings page ("Windows switches apps with
// it"), or "" when it is not.
std::string ReservedReason(const Chord& chord, Platform platform);

}  // namespace veyra::commands
