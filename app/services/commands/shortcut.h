// Keyboard shortcuts for the command registry (ARC-006, KEY-001): parsing
// "Ctrl+Shift+T" style strings, formatting them for display per platform
// (Windows "Ctrl+Shift+T", macOS "⇧⌘T") and matching key events.
//
// Keys are Windows virtual-key codes, which CEF reports on every platform
// (CefKeyEvent::windows_key_code). "Mod" is the platform's primary modifier:
// Ctrl on Windows/Linux, Cmd on macOS, so one spec string covers both.
//
// CEF-free (unit tested in tests/unit/commands_shortcut_test.cc).

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace veyra::commands {

enum class Platform { kWindows, kMac };

// The platform this binary runs on (macOS -> kMac, everything else kWindows).
Platform CurrentPlatform();

// Modifier bits of a chord. kMeta is Cmd on macOS (the Windows key is
// reserved by the OS and never bound).
enum Modifier : uint8_t {
  kCtrl = 1 << 0,
  kShift = 1 << 1,
  kAlt = 1 << 2,  // Option on macOS.
  kMeta = 1 << 3,
};

// One key plus exact modifiers. Two chords match only if both are equal:
// Ctrl+T does not fire for Ctrl+Shift+T.
struct Chord {
  int key = 0;  // Windows virtual-key code ('A'..'Z', '0'..'9', 0x70 = F1, ...).
  uint8_t mods = 0;

  bool valid() const { return key != 0; }
  bool operator==(const Chord& o) const { return key == o.key && mods == o.mods; }
  bool operator!=(const Chord& o) const { return !(*this == o); }
  bool operator<(const Chord& o) const {
    return key != o.key ? key < o.key : mods < o.mods;
  }
};

// Virtual-key codes used by the default table.
namespace vk {
inline constexpr int kBack = 0x08;
inline constexpr int kTab = 0x09;
inline constexpr int kReturn = 0x0D;
inline constexpr int kEscape = 0x1B;
inline constexpr int kSpace = 0x20;
inline constexpr int kPageUp = 0x21;
inline constexpr int kPageDown = 0x22;
inline constexpr int kEnd = 0x23;
inline constexpr int kHome = 0x24;
inline constexpr int kLeft = 0x25;
inline constexpr int kUp = 0x26;
inline constexpr int kRight = 0x27;
inline constexpr int kDown = 0x28;
inline constexpr int kDelete = 0x2E;
inline constexpr int kNumpad0 = 0x60;
inline constexpr int kAdd = 0x6B;       // Numpad +
inline constexpr int kSubtract = 0x6D;  // Numpad -
inline constexpr int kF1 = 0x70;        // F1..F24 = 0x70..0x87
inline constexpr int kOemPlus = 0xBB;   // "=" / "+" key
inline constexpr int kOemComma = 0xBC;
inline constexpr int kOemMinus = 0xBD;
inline constexpr int kOemPeriod = 0xBE;
inline constexpr int kOem2 = 0xBF;  // "/"
inline constexpr int kOem4 = 0xDB;  // "["
inline constexpr int kOem6 = 0xDD;  // "]"
}  // namespace vk

// Parses "Ctrl+Shift+T", "Mod+L", "Alt+Left", "F11", "Cmd+Alt+I", "Mod+=".
// Modifier names (case-insensitive): Ctrl/Control, Shift, Alt/Option,
// Cmd/Command/Meta (macOS only), Mod (platform primary). Keys: A-Z, 0-9,
// F1-F24, Tab, Esc/Escape, Enter, Space, Backspace, Delete, Home, End,
// PageUp, PageDown, Left/Right/Up/Down, Numpad0, NumpadPlus, NumpadMinus and
// the punctuation keys = - , . / [ ] (also "Plus"/"Minus"). Exactly one key.
// Returns nullopt for anything else, including Cmd on Windows and duplicate
// modifiers.
std::optional<Chord> ParseChord(std::string_view text, Platform platform);

// Display text: Windows "Ctrl+Alt+Shift+T" (Windows order Ctrl, Alt,
// Shift), macOS "⇧⌘T" (Apple order ⌃⌥⇧⌘, arrows as ←→↑↓). Empty for an
// invalid chord.
std::string FormatChord(const Chord& chord, Platform platform);

// The chord as a key string ParseChord reads back on |platform|:
// "Ctrl+Alt+Shift+PageUp", "Cmd+Shift+[", "F6" (stored custom shortcuts,
// KEY-002; the UI matches key events with it). Empty for an invalid chord or
// a key ParseChord does not know.
std::string ChordSpec(const Chord& chord, Platform platform);

// The aria-keyshortcuts form: "Control+Shift+T", "Meta+Alt+ArrowLeft".
std::string AriaChord(const Chord& chord, Platform platform);

// True for a key ParseChord can name (what the shortcut recorder accepts).
bool IsBindableKey(int key);
// True for a modifier key's own code (Shift, Ctrl, Alt, the Windows / Cmd
// keys): a recorder waits for the key that comes with it.
bool IsModifierKey(int key);

// The chord of a key-down event. |ctrl|/|shift|/|alt|/|meta| are the event's
// modifier flags (EVENTFLAG_CONTROL_DOWN, ... ; meta = EVENTFLAG_COMMAND_DOWN).
Chord ChordFromEvent(int windows_key_code, bool ctrl, bool shift, bool alt,
                     bool meta);

}  // namespace veyra::commands
