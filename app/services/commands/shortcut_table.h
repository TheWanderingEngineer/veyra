// The keyboard shortcuts in effect right now, for native UI outside a window's
// own key handling (KEY-002): the macOS menu bar shows them next to its items.
//
// Shortcuts belong to a profile (custom shortcuts are per profile, KEY-002),
// so this is the table of the focused window's profile: every VeyraWindow
// publishes its command registry when it becomes the active window and again
// whenever that profile's shortcuts change (app/core/veyra_window_shortcuts.cc).
// Observers run only when the table really changed (a window of the same
// profile becoming active changes nothing).
//
//   std::string text = commands::ShortcutFor("tab.new");      // "⌘T" / "Ctrl+T", "" if none
//   std::vector<commands::Chord> keys = commands::ShortcutsFor("tab.new");  // primary first
//   int id = commands::AddShortcutsObserver([] { RebuildMenuKeys(); });
//   ...
//   commands::RemoveShortcutsObserver(id);
//
// A Chord is a Windows virtual-key code plus modifier bits (shortcut.h): on
// macOS kMeta is Cmd, kAlt Option, kCtrl Control; letters are 'A'..'Z',
// digits '0'..'9', F-keys vk::kF1 + n - 1, punctuation vk::kOem*.
//
// While the settings page records a new shortcut (ShortcutRecordingActive()),
// key equivalents elsewhere (menu items) must not act: the keys belong to the
// recorder.
//
// UI thread only. CEF-free (unit tested in tests/unit/commands_custom_test.cc).

#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "app/services/commands/shortcut.h"

namespace veyra::commands {

class Registry;

// The display text of |id|'s first shortcut on this platform ("⇧⌘T",
// "Ctrl+Shift+T"), or "" when it has none (or nothing was published yet).
std::string ShortcutFor(std::string_view id);
// Every shortcut of |id|, primary first.
std::vector<Chord> ShortcutsFor(std::string_view id);
// True when the published table has command |id| (with keys or with none: a
// user may have removed them). False for ids that are no command and before
// any window published (the menu bar keeps its own defaults then).
bool IsPublishedCommand(std::string_view id);

// Called after the table changed. Returns an id for RemoveShortcutsObserver.
int AddShortcutsObserver(std::function<void()> observer);
void RemoveShortcutsObserver(int id);

// True while a shortcut recorder holds the keys (Settings > Keyboard
// shortcuts, "Record").
bool ShortcutRecordingActive();

// ---- For the windows (app/core) and tests.
// Publishes |registry|'s shortcuts; observers run if they differ from the
// last published ones.
void PublishShortcuts(const Registry& registry);
void SetShortcutRecordingActive(bool active);
// Empties the table (tests).
void ResetShortcutTableForTest();

}  // namespace veyra::commands
