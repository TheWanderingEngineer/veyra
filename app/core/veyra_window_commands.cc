// Commands, keyboard shortcuts and the command palette of a VeyraWindow
// (kept out of veyra_window.cc).
//
// ARC-006: every user action is a command in one registry
// (app/services/commands/command_registry.h): the window's own commands
// (the table in WindowCommands() below) plus every feature's
// Feature::Commands(). Keyboard shortcuts (KEY-001), the command palette
// (KEY-003, app/core/palette_window.h) and the sidebar's main menu
// (commands.run) all run commands by id through RunCommand().
//
// Covers: ARC-006, KEY-001, KEY-003, KEY-004, KEY-007, TAB-009, WIN-002, WIN-005,
// VT-002, MEM-004, TB-004

#include <algorithm>
#include <string>

#include "app/core/internal_pages.h"
#include "app/core/palette_window.h"
#include "app/core/profile_hub.h"
#include "app/core/ui_scheme.h"
#include "app/core/veyra_window.h"
#include "app/features/settings/core/settings_schema.h"
#include "app/services/commands/custom_shortcuts.h"
#include "app/services/commands/recent_commands.h"
#include "app/services/crypto/crypto.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

using commands::CommandSpec;

// The palette page's bridge host (docs/bridge/palette.md).
constexpr char kPaletteHost[] = "palette";

std::string ToJson(CefRefPtr<CefDictionaryValue> dict) {
  CefRefPtr<CefValue> value = CefValue::Create();
  value->SetDictionary(dict);
  return CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
}

std::string StringArg(CefRefPtr<CefDictionaryValue> args, const char* key) {
  return args->GetType(key) == VTYPE_STRING ? args->GetString(key).ToString() : std::string();
}

// URLs the palette may open from bookmarks and history: web pages and local
// files only (no veyra://, javascript:, data:, chrome:// ...).
bool IsPaletteOpenableUrl(const std::string& url) {
  if (url.empty() || url.size() > 8192) return false;
  for (const char* scheme : {"http://", "https://", "file://"}) {
    const size_t n = std::char_traits<char>::length(scheme);
    if (url.size() > n && std::equal(scheme, scheme + n, url.begin(), [](char a, char b) {
          return a == (b >= 'A' && b <= 'Z' ? static_cast<char>(b - 'A' + 'a') : b);
        })) {
      return true;
    }
  }
  return false;
}

// A settings section anchor (veyra://settings/#<section>, UI-022).
bool IsSettingsSection(const std::string& section) {
  return section.size() <= 40 &&
         std::all_of(section.begin(), section.end(), [](char c) {
           return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
         });
}

prefs::Prefs& RegisteredRecentPrefs(BrowserProfile* profile) {
  prefs::Prefs& prefs = profile->prefs();
  if (!prefs.IsRegistered(commands::kRecentCommandsPref)) {
    prefs.Register(commands::kRecentCommandsPref, std::string());
  }
  return prefs;
}

}  // namespace

// ---------------------------------------------------------------------------
// The window's commands (KEY-001 default table, requirements 22.4)
//
// To add a window command, add ONE line (entry) here:
//   {{.id = "tab.duplicate", .title = "Duplicate tab", .category = "Tabs",
//     .keywords = "copy clone", .keys = {"Mod+Shift+K"}},
//    [](VeyraWindow& w) { return w.DuplicateActiveTab(); }},
// "Mod" is Ctrl on Windows and Cmd on macOS; win_keys / mac_keys replace
// keys on one platform. The command then has its shortcut, shows in the
// palette with its hint and can be run by the main menu (commands.run).
// Return false from the lambda to let the key continue (to the page or to
// Chrome) when the command could not act.

