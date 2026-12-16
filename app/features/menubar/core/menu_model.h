// The macOS menu bar (UI-051, OSM-001; docs/bridge/menubar.md): what it holds, which items are enabled and what
// they are called in a given state. CEF- and AppKit-free (unit tested: tests/unit/menubar_model_test.cc); the
// AppKit side is app/features/menubar/menu_bar_mac.mm, the window state comes from VeyraWindow::MenuBarState
// (app/core/veyra_window_macnative.cc).
//
// Items are one of:
//  - a Veyra command (CommandSpec id of the command registry, app/services/commands): runs in the key Veyra window
//    (the most recently active one), with the shortcut the registry binds on macOS (MenuShortcutFor in
//    menu_bar_mac.mm: one function, today the defaults below);
//  - a standard AppKit action ("undo:", "hide:", ...): the responder chain (Chromium's views implement the Edit
//    actions) with its usual key;
//  - a dynamic section filled when its menu opens (recent pages, recently closed, bookmarks, the window's tabs,
//    the Share menu).

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::menubar {

enum class ItemType { kCommand, kSelector, kSubmenu, kSeparator, kDynamic };

struct Item {
  ItemType type = ItemType::kCommand;
  std::string title;      // shown text (for toggles: the "off" state's text, see TitleFor)
  std::string command;    // kCommand: registry id ("tab.new"); kSelector: the AppKit action ("undo:");
                          // kDynamic: the section ("history.recent", "history.closed", "bookmarks.tree",
                          // "window.tabs", "file.share", "profiles.list")
  std::string key;        // kSelector: its macOS shortcut in the registry's syntax ("Cmd+Z", "Cmd+Shift+Z").
                          // kCommand: the registry's macOS default expected for it (the menu shows the
                          // registry's binding; tests compare). "" for none
  std::vector<Item> children;  // kSubmenu
};

struct Menu {
  std::string title;  // "File"; the first menu is the application menu ("Veyra")
  std::vector<Item> items;
};

// The whole bar, in order: Veyra, File, Edit, View, History, Bookmarks, Profiles, Tab, Window, Help.
const std::vector<Menu>& MainMenu();

// What the key Veyra window looks like now (VeyraWindow::MenuBarState).
struct State {
  bool has_window = false;    // any Veyra window open
  bool is_private = false;    // the key window is private
  bool has_tab = false;       // it has an active tab with a live page (not asleep, not closing)
  bool web_page = false;      // that page is a web page (http, https, file): bookmark, save, share, reader view
  bool can_go_back = false;
  bool can_go_forward = false;
  bool loading = false;
  bool sidebar_visible = true;
  bool fullscreen = false;    // Veyra's or the system's full screen
  bool bookmarks_bar = false; // the bookmarks bar shows
  bool focus_mode = false;
  // CefBrowserHost::CanZoom for the page (Chromium's zoom steps and limits).
  bool can_zoom_in = false;
  bool can_zoom_out = false;
  bool can_zoom_reset = false;
  int tab_count = 0;          // open tabs of the key window
  bool tab_pinned = false;    // the active tab is pinned / muted
  bool tab_muted = false;
  int64_t profile_id = 0;     // the key window's profile (Profiles menu checkmark)
};

// Commands that open a window themselves: enabled with no window open.
bool OpensWindow(std::string_view command);
// Whether a command item can run in |state|. Unknown commands: enabled when a window is open.
bool IsEnabled(std::string_view command, const State& state);
// The title of a command item in |state| (toggles: "Show Sidebar" / "Hide Sidebar", "Enter Full Screen" /
// "Exit Full Screen", "Show Bookmarks Bar" / "Hide Bookmarks Bar", "Pin Tab" / "Unpin Tab", "Mute Tab" /
// "Unmute Tab"; others: item.title).
std::string TitleFor(const Item& item, const State& state);

// The macOS shortcut the menu expects for a command ("" if none): the registry's first macOS default chord. The
// menu itself shows what the registry binds (MenuShortcutFor); the Mac e2e checks the two agree.
std::string DefaultShortcut(std::string_view command);

// Every command item of the bar (depth first), for tests and the test dump.
std::vector<const Item*> CommandItems();

// A menu title for a page: its title, else its URL; at most |max_chars| characters (UTF-8 aware), with "…".
std::string MenuTitleForPage(std::string_view title, std::string_view url, size_t max_chars = 60);

}  // namespace veyra::menubar
