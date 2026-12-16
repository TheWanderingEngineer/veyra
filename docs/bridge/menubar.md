# menubar (macOS menu bar)

The macOS menu bar (UI-051, OSM-001). No bridge commands in normal builds: the bar is native AppKit. What it holds,
its keys and its validation rules: `app/features/menubar/core/menu_model.{h,cc}` (CEF- and AppKit-free, unit tested in
`tests/unit/menubar_model_test.cc`); AppKit side: `app/features/menubar/menu_bar_mac.{h,mm}`, installed by
`app/main_mac.mm` (`veyra::menubar::InstallMainMenu()`). State from the key Veyra window:
`VeyraWindow::MenuBarState` (`app/core/veyra_window_macnative.cc`). End to end: `tests/mac/menubar_e2e_mac.sh`
(Alloy tabs and `--veyra-chrome-tabs`).

## Menus

| Menu | Items |
|---|---|
| Veyra | About Veyra, Settings… ⌘,, Services, Hide Veyra ⌘H, Hide Others ⌥⌘H, Show All, Quit Veyra ⌘Q |
| File | New Tab ⌘T, New Window ⌘N, New Private Window ⇧⌘N, New Ghost Tab ⌥⌘N, Open Location… ⌘L, Close Tab ⌘W, Close Window ⇧⌘W, Reopen Closed Tab ⇧⌘T, Save Page As… ⌘S, Share (macOS 13+: the system share menu for the page's address), Print… ⌘P |
| Edit | Undo, Redo, Cut, Copy, Paste, Paste and Match Style ⌥⇧⌘V, Delete, Select All (responder chain), Find › Find… ⌘F / Find Next ⌘G / Find Previous ⇧⌘G, Saved Passwords… (Settings › Passwords), Speech › Start / Stop Speaking; then AppKit's own AutoFill, Writing Tools, Start Dictation and Emoji & Symbols, which macOS adds to every app's Edit menu |
| View | Hide / Show Sidebar ⇧⌘E, Show / Hide Bookmarks Bar ⇧⌘B, Focus Mode ⇧⌘F, Reload Page ⌘R, Force Reload Page ⇧⌘R, Actual Size ⌘0, Zoom In ⌘=, Zoom Out ⌘-, Reader View ⌥⌘R, Translate Page ⇧⌘Y, Enter / Exit Full Screen ⌃⌘F, Developer Tools ⌥⌘I |
| History | Back ⌘[, Forward ⌘], Home ⇧⌘H, Show All History ⌘Y, Recently Closed › (15 tabs and windows; picking one reopens it), the 15 most recent pages |
| Bookmarks | Bookmark This Page… ⌘D, Show All Bookmarks ⌥⌘B, Add to Reading List ⇧⌘D, Show Reading List ⇧⌘L, the bookmarks bar's contents (folders as submenus, filled when they open), Other / Mobile bookmarks as submenus |
| Profiles | every profile (the window's checked; picking one focuses its window or opens one), Manage Profiles… |
| Tab | Pin / Unpin, Mute / Unmute, Duplicate, Rename…, Move to New Window, Add to New Group, Remove from Group, Sleep, Sleep Other Tabs, Close Other Tabs, Close Tabs Below, Close Duplicate Tabs, Search Tabs… ⇧⌘A |
| Window | Minimize ⌘M, Zoom, Select Next Tab ⌃Tab, Select Previous Tab ⌃⇧Tab, the window's tabs (first eight ⌘1…⌘8, the active one checked; up to 40), Task Manager, Downloads ⇧⌘J, Extensions, Bring All to Front, then AppKit's window list |
| Help | Keyboard Shortcuts, Command Palette ⇧⌘P |

History and bookmark items open in the active tab, or in a new tab with ⌘ held. In a private window Recently Closed
is empty and Reopen Closed Tab is disabled (the list holds normal windows' tabs only).

## How it works

- **Where items act.** Command items run `VeyraWindow::RunCommandInActiveWindow(id)`: the most recently active Veyra
  window, also while the command palette, the find bar or another of Veyra's own windows has the keys, with either
  Mac tab style. With no window open, the items that open one (New Window, New Private Window, New Tab) open a window;
  the rest are disabled. Edit, Hide, Minimize and Speech are AppKit actions down the responder chain (so Copy /
  Paste work in text fields of every window); macOS adds its own AutoFill, Writing Tools, Dictation and Emoji &
  Symbols items to the Edit menu (Veyra keeps them: they are what every Mac app has).
- **Validation from state.** `validateMenuItem:` reads the key window's state once per event (cached 0.25 s:
  a menu validates all of its items in one go) and asks `menubar::IsEnabled` / `TitleFor`: Back / Forward from the
  page's history, Zoom from `CanZoom`, page items only with a page, Save / Bookmark / Reader / Translate only on web
  pages, tab items by tab count, toggles say what they will do.
- **Dynamic sections** (recent pages, recently closed, bookmarks, the window's tabs, Share, profiles) are filled in
  `menuWillOpen:` and never in the background: AppKit does not call it for key-equivalent lookups, so typing never
  reads history or bookmarks. They ask the same feature commands as the sidebar (`history.search`,
  `session.recentlyClosed`, `bookmarks.tree` / `bookmarks.children`) through
  `VeyraWindow::CallFeatureInActiveWindow`; a late answer for an older opening is dropped.
- **Keys: one function.** Every command item's key equivalent comes from `menubar::MenuShortcutFor(id)`
  (`menu_bar_mac.h`): the keys in effect, the user's own included (KEY-002: `commands::ShortcutsFor(id)`, the table
  the windows publish, docs/bridge/commands.md); the registry's macOS defaults (`menu_model.cc DefaultShortcut`) only
  before the first window published and for items that are no command. `RefreshKeyEquivalents()` runs from the table's
  change notification (main thread). While Settings > Keyboard shortcuts records a key (`ShortcutRecordingActive()`),
  the main menu takes no key equivalents, so ⌘T, ⌘C... reach the recorder. The e2e test compares every item with the
  registry's `palette.list`.
- **A shortcut fires once.** Veyra's window handles its own keys first (`OnPreKeyEvent`, or `OnKeyEvent` for keys the
  page may take); CEF hands only unhandled keys to `[NSApp mainMenu] performKeyEquivalent:`, so a key runs either in
  the window or through the menu, never both. Checked end to end with ⌘T / ⌘W, page and palette in front.

## Test hook (test builds only)

`menubar.test` (sidebar; `app/features/menubar/menubar_test_mac.mm`, compiled only with `VEYRA_TEST_HOOKS`):

| Args | Reply |
|---|---|
| `{action: 'dump', path?: string[]}` | `{menus: [{title, items}], servicesMenu, windowsMenu, helpMenu}` or `{items}` of one menu; an item: `{title, selector, command?, key?, data?, enabled, hidden, checked, dynamic, keyEquivalent, keyMask, submenuTitle?, items?}` (validated first) |
| `{action: 'open', path}` | `{delegate}`: runs the menu's `menuWillOpen:` (fills its dynamic sections) |
| `{action: 'invoke', path: [...menus, item]}` | `{enabled}`: validates, then `performActionForItemAtIndex:` (as a click) |
| `{action: 'key', key, mods?: ('cmd' \| 'shift' \| 'alt' \| 'ctrl')[]}` | `{keyWindow}`: a key down / up posted to Veyra's own queue |
| `{action: 'keys'}` | `{menu: {id: key}, registry: {id: key[]}}` |