// static
const std::vector<VeyraWindow::WindowCommand>& VeyraWindow::WindowCommands() {
  using W = VeyraWindow;
  // Tab 1..8 (Ctrl/Cmd+1..8, not listed in the palette).
  auto select = [](int i) -> CommandSpec {
    return {.id = "tab.select" + std::to_string(i + 1),
            .title = "Go to tab " + std::to_string(i + 1),
            .category = "Tabs",
            .keys = {"Mod+" + std::to_string(i + 1)},
            .in_palette = false};
  };
  static const std::vector<WindowCommand> kCommands = {
      // Tabs and windows.
      {{.id = "tab.new", .title = "New tab", .category = "Tabs", .keywords = "open add blank",
        .keys = {"Mod+T"}},
       [](W& w) { w.NewTab(kNewTabPageUrl, true); w.FocusAddressField(); return true; }},
      {{.id = "window.new", .title = "New window", .category = "Window", .keys = {"Mod+N"}},
       [](W& w) {
         // In a fresh task (the key event or palette reply finishes first);
         // consumed before a Chrome-style tab would open a Chrome window.
         CefPostTask(TID_UI, base::BindOnce([](int64_t p) { W::Create({}, 0, false, p); },
                                            w.profile_->id()));
         return true;
       }},
      {{.id = "window.newPrivate", .title = "New private window", .category = "Window",
        .keywords = "incognito", .keys = {"Mod+Shift+N"}},
       [](W& w) {
         CefPostTask(TID_UI, base::BindOnce([](int64_t p) { W::Create({}, 0, true, p); },
                                            w.profile_->id()));
         return true;
       }},
      {{.id = "tab.close", .title = "Close tab", .category = "Tabs",
        .keys = {"Mod+W"}, .win_keys = {"Ctrl+W", "Ctrl+F4"}},
       [](W& w) { w.CloseTab(w.active_tab_id_); return true; }},
      {{.id = "window.close", .title = "Close window", .category = "Window",
        .keys = {"Mod+Shift+W"}},
       [](W& w) { if (w.window_) w.window_->Close(); return true; }},
      // Caption buttons (WIN-002) run these; Windows' own Win+Up/Down stay.
      {{.id = "window.minimize", .title = "Minimize window", .category = "Window",
        .keywords = "hide taskbar"},
       [](W& w) { if (w.window_) w.window_->Minimize(); return w.window_ != nullptr; }},
      {{.id = "window.maximize", .title = "Maximize or restore window", .category = "Window",
        .keywords = "zoom restore size"},
       [](W& w) {
         if (!w.window_ || w.fullscreen_ || w.page_fullscreen_tab_) return false;
         if (w.window_->IsMaximized()) {
           w.window_->Restore();
         } else {
           w.window_->Maximize();
         }
         return true;
       }},
      {{.id = "tab.next", .title = "Next tab", .category = "Tabs", .keywords = "switch",
        .win_keys = {"Ctrl+Tab", "Ctrl+PageDown"},
        .mac_keys = {"Ctrl+Tab", "Cmd+Alt+Right", "Cmd+Shift+]"}},
       [](W& w) { w.SelectAdjacentTab(+1); return true; }},
      {{.id = "tab.previous", .title = "Previous tab", .category = "Tabs", .keywords = "switch",
        .win_keys = {"Ctrl+Shift+Tab", "Ctrl+PageUp"},
        .mac_keys = {"Ctrl+Shift+Tab", "Cmd+Alt+Left", "Cmd+Shift+["}},
       [](W& w) { w.SelectAdjacentTab(-1); return true; }},
      {select(0), [](W& w) { w.SelectTab(0); return true; }},
      {select(1), [](W& w) { w.SelectTab(1); return true; }},
      {select(2), [](W& w) { w.SelectTab(2); return true; }},
      {select(3), [](W& w) { w.SelectTab(3); return true; }},
      {select(4), [](W& w) { w.SelectTab(4); return true; }},
      {select(5), [](W& w) { w.SelectTab(5); return true; }},
      {select(6), [](W& w) { w.SelectTab(6); return true; }},
      {select(7), [](W& w) { w.SelectTab(7); return true; }},
      {{.id = "tab.selectLast", .title = "Go to last tab", .category = "Tabs",
        .keys = {"Mod+9"}},
       [](W& w) { w.SelectTab(-1); return true; }},
      {{.id = "tab.search", .title = "Search tabs", .category = "Tabs",
        .keywords = "find switch open tabs recently closed", .keys = {"Mod+Shift+A"}},
       [](W& w) { w.OpenPalette(static_cast<int>(PaletteWindow::Mode::kTabs)); return true; }},

      // Tab strip operations on the active tab (TAB-001/005/006, PIN-001,
      // GRP-001/005, TAB-002; app/core/veyra_window_tabs.cc). The sidebar's
      // tab menu calls the same methods for any tab.
      {{.id = "tab.togglePin", .title = "Pin or unpin tab", .category = "Tabs",
        .keywords = "pinned"},
       [](W& w) { return w.PinTab(w.active_tab_id_, !w.IsTabPinned(w.active_tab_id_)); }},
      {{.id = "tab.toggleMute", .title = "Mute or unmute tab", .category = "Tabs",
        .keywords = "sound audio silence"},
       [](W& w) { return w.MuteTab(w.active_tab_id_, !w.IsTabMuted(w.active_tab_id_)); }},
      {{.id = "tab.duplicate", .title = "Duplicate tab", .category = "Tabs", .keywords = "copy clone"},
       [](W& w) { return w.DuplicateTab(w.active_tab_id_) != 0; }},
      {{.id = "tab.rename", .title = "Rename tab", .category = "Tabs",
        .keywords = "name title label custom"},
       [](W& w) { return w.RenameTabCommand(w.active_tab_id_); }},
      {{.id = "tab.moveUp", .title = "Move tab up", .category = "Tabs", .keywords = "reorder",
        .keys = {"Mod+Shift+PageUp"}},
       [](W& w) { w.MoveTabBy(w.active_tab_id_, -1); return true; }},
      {{.id = "tab.moveDown", .title = "Move tab down", .category = "Tabs", .keywords = "reorder",
        .keys = {"Mod+Shift+PageDown"}},
       [](W& w) { w.MoveTabBy(w.active_tab_id_, +1); return true; }},
      {{.id = "tab.closeOthers", .title = "Close other tabs", .category = "Tabs"},
       [](W& w) { w.CloseOtherTabs(w.active_tab_id_); return true; }},
      {{.id = "tab.closeBelow", .title = "Close tabs below", .category = "Tabs",
        .keywords = "right after"},
       [](W& w) { w.CloseTabsBelow(w.active_tab_id_); return true; }},
      {{.id = "tab.closeDuplicates", .title = "Close duplicate tabs", .category = "Tabs"},
       [](W& w) { w.CloseDuplicateTabs(w.active_tab_id_); return true; }},
      // Tabs pack (app/core/veyra_window_tabsplus.cc).
      {{.id = "tab.closeAbove", .title = "Close tabs above", .category = "Tabs",
        .keywords = "left before"},
       [](W& w) { w.CloseTabsAbove(w.active_tab_id_); return true; }},
      {{.id = "tab.moveToNewWindow", .title = "Move tab to new window", .category = "Tabs",
        .keywords = "detach"},
       [](W& w) { return w.MoveTabsToNewWindow({w.active_tab_id_}); }},
      {{.id = "tab.addToNewGroup", .title = "Add tab to new group", .category = "Tabs",
        .keywords = "group create"},
       [](W& w) { return w.CreateGroup({w.active_tab_id_}) != 0; }},
      {{.id = "tab.removeFromGroup", .title = "Remove tab from group", .category = "Tabs",
        .keywords = "ungroup"},
       [](W& w) { return w.RemoveTabsFromGroup({w.active_tab_id_}); }},
      // Sleeping tabs (MEM-004, app/core/veyra_window_memory.cc).
      {{.id = "tab.sleep", .title = "Sleep tab", .category = "Tabs",
        .keywords = "memory discard suspend unload free ram"},
       [](W& w) { return w.SleepTabCommand(w.active_tab_id_); }},
      {{.id = "tab.sleepOthers", .title = "Sleep other tabs", .category = "Tabs",
        .keywords = "memory discard suspend unload free ram"},
       [](W& w) { return w.SleepOtherTabs(w.active_tab_id_) > 0; }},
      // Tabs pack 2 (app/core/veyra_window_undo.cc, veyra_window_ghost.cc).
      // TAB-016: the page sees Ctrl/Cmd+Z first; it undoes from a page only
      // while the undo toast shows and no text field has the keys.
      {{.id = "tab.undo", .title = "Undo tab action", .category = "Tabs",
        .keywords = "undo reopen close move group pin restore", .keys = {"Mod+Z"}, .page_first = true},
       [](W& w) { return (!w.key_browser_ || w.UndoKeyAllowed()) && w.Undo(); }},
      // TAB-017: a temporary tab that closes itself after a while unused.
      {{.id = "tab.newGhost", .title = "New ghost tab", .category = "Tabs",
        .keywords = "temporary disposable auto close expire", .keys = {"Mod+Alt+N"}},
       [](W& w) { return w.NewGhostTab() != 0; }},

      // Address bar, palette, sidebar.
      {{.id = "location.focus", .title = "Focus address bar", .category = "Navigation",
        .keywords = "omnibox url search location", .keys = {"Mod+L"},
        .win_keys = {"Ctrl+L", "Alt+D", "F6"}},
       [](W& w) {
         // VT-002: a collapsed tab panel opens over the page while the address
         // field has the focus (the sidebar closes it again on blur).
         if (w.sidebar_collapsed_ || w.focus_mode_) w.SetSidebarPeek(true);
         // VT-006: the auto-hiding panel comes in (the field's focus then keeps it).
         w.AutoHideShow(true, 1500);
         w.FocusAddressField();
         return true;
       }},
      {{.id = "palette.open", .title = "Command palette", .category = "Window",
        .keywords = "commands actions", .keys = {"Mod+Shift+P"}},
       [](W& w) { w.OpenPalette(static_cast<int>(PaletteWindow::Mode::kAll)); return true; }},
      {{.id = "palette.shortcuts", .title = "Keyboard shortcuts", .category = "Help",
        .keywords = "keys hotkeys cheat sheet bindings"},
       [](W& w) {
         w.OpenPalette(static_cast<int>(PaletteWindow::Mode::kShortcuts));
         return true;
       }},
      {{.id = "sidebar.toggle", .title = "Toggle sidebar", .category = "Window",
        .keywords = "hide show collapse panel tabs", .keys = {"Mod+Shift+E"}},
       [](W& w) {
         // WIN-007: in focus mode it brings the panel back (leaves the mode).
         if (w.focus_mode_) {
           w.SetFocusMode(false);
           return true;
         }
         const bool visible = w.ui_view_ && w.ui_view_->IsVisible();
         w.sidebar_hidden_ = visible;
         w.SetSidebarVisible(!visible);
         w.ReportPlacement();  // SES-001: saved with the window.
         return true;
       }},
      // VT-006: turns the auto-hiding panel on or off (the profile's setting,
      // every window). Ctrl+Cmd+S is the usual macOS "sidebar" key.
      {{.id = "sidebar.autoHide", .title = "Hide sidebar automatically", .category = "Window",
        .keywords = "auto hide autohide invisible sidebar overlay edge reveal slide full width",
        .win_keys = {"Ctrl+Shift+H"}, .mac_keys = {"Ctrl+Cmd+S"}},
       [](W& w) {
         prefs::Prefs& p = w.profile_->prefs();
         const bool on = !p.GetBool(settings::kAutoHideSidebarKey);
         if (!p.Set(settings::kAutoHideSidebarKey, on)) return false;
         // Turned on with the pointer away from the edge: the panel slides out
         // (it was in); off: back to the panel as it was.
         return true;
       }},
      // VT-002: Ctrl+Shift+E hides the whole sidebar (zen); this collapses
      // it to the icon rail (pinned tiles and favicons stay visible) or
      // expands it again. Ctrl+L still reaches the address field either way.
      {{.id = "tabPanel.toggle", .title = "Toggle tab panel", .category = "Window",
        .keywords = "collapse expand rail icons vertical tabs sidebar compact",
        .keys = {"Mod+Shift+,"}},
       [](W& w) {
         w.SetSidebarCollapsed(w.sidebar_hidden_ ? w.sidebar_collapsed_ : !w.sidebar_collapsed_);
         return true;
       }},
      {{.id = "tabPanel.toggleExpandOnHover", .title = "Expand collapsed tab panel on hover",
        .category = "Window", .keywords = "rail peek hover sidebar"},
       [](W& w) { w.SetExpandOnHover(!w.expand_on_hover_); return true; }},
      {{.id = "tabPanel.resetWidth", .title = "Reset tab panel width", .category = "Window",
        .keywords = "sidebar size default"},
       [](W& w) {
         w.SetSidebarWidth(window::kSidebarDefaultWidth, /*persist=*/true);
         return true;
       }},
      // TB-004: the bookmarks bar above the page (per profile; also in the
      // settings page). app/core/veyra_window_bookmarks_bar.cc.
      {{.id = "bookmarksBar.toggle", .title = "Show or hide bookmarks bar",
        .category = "Bookmarks", .keywords = "bookmarks bar toolbar favorites show hide",
        .keys = {"Mod+Shift+B"}},
       [](W& w) { return w.ToggleBookmarksBar(); }},

      // Page.
      {{.id = "nav.back", .title = "Back", .category = "Navigation", .keywords = "previous page",
        .win_keys = {"Alt+Left"}, .mac_keys = {"Cmd+["}},
       [](W& w) {
         if (Tab* t = w.ActiveTab(); t && t->browser) t->browser->GoBack();
         return true;
       }},
      {{.id = "nav.forward", .title = "Forward", .category = "Navigation",
        .keywords = "next page", .win_keys = {"Alt+Right"}, .mac_keys = {"Cmd+]"}},
       [](W& w) {
         if (Tab* t = w.ActiveTab(); t && t->browser) t->browser->GoForward();
         return true;
       }},
      // Home and Save page as (menu bar, UI-051; app/core/veyra_window_macnative.cc).
      {{.id = "nav.home", .title = "Home", .category = "Navigation", .keywords = "start new tab page",
        .win_keys = {"Alt+Home"}, .mac_keys = {"Cmd+Shift+H"}},
       [](W& w) { return w.GoHome(); }},
      {{.id = "page.saveAs", .title = "Save page as", .category = "Page", .keywords = "download mhtml html file",
        .keys = {"Mod+S"}, .page_first = true},
       [](W& w) { return w.SavePageAs(); }},
      {{.id = "page.reload", .title = "Reload", .category = "Page", .keywords = "refresh",
        .keys = {"Mod+R"}, .win_keys = {"F5", "Ctrl+R"}},
       [](W& w) {
         if (Tab* t = w.ActiveTab(); t && t->browser) t->browser->Reload();
         return true;
       }},
      {{.id = "page.hardReload", .title = "Hard reload", .category = "Page",
        .keywords = "refresh bypass cache", .keys = {"Mod+Shift+R"},
        .win_keys = {"Ctrl+Shift+R", "Shift+F5", "Ctrl+F5"}},
       [](W& w) {
         if (Tab* t = w.ActiveTab(); t && t->browser) t->browser->ReloadIgnoreCache();
         return true;
       }},
      // The page sees find/print/zoom keys first, like in Chrome (web apps
      // such as editors use Ctrl+F); Chrome-style tabs also run Chrome's own.
      {{.id = "page.find", .title = "Find in page", .category = "Page", .keywords = "search text",
        .keys = {"Mod+F"}, .page_first = true},
       [](W& w) { return w.FindInActiveTab(); }},
      // PG-002: the next / previous match (macOS keys like Chrome's; on
      // Windows Chromium's find bar has its own, so none are bound there).
      {{.id = "page.findNext", .title = "Find next", .category = "Page", .keywords = "search again match",
        .mac_keys = {"Cmd+G"}, .page_first = true},
       [](W& w) { return w.FindNextInActiveTab(true); }},
      {{.id = "page.findPrevious", .title = "Find previous", .category = "Page",
        .keywords = "search back match", .mac_keys = {"Cmd+Shift+G"}, .page_first = true},
       [](W& w) { return w.FindNextInActiveTab(false); }},
      {{.id = "page.print", .title = "Print", .category = "Page", .keywords = "pdf paper",
        .keys = {"Mod+P"}, .page_first = true},
       [](W& w) { return w.PrintActiveTab(); }},
      {{.id = "page.zoomIn", .title = "Zoom in", .category = "Page", .keywords = "larger bigger",
        .keys = {"Mod+=", "Mod+Shift+=", "Mod+NumpadPlus"}, .page_first = true},
       [](W& w) { w.ZoomActiveTab(+1); return true; }},
      {{.id = "page.zoomOut", .title = "Zoom out", .category = "Page", .keywords = "smaller",
        .keys = {"Mod+-", "Mod+NumpadMinus"}, .page_first = true},
       [](W& w) { w.ZoomActiveTab(-1); return true; }},
      {{.id = "page.zoomReset", .title = "Reset zoom", .category = "Page",
        .keywords = "actual size 100", .keys = {"Mod+0", "Mod+Numpad0"}, .page_first = true},
       [](W& w) { w.ZoomActiveTab(0); return true; }},
      {{.id = "devtools.toggle", .title = "Developer tools", .category = "Tools",
        .keywords = "devtools inspect console debug", .keys = {"Cmd+Alt+I"},
        .win_keys = {"F12", "Ctrl+Shift+I"}},
       [](W& w) { w.ToggleDevTools(); return true; }},
      // UI-032: stops (or allows again) the active page's JavaScript
      // dialogs while the tab stays on its site. Usable while a dialog is
      // open: the dialog is tab-modal, the palette is not.
      {{.id = "page.toggleDialogs", .title = "Block or allow dialogs from this page",
        .category = "Page", .keywords = "alert confirm prompt popup spam javascript"},
       [](W& w) { return w.ToggleDialogBlockForActiveTab(); }},

      // Full screen (WIN-005, basic): the window covers the screen and the
      // sidebar is hidden; F11 (Ctrl+Cmd+F) or Esc leaves.
      {{.id = "window.fullscreen", .title = "Full screen", .category = "Window",
        .keywords = "fullscreen maximize", .win_keys = {"F11"}, .mac_keys = {"Ctrl+Cmd+F"}},
       [](W& w) { w.ToggleFullscreen(); return true; }},
      {{.id = "window.exitFullscreen", .title = "Exit full screen", .category = "Window",
        .keys = {"Esc"}, .page_first = true, .in_palette = false},
       [](W& w) {
         if (w.fullscreen_) {
           w.ToggleFullscreen();
           return true;
         }
         // WIN-007: Esc the page did not use leaves focus mode too.
         if (w.focus_mode_) {
           w.SetFocusMode(false);
           return true;
         }
         return false;  // Esc stays the page's (and Stop).
       }},
      // WIN-007 (app/core/veyra_window_tabsplus.cc): only the page, the panel
      // a thin edge that opens it on hover; per window, never saved.
      {{.id = "window.focusMode", .title = "Focus mode", .category = "Window",
        .keywords = "zen distraction free minimal hide sidebar tabs reading",
        .keys = {"Mod+Shift+F"}, .page_first = true},
       [](W& w) {
         w.SetFocusMode(!w.focus_mode_);
         return true;
       }},
      // WS-001 split view (app/core/veyra_window_split.cc): two tabs side by side.
      {{.id = "split.toggle", .title = "Split view", .category = "Tabs",
        .keywords = "side by side two tabs pane compare open close separate", .keys = {"Mod+Shift+."}},
       [](W& w) { return w.ToggleSplit(); }},
      {{.id = "split.swap", .title = "Swap split view panes", .category = "Tabs", .keywords = "left right exchange"},
       [](W& w) { return w.SwapSplit(w.active_tab_id_); }},
      {{.id = "split.focusOther", .title = "Focus the other split view pane", .category = "Tabs",
        .keywords = "switch pane side"},
       [](W& w) {
         const int other = w.SplitPartnerShown();
         if (other) w.ActivateTab(other);
         return other != 0;
       }},
      {{.id = "split.orientation", .title = "Split view: top and bottom or side by side", .category = "Tabs",
        .keywords = "vertical horizontal rotate layout"},
       [](W& w) {
         const tabs::SplitPair* p = w.split_.Find(w.active_tab_id_);
         return p && w.SetSplitVertical(w.active_tab_id_, !p->vertical);
       }},

      // WS-002 Spaces and TAB-013 tidying (app/core/veyra_window_spaces.cc, docs/bridge/spaces.md).
      {{.id = "space.next", .title = "Next space", .category = "Spaces", .keywords = "workspace switch right",
        .win_keys = {"Ctrl+Alt+Right"}, .mac_keys = {"Ctrl+Alt+Right"}},
       [](W& w) { return w.SwitchSpaceBy(1); }},
      {{.id = "space.previous", .title = "Previous space", .category = "Spaces", .keywords = "workspace switch left",
        .win_keys = {"Ctrl+Alt+Left"}, .mac_keys = {"Ctrl+Alt+Left"}},
       [](W& w) { return w.SwitchSpaceBy(-1); }},
      {{.id = "space.new", .title = "New space", .category = "Spaces", .keywords = "workspace add create"},
       [](W& w) {
         if (w.is_private_ || w.space_list_.size() >= spaces::kMaxSpaces) return false;
         std::vector<spaces::Space> list = w.space_list_;
         std::string id;
         const std::string name = "Space " + std::to_string(list.size() + 1);
         static constexpr std::string_view kColors[] = {"green", "purple", "orange", "pink", "cyan", "red"};
         if (!spaces::AddSpace(list, name, "", kColors[list.size() % std::size(kColors)],
                               [](uint8_t* out, size_t n) {
                                 const crypto::Bytes b = crypto::RandomBytes(n);
                                 std::copy_n(b.begin(), std::min(n, b.size()), out);
                               },
                               &id)) {
           return false;
         }
         w.SaveSpaceList(list);
         w.LoadSpaceList();
         return w.SwitchSpace(id);
       }},
      {{.id = "tab.sortBySite", .title = "Sort tabs by site", .category = "Tabs", .keywords = "order domain tidy"},
       [](W& w) { w.SortTabs(spaces::SortMode::kSite); return true; }},
      {{.id = "tab.sortByTitle", .title = "Sort tabs by title", .category = "Tabs", .keywords = "order name tidy"},
       [](W& w) { w.SortTabs(spaces::SortMode::kTitle); return true; }},
      {{.id = "tab.sortByLastUsed", .title = "Sort tabs by last used", .category = "Tabs",
        .keywords = "order recent tidy"},
       [](W& w) { w.SortTabs(spaces::SortMode::kLastUsed); return true; }},
      {{.id = "tab.cleanUp", .title = "Clean up tabs", .category = "Tabs",
        .keywords = "old unused stale duplicates close tidy declutter"},
       [](W& w) {
         // The sidebar opens the panel (components/spaces/CleanupPanel.svelte, lazy).
         CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
         d->SetBool("open", true);
         w.PushEvent("spaces.cleanup", d);
         return true;
       }},

      // App.
      {{.id = "extensions.manage", .title = "Manage extensions", .category = "Tools",
        .keywords = "add-ons plugins chrome web store"},
       [](W& w) { w.NewTab("chrome://extensions/", true); return true; }},
      {{.id = "app.quit", .title = "Exit Veyra", .category = "Window",
        .keywords = "quit close all"},
       [](W&) { CefPostTask(TID_UI, base::BindOnce(&W::CloseAll)); return true; }},

      // OMN-011: page and site actions for the address bar's commands (and the
      // palette, shortcuts), app/core/veyra_window_shortcuts.cc.
      {{.id = "page.copyLink", .title = "Copy page link", .category = "Page",
        .keywords = "copy url address share clipboard"},
       [](W& w) { return w.CopyPageLink(/*clean=*/false); }},
      {{.id = "page.copyCleanLink", .title = "Copy clean link", .category = "Page",
        .keywords = "copy url address share clipboard without tracking parameters utm strip"},
       [](W& w) { return w.CopyPageLink(/*clean=*/true); }},
      {{.id = "page.openInPrivate", .title = "Open page in private window", .category = "Page",
        .keywords = "incognito private window reopen"},
       [](W& w) { return w.OpenPageInPrivateWindow(); }},
      {{.id = "site.clearData", .title = "Clear cookies and data for this site", .category = "Page",
        .keywords = "cookies site data storage delete remove forget sign out reset"},
       [](W& w) { return w.ClearActiveSiteData(); }},
  };
  return kCommands;
}

