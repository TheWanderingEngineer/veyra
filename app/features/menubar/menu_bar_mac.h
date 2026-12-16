// The macOS menu bar (UI-051, OSM-001; docs/bridge/menubar.md): built from core/menu_model.h with AppKit. Main
// thread (CEF's UI thread on macOS).
//
// Key equivalents: every command item gets its key from MenuShortcutFor (one function): the keys in effect, the
// user's own included (KEY-002, commands::ShortcutsFor; menu_model.h DefaultShortcut before the first window published
// and for items that are no command). RefreshKeyEquivalents() runs whenever they change. While Settings > Keyboard
// shortcuts records a key, the menu takes no key equivalents. A shortcut fires once: Veyra's
// window handles its own keys first (VeyraWindow::HandleShortcut); CEF hands only keys nobody handled to the main
// menu (a palette or other non-browser window in front, or a page_first key the page declined is run by the window).

#pragma once

#include <optional>
#include <string_view>

#include "app/services/commands/shortcut.h"

namespace veyra::menubar {

// Builds NSApp.mainMenu (replacing any menu). Call once, after CefInitialize.
void InstallMainMenu();

// The key equivalent of command |command_id| in the menu (macOS chord), or none.
std::optional<commands::Chord> MenuShortcutFor(std::string_view command_id);

// Re-reads MenuShortcutFor for every command item (after the shortcut map changed).
void RefreshKeyEquivalents();

// Forgets the window state cached for the current event (validation reads it again). The menu itself needs no call:
// each opening or key lookup is a new event. Tests that validate several times within one event use it.
void ForgetState();

}  // namespace veyra::menubar
