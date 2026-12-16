// The command registry (ARC-006): one list of every user action with its
// title, category, palette keywords and default shortcuts per platform
// (KEY-001). Keyboard shortcuts (VeyraWindow::OnPreKeyEvent), the command
// palette (KEY-003, veyra://palette) and the main menu run commands from it
// by id. Window commands are registered by app/core/veyra_window_commands.cc,
// feature commands come from Feature::Commands() (app/features/feature.h).
//
// CEF-free (unit tested in tests/unit/commands_registry_test.cc). Holds no
// behavior: the owner of a command runs it.

#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "app/services/commands/shortcut.h"

namespace veyra::commands {
class CustomShortcuts;
}

namespace veyra::commands {

// One command as declared by its owner.
struct CommandSpec {
  // "<area>.<action>" in lower camelCase ("tab.new", "bookmarks.manager").
  // [a-z0-9.] plus capitals after the first character, 1..64 chars.
  std::string id;
  std::string title;     // "New tab" (sentence case, shown in the palette).
  std::string category;  // "Tabs", "Window", "Page", ... (palette grouping).
  std::string keywords;  // Extra words the palette matches ("open add").
  // Default shortcuts for both platforms ("Mod+T"; "Mod" = Ctrl / Cmd).
  std::vector<std::string> keys;
  // Per-platform replacements: when non-empty they replace |keys| on that
  // platform (e.g. history: keys {"Ctrl+H"} on Windows, {"Cmd+Y"} on macOS).
  std::vector<std::string> win_keys;
  std::vector<std::string> mac_keys;
  // The web page sees the key first and may handle it (Chrome's
  // non-reserved accelerators: find, print, zoom). Otherwise the browser
  // handles the key before the page (new tab, close tab, ...).
  bool page_first = false;
  // Listed in the command palette (false for e.g. "Go to tab 3").
  bool in_palette = true;
};

// A registered command: its spec, who runs it, and its parsed shortcuts.
struct Command {
  CommandSpec spec;
  std::string owner;           // "window" or the feature's name.
  std::vector<Chord> chords;   // For the registry's platform, in spec order.
  // KEY-002: the defaults (|chords| before ApplyCustom) and whether the user
  // replaced them. Custom keys are handled before the page sees them, also
  // for page-first commands (a page must not silently break them).
  std::vector<Chord> default_chords;
  bool custom = false;
};

// Two commands bound to the same chord (the first registered one wins).
struct Conflict {
  Chord chord;
  std::string first;   // Command id that keeps the chord.
  std::string second;  // Command id whose binding is ignored.
};

enum class AddResult {
  kOk,
  kInvalidId,     // Empty, too long or bad characters.
  kDuplicateId,   // Already registered: the new one is dropped.
  kBadShortcut,   // A key string did not parse; the command is added
                  // without that binding.
  kConflict,      // A chord is already taken; the command is added
                  // without that binding (see conflicts()).
};

class Registry {
 public:
  explicit Registry(Platform platform = CurrentPlatform()) : platform_(platform) {}

  Platform platform() const { return platform_; }

  // Adds |spec| for |owner|. Shortcuts that do not parse for this platform
  // or that another command already uses are left out (and reported); the
  // command itself is still added unless its id is invalid or taken.
  AddResult Add(CommandSpec spec, std::string owner);

  // KEY-002: the user's own shortcuts replace the defaults of the commands
  // they name (unknown ids are ignored). A custom key wins over another
  // command's default (that command loses it); two commands with the same
  // custom key (two devices edited at once) keep it for the first in
  // registry order, reported in conflicts(). Call once, after every Add.
  void ApplyCustom(const CustomShortcuts& custom);

  const Command* Find(std::string_view id) const;
  // The command bound to |chord|, or null.
  const Command* Match(const Chord& chord) const;
  const std::vector<Command>& commands() const { return commands_; }
  const std::vector<Conflict>& conflicts() const { return conflicts_; }
  // Key strings that did not parse, as "<id>: <text>".
  const std::vector<std::string>& bad_shortcuts() const { return bad_shortcuts_; }

  // Display text of the command's first shortcut ("" if none).
  std::string ShortcutText(const Command& command) const;

  static bool IsValidId(std::string_view id);
  // The key strings that apply on |platform| (per-platform list or |keys|).
  static const std::vector<std::string>& KeysFor(const CommandSpec& spec,
                                                 Platform platform);

 private:
  Platform platform_;
  std::vector<Command> commands_;
  std::vector<Conflict> conflicts_;
  std::vector<std::string> bad_shortcuts_;
};

}  // namespace veyra::commands