const commands::Registry& VeyraWindow::CommandRegistry() {
  if (command_registry_ && !shortcuts_dirty_) return *command_registry_;
  shortcuts_dirty_ = false;
  auto registry = std::make_unique<commands::Registry>();
  for (const WindowCommand& c : WindowCommands()) registry->Add(c.spec, "window");
  Features().ForEach([&](Feature& f) {
    const std::string owner(f.name());
    for (CommandSpec& spec : f.Commands()) {
      // A feature's ids carry its name, so RunCommand finds the owner and
      // features cannot shadow each other's commands.
      if (spec.id.rfind(owner + ".", 0) != 0) {
        LOG(ERROR) << "commands: " << owner << " may not register " << spec.id;
        continue;
      }
      const std::string id = spec.id;
      if (registry->Add(std::move(spec), owner) == commands::AddResult::kDuplicateId) {
        LOG(ERROR) << "commands: duplicate id " << id;
      }
    }
  });
  for (const commands::Conflict& c : registry->conflicts()) {
    LOG(ERROR) << "commands: " << commands::FormatChord(c.chord, registry->platform())
               << " is bound to " << c.first << "; ignored for " << c.second;
  }
  for (const std::string& bad : registry->bad_shortcuts()) {
    LOG(ERROR) << "commands: invalid shortcut " << bad;
  }
  // KEY-002: the profile's own shortcuts replace the defaults they name.
  const size_t default_conflicts = registry->conflicts().size();
  registry->ApplyCustom(CustomShortcutsNow());
  for (size_t i = default_conflicts; i < registry->conflicts().size(); ++i) {
    const commands::Conflict& c = registry->conflicts()[i];
    LOG(WARNING) << "commands: custom " << commands::FormatChord(c.chord, registry->platform()) << " of "
                 << c.second << " is " << c.first << "'s";
  }
  command_registry_ = std::move(registry);
  return *command_registry_;
}

bool VeyraWindow::RunCommand(std::string_view id) {
  for (const WindowCommand& c : WindowCommands()) {
    if (c.spec.id != id) continue;
    // TAB-016: tab actions can be undone (Pin or unpin: which one).
    UndoScope undo_scope(this, tabs::UndoKindForCommand(
                                   id, id == "tab.togglePin" ? std::optional<bool>(!IsTabPinned(active_tab_id_))
                                                             : std::nullopt));
    return c.run(*this);
  }
  const commands::Command* command = CommandRegistry().Find(id);
  if (!command) return false;
  TabInfo info;
  info.window_id = window_id_;
  info.is_private = is_private_;
  if (const Tab* tab = ActiveTab()) info = MakeTabInfo(*tab);
  bool handled = false;
  Features().ForEach([&](Feature& f) {
    if (!handled && f.name() == command->owner) handled = f.RunCommand(id, info);
  });
  return handled;
}

// ---------------------------------------------------------------------------
// Keyboard

bool VeyraWindow::HandleShortcut(const CefKeyEvent& event, bool pre,
                                 bool* is_keyboard_shortcut) {
  if (event.type != KEYEVENT_RAWKEYDOWN) return false;
  const uint32_t m = event.modifiers;
  // AltGr (Ctrl+Alt on Windows) types characters (Polish ń = AltGr+N): never a shortcut.
  if (m & EVENTFLAG_ALTGR_DOWN) return false;
  const bool ctrl = (m & EVENTFLAG_CONTROL_DOWN) != 0;
  const bool shift = (m & EVENTFLAG_SHIFT_DOWN) != 0;
  const bool alt = (m & EVENTFLAG_ALT_DOWN) != 0;
  const bool meta = (m & EVENTFLAG_COMMAND_DOWN) != 0;
  const int key = event.windows_key_code;
  // Page full screen: Esc leaves it before the page sees the key, like
  // Chrome (a page cannot keep the user in full screen).
  if (pre && page_fullscreen_tab_ && key == 0x1B /* VK_ESCAPE */ && !ctrl && !shift && !alt &&
      !meta) {
    ExitPageFullscreen();
    return true;
  }
  const commands::Chord chord = commands::ChordFromEvent(key, ctrl, shift, alt, meta);
  const commands::Command* command = CommandRegistry().Match(chord);
  // Esc is a command only while in full screen (or focus mode, WIN-007).
  if (command && command->spec.id == "window.exitFullscreen" && !fullscreen_ && !focus_mode_) {
    command = nullptr;
  }
  if (command) {
    // KEY-002: a custom key is the browser's before the page can take it.
    if (pre && command->spec.page_first && !command->custom) {
      // The page sees it first; OnKeyEvent runs it if the page did not
      // handle it.
      if (is_keyboard_shortcut) *is_keyboard_shortcut = true;
      return false;
    }
    if (pre || command->spec.page_first) {
      if (RunCommand(command->spec.id)) {
        if (!pre) ++page_first_runs_;
        return true;
      }
    }
    if (!pre) return false;
  }
  if (!pre) return false;
  // Legacy Feature::OnShortcut for Ctrl/Cmd or Alt combinations nobody
  // registered as a command.
  const bool primary = commands::CurrentPlatform() == commands::Platform::kMac ? meta : ctrl;
  if (primary || alt) {
    TabInfo info;
    info.window_id = window_id_;
    info.is_private = is_private_;
    if (const Tab* tab = ActiveTab()) info = MakeTabInfo(*tab);
    bool handled = false;
    NotifyFeatures([&](Feature& f) {
      if (!handled) handled = f.OnShortcut(info, key, primary, shift, alt);
    });
    if (handled) return true;
  }
  return false;
}

bool VeyraWindow::OnKeyEvent(CefRefPtr<CefBrowser> browser, const CefKeyEvent& event,
                             CefEventHandle os_event) {
  // A tab moved to another window (TAB-002): its shortcuts act there.
  if (VeyraWindow* owner = MovedTabOwner(browser)) {
    return owner->OnKeyEvent(browser, event, os_event);
  }
  key_browser_ = browser;  // TAB-016: Ctrl/Cmd+Z depends on where the key came from.
  const bool handled = HandleShortcut(event, /*pre=*/false, nullptr);
  key_browser_ = nullptr;
  return handled;
}

// ---------------------------------------------------------------------------
// Tab selection, sidebar, full screen

bool VeyraWindow::SelectTab(int index) {
  std::vector<int> open;
  for (const auto& tab : tabs_) {
    if (!tab->closing && tab->space == active_space_) open.push_back(tab->id);  // WS-002: the shown space.
  }
  if (open.empty()) return false;
  if (index < 0) index = static_cast<int>(open.size()) - 1;
  if (index >= static_cast<int>(open.size())) return false;  // Like Chrome.
  ActivateTab(open[static_cast<size_t>(index)]);
  return true;
}

bool VeyraWindow::SelectAdjacentTab(int delta) {
  std::vector<int> open;
  for (const auto& tab : tabs_) {
    if (!tab->closing && tab->space == active_space_) open.push_back(tab->id);  // WS-002: the shown space.
  }
  if (open.size() < 2) return false;
  const auto it = std::find(open.begin(), open.end(), active_tab_id_);
  const long n = static_cast<long>(open.size());
  const long idx = it == open.end() ? 0 : it - open.begin();
  const long next = ((idx + delta) % n + n) % n;
  ActivateTab(open[static_cast<size_t>(next)]);
  return true;
}

void VeyraWindow::SetSidebarVisible(bool visible) {
  if (!ui_view_ || !window_) return;
  if (ui_view_->IsVisible() == visible) return;
  if (!visible) FocusActiveTab();  // The sidebar must not keep the focus.
  ui_view_->SetVisible(visible);
  UpdateStripLead();  // macOS: the traffic lights move over the strip.
  window_->Layout();
  OnTabAreaLayoutChanged();
}

void VeyraWindow::ToggleFullscreen() {
  if (!window_) return;
  if (page_fullscreen_tab_) {
    // F11 while a page is in full screen leaves full screen altogether
    // (like Chrome), whether or not F11 had put the window there.
    fullscreen_ = false;
    page_fullscreen_set_window_ = true;  // The window leaves it as well.
    ExitPageFullscreen();
    return;
  }
  fullscreen_ = !fullscreen_;
  window_->SetFullscreen(fullscreen_);
  SetSidebarVisible(!fullscreen_ && !sidebar_hidden_);
  ApplyStripVisibility();
}

void VeyraWindow::OnWindowFullscreenTransition(CefRefPtr<CefWindow> window,
                                               bool is_completed) {
  if (!is_completed || !window_) return;
  // Left full screen some other way (OS): bring the sidebar back.
  if (fullscreen_ && !window_->IsFullscreen()) {
    fullscreen_ = false;
    SetSidebarVisible(!sidebar_hidden_ && !page_fullscreen_tab_);
  }
  // ...and the page leaves it too.
  if (page_fullscreen_tab_ && !window_->IsFullscreen()) ExitPageFullscreen();
  // macOS animates into full screen for longer than the relayouts after
  // EnterPageFullscreen wait, and hands the keys to the window at the end.
  if (page_fullscreen_tab_ && page_fullscreen_tab_ == active_tab_id_ && window_->IsFullscreen()) {
    FocusActiveTab();
  }
  ApplyStripVisibility();
  OnTabAreaLayoutChanged();
  // macOS: the traffic lights hide in full screen; the sidebar's nav row
  // takes their room (layout event "inset").
  if (platform::SystemButtonsInset() > 0) PushLayout();
  ReportPlacement();  // SES-001: whose full screen it is (Veyra's or the system's).
}

void VeyraWindow::OnFullscreenModeChange(CefRefPtr<CefBrowser> browser, bool fullscreen) {
  // A tab moved to another window (TAB-002): that window goes full screen.
  if (VeyraWindow* owner = MovedTabOwner(browser)) {
    return owner->OnFullscreenModeChange(browser, fullscreen);
  }
  if (!window_ || IsUiBrowser(browser)) return;
  Tab* tab = FindTabByBrowser(browser);
  if (!tab) return;
  LOG(INFO) << "window " << window_id_ << ": tab " << tab->id << " page full screen "
            << (fullscreen ? "on" : "off");
  if (!fullscreen) {
    if (tab->id == page_fullscreen_tab_) RestoreFromPageFullscreen();
  } else if (tab->id != active_tab_id_ || tab->closing || closing_ || HasWarningNoticeFor(tab->id)) {
    // Only the page the user sees may cover the screen, and not while a
    // warning about it is shown (SAFE-004: a fake verification page going
    // full screen again over the clipboard warning).
    browser->GetHost()->ExitFullscreen(/*will_cause_resize=*/true);
  } else {
    EnterPageFullscreen(tab->id);
  }
  // Chromium moved the tab's window (see EnterPageFullscreen in the header);
  // put it back, and keep a hidden tab hidden (leaving shows the window).
  RelayoutTabWindowsSoon();
}

void VeyraWindow::EnterPageFullscreen(int tab_id) {
  if (!window_ || page_fullscreen_tab_ == tab_id) return;
  if (page_fullscreen_tab_) ExitPageFullscreen();  // Another tab's (not expected).
  page_fullscreen_tab_ = tab_id;
  DismissSidebarPopups("fullscreen");
  // The window's own monitor; the window's state (maximized or normal
  // bounds) comes back when it leaves. Already there with F11 or in the
  // system's full screen (macOS green button): then it stays there after.
  page_fullscreen_set_window_ = !window_->IsFullscreen();
  if (page_fullscreen_set_window_) window_->SetFullscreen(true);
  SetSidebarVisible(false);
  ApplyStripVisibility();  // Strip and bookmarks bar.
  UpdateNoticeBar();
  content_->Layout();
  OnTabAreaLayoutChanged();
  // The keys stay with the page in full screen (Space / K, arrows, F, Esc in
  // the player): the window going full screen hands the focus to the frame
  // (Windows: its own HWND; macOS: the content view), so the page had none
  // until a click. The relayouts after this (RelayoutTabWindowsSoon) repeat it
  // while the window settles.
  refocus_page_tab_ = tab_id;
  FocusActiveTab();
}

void VeyraWindow::ExitPageFullscreen() {
  const int tab_id = page_fullscreen_tab_;
  if (!tab_id) return;
  if (Tab* tab = FindTabById(tab_id); tab && tab->browser) {
    // Synchronous: OnFullscreenModeChange(false) restores the window.
    tab->browser->GetHost()->ExitFullscreen(/*will_cause_resize=*/true);
  }
  RestoreFromPageFullscreen();  // If the page had left already.
  RelayoutTabWindowsSoon();
}

void VeyraWindow::RestoreFromPageFullscreen() {
  if (!page_fullscreen_tab_) return;
  page_fullscreen_tab_ = 0;  // First: the transition callbacks see it gone.
  const bool set_window = page_fullscreen_set_window_;
  page_fullscreen_set_window_ = false;
  if (!window_) return;
  // Only the full screen the page started ends with it: a window that was in
  // full screen before (F11, or the macOS green button with |fullscreen_|
  // false) stays there when a video leaves its full screen.
  if (set_window && !fullscreen_ && window_->IsFullscreen()) window_->SetFullscreen(false);
  SetSidebarVisible(!fullscreen_ && !sidebar_hidden_);
  ApplyStripVisibility();
  UpdateNoticeBar();
  if (content_) content_->Layout();
  OnTabAreaLayoutChanged();
  ApplyTabVisibility();
  ReportPlacement();
  // The keys stay with the page (its shortcuts, another full screen
  // request: Chromium grants that only to a focused page). The window
  // leaving full screen can move the focus again a moment later, so the
  // relayouts below repeat this unless the sidebar took the keys since.
  refocus_page_tab_ = active_tab_id_;
  FocusActiveTab();
}

void VeyraWindow::RelayoutTabWindowsSoon() {
  auto relayout = [](CefRefPtr<VeyraWindow> self, bool last) {
    if (!self->window_ || self->closing_) return;
    self->OnTabAreaLayoutChanged();
    self->ApplyTabVisibility();
    if (self->refocus_page_tab_ && self->refocus_page_tab_ == self->active_tab_id_ &&
        (!self->page_fullscreen_tab_ || self->page_fullscreen_tab_ == self->active_tab_id_)) {
      self->FocusActiveTab();
    }
    if (last) self->refocus_page_tab_ = 0;
  };
  relayout(this, false);
  CefPostTask(TID_UI, base::BindOnce(relayout, CefRefPtr<VeyraWindow>(this), false));
  CefPostDelayedTask(TID_UI, base::BindOnce(relayout, CefRefPtr<VeyraWindow>(this), true), 250);
}

// ---------------------------------------------------------------------------
// Command palette (KEY-003)

void VeyraWindow::OpenPalette(int mode) {
  if (!window_ || closing_) return;
  PaletteWindow::Options options;
  options.opener_window_id = window_id_;
  options.opener = window_;
  options.mode = static_cast<PaletteWindow::Mode>(mode);
  options.theme = profile_->prefs().GetString("appearance.theme");
  options.finish = GetUiFinish(profile_->context());  // THM-013, with its parameters.
  options.is_private = is_private_;
  PaletteWindow::Toggle(options);
}

bool VeyraWindow::HandleCommandBridge(const std::string& cmd,
                                      CefRefPtr<CefDictionaryValue> args,
                                      CefRefPtr<Callback> callback) {
  if (cmd == "commands.run") {
    const std::string id = StringArg(args, "id");
    if (!commands::Registry::IsValidId(id) || !CommandRegistry().Find(id)) {
      callback->Failure(404, "unknown command");
      return true;
    }
    // OMN-011: {record: true} (the address bar's commands) makes it a recent
    // command like the palette does; private windows leave no trace.
    if (args->GetType("record") == VTYPE_BOOL && args->GetBool("record") && !is_private_) {
      prefs::Prefs& prefs = RegisteredRecentPrefs(profile_);
      commands::RecentCommands recents =
          commands::RecentCommands::Parse(prefs.GetString(commands::kRecentCommandsPref));
      recents.Push(id);
      prefs.Set(commands::kRecentCommandsPref, recents.Serialize());
    }
    const bool ran = RunCommand(id);
    callback->Success(ran ? "{\"ok\":true,\"ran\":true}" : "{\"ok\":true,\"ran\":false}");
    return true;
  }
  // OMN-011 / KEY-002: commands.list, commands.openSettings (veyra_window_shortcuts.cc).
  if (cmd != "palette.open") {
    if (HandleCommandListBridge(cmd, args, callback)) return true;
    callback->Failure(404, "unknown command");
    return true;
  }
  // palette.open {mode?: "all" | "tabs" | "keys"}
  const std::string mode = StringArg(args, "mode");
  PaletteWindow::Mode m = PaletteWindow::Mode::kAll;
  if (mode == "tabs") {
    m = PaletteWindow::Mode::kTabs;
  } else if (mode == "keys") {
    m = PaletteWindow::Mode::kShortcuts;
  } else if (!mode.empty() && mode != "all") {
    callback->Failure(400, "mode must be all, tabs or keys");
    return true;
  }
  OpenPalette(static_cast<int>(m));
  callback->Success("{\"ok\":true}");
  return true;
}

// static
void VeyraWindow::HandlePaletteQuery(int window_id, const std::string& cmd,
                                     CefRefPtr<CefDictionaryValue> args,
                                     CefRefPtr<Callback> callback) {
  CEF_REQUIRE_UI_THREAD();
  VeyraWindow* window = FromId(window_id);
  if (!window || window->closing_ || !window->window_) {
    callback->Failure(410, "the window that opened the palette is gone");
    PaletteWindow::CloseCurrent();
    return;
  }
  window->HandlePaletteCommand(cmd, args, callback);
}

void VeyraWindow::HandlePaletteCommand(const std::string& cmd,
                                       CefRefPtr<CefDictionaryValue> args,
                                       CefRefPtr<Callback> callback) {
  // Acts after the palette closed, in this (the opening) window: the
  // palette's window gives the focus back first.
  auto later = [this](base::OnceCallback<void(VeyraWindow*)> task) {
    PaletteWindow::CloseCurrent();
    CefPostTask(TID_UI, base::BindOnce(
                            [](CefRefPtr<VeyraWindow> self,
                               base::OnceCallback<void(VeyraWindow*)> task) {
                              if (self->closing_ || !self->window_) return;
                              self->window_->Activate();
                              std::move(task).Run(self.get());
                            },
                            CefRefPtr<VeyraWindow>(this), std::move(task)));
  };

  if (cmd == "palette.list") {
    const commands::Registry& registry = CommandRegistry();
    CefRefPtr<CefListValue> list = CefListValue::Create();
    for (const commands::Command& c : registry.commands()) {
      CefRefPtr<CefDictionaryValue> item = CefDictionaryValue::Create();
      item->SetString("id", c.spec.id);
      item->SetString("title", c.spec.title);
      item->SetString("category", c.spec.category);
      item->SetString("keywords", c.spec.keywords);
      CefRefPtr<CefListValue> keys = CefListValue::Create();
      for (const commands::Chord& chord : c.chords) {
        keys->SetString(keys->GetSize(), commands::FormatChord(chord, registry.platform()));
      }
      item->SetList("keys", keys);
      // KEY-002: the same keys as key strings, for the page's own key handling.
      CefRefPtr<CefListValue> specs = CefListValue::Create();
      for (const commands::Chord& chord : c.chords) {
        specs->SetString(specs->GetSize(), commands::ChordSpec(chord, registry.platform()));
      }
      item->SetList("specs", specs);
      item->SetBool("palette", c.spec.in_palette);
      list->SetDictionary(list->GetSize(), item);
    }
    CefRefPtr<CefListValue> recent = CefListValue::Create();
    const commands::RecentCommands recents = commands::RecentCommands::Parse(
        RegisteredRecentPrefs(profile_).GetString(commands::kRecentCommandsPref));
    for (const std::string& id : recents.ids()) {
      if (registry.Find(id)) recent->SetString(recent->GetSize(), id);
    }
    // TAB-009: open tabs in every window of this profile with the same
    // private-ness (a private window never lists normal tabs and back).
    CefRefPtr<CefListValue> tabs = CefListValue::Create();
    for (const TabInfo& t : profile_->host().AllTabs()) {
      if (t.is_private != is_private_) continue;
      CefRefPtr<CefDictionaryValue> tab = CefDictionaryValue::Create();
      tab->SetInt("id", t.tab_id);
      tab->SetInt("windowId", t.window_id);
      tab->SetString("title", t.display_title());  // TAB-014: its name.
      tab->SetString("url", t.url);
      tab->SetBool("active", t.active);
      tab->SetBool("here", t.window_id == window_id_);
      tabs->SetDictionary(tabs->GetSize(), tab);
    }
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    out->SetString("platform",
                   registry.platform() == commands::Platform::kMac ? "mac" : "win");
    out->SetBool("private", is_private_);
    out->SetList("commands", list);
    out->SetList("recent", recent);
    out->SetList("tabs", tabs);
    callback->Success(ToJson(out));
    return;
  }

  if (cmd == "palette.run") {
    const std::string id = StringArg(args, "id");
    if (!commands::Registry::IsValidId(id) || !CommandRegistry().Find(id)) {
      callback->Failure(404, "unknown command");
      return;
    }
    // Recent commands are per profile; private windows leave no trace.
    if (!is_private_) {
      prefs::Prefs& prefs = RegisteredRecentPrefs(profile_);
      commands::RecentCommands recents =
          commands::RecentCommands::Parse(prefs.GetString(commands::kRecentCommandsPref));
      recents.Push(id);
      prefs.Set(commands::kRecentCommandsPref, recents.Serialize());
    }
    callback->Success("{\"ok\":true}");
    LOG(INFO) << "palette: run " << id << " in window " << window_id_;
    later(base::BindOnce([](std::string id, VeyraWindow* w) { w->RunCommand(id); }, id));
    return;
  }

  if (cmd == "palette.activateTab") {
    const int tab_id = args->GetType("tabId") == VTYPE_INT ? args->GetInt("tabId") : 0;
    bool found = false;
    for (const TabInfo& t : profile_->host().AllTabs()) {
      found = found || (t.tab_id == tab_id && t.is_private == is_private_);
    }
    if (!found) {
      callback->Failure(404, "unknown tab");
      return;
    }
    callback->Success("{\"ok\":true}");
    LOG(INFO) << "palette: activate tab " << tab_id;
    PaletteWindow::CloseCurrent();
    // FeatureHost::ActivateTab activates the tab and focuses its window.
    CefPostTask(TID_UI, base::BindOnce(
                            [](BrowserProfile* profile, int id) {
                              if (profile->loaded()) profile->host().ActivateTab(id);
                            },
                            profile_, tab_id));
    return;
  }

  if (cmd == "palette.openUrl") {
    const std::string url = StringArg(args, "url");
    const std::string where = StringArg(args, "where");
    if (!IsPaletteOpenableUrl(url) || (!where.empty() && where != "tab" && where != "current")) {
      callback->Failure(400, "expected {url: http(s)/file URL, where?: tab|current}");
      return;
    }
    callback->Success("{\"ok\":true}");
    later(base::BindOnce(
        [](std::string url, bool current, VeyraWindow* w) {
          Tab* tab = current ? w->ActiveTab() : nullptr;
          if (tab && tab->browser && !tab->closing) {
            tab->url = url;
            tab->browser->GetMainFrame()->LoadURL(url);
            w->FocusActiveTab();
            w->PushState();
          } else {
            w->NewTab(url, /*activate=*/true);
          }
        },
        url, where == "current"));
    return;
  }

  if (cmd == "palette.openSettings") {
    const std::string section = StringArg(args, "section");
    if (!IsSettingsSection(section)) {
      callback->Failure(400, "expected {section: [a-z0-9-]{0,40}}");
      return;
    }
    callback->Success("{\"ok\":true}");
    later(base::BindOnce(
        [](std::string section, VeyraWindow* w) {
          w->NewTab(section.empty() ? std::string("veyra://settings/")
                                    : "veyra://settings/#" + section,
                    /*activate=*/true);
        },
        section));
    return;
  }

  // Profiles (switch / add, docs/bridge/profiles.md).
  if (cmd.rfind("profiles.", 0) == 0) {
    if (!ProfileHub::AllowCommandFromPage(kPaletteHost, cmd)) {
      callback->Failure(403, "forbidden");
      return;
    }
    ProfileHub::Get().HandleCommand(cmd, args, profile_, callback);
    return;
  }

  // Read-only feature commands the palette may use (bookmarks/history
  // search, recently closed), as this window's caller.
  Feature* feature = Features().FindForCommand(cmd);
  if (!feature) {
    callback->Failure(404, "unknown command");
    return;
  }
  if (!feature->AllowCommandFromPage(kPaletteHost, cmd)) {
    LOG(WARNING) << "The command palette may not call " << cmd;
    callback->Failure(403, "forbidden");
    return;
  }
  BridgeRequest req;
  req.cmd = cmd;
  req.args = args;
  req.page_host = kPaletteHost;
  req.window_id = window_id_;
  req.tab_id = 0;
  req.is_private = is_private_;
  feature->HandleCommand(req, callback);
}

}  // namespace veyra
