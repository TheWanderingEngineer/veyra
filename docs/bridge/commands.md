# commands bridge (commands from the address bar, custom keyboard shortcuts)

Two things built on the command registry (`app/services/commands/`, the window and feature commands; the palette's
own contract is [palette.md](palette.md)):

- **OMN-011, commands from the address bar.** Typing in the address bar also matches the registry and every Settings
  row; matches show as a quiet "Actions" section of the dropdown (icon, name, shortcut). Enter or a click runs them.
- **KEY-002 / KEY-005, your own keyboard shortcuts.** Settings > Keyboard shortcuts (`veyra://settings/#shortcuts`)
  lists every command with its keys; any key combination can be recorded, removed, swapped with another command's
  or reset. Changes apply at once in every window of the profile (native key handling, the palette, the sidebar's
  hints, the Mac menu bar) and sync.

Handled by the core (`app/core/veyra_window_shortcuts.cc`, `veyra_window_commands.cc`), not by a feature.

## Address bar (sidebar, ui/BRIDGE.md)

| Command | Args | Reply | Notes |
|---|---|---|---|
| `commands.list` | `{}` | `{platform: "win" \| "mac", private: boolean, commands: Command[], recent: string[]}` | The window's registry with the keys in effect now, and the profile's recent command ids. Asked on every focus of the address bar and on every open of the main menu (its shortcut hints) |
| `commands.run` | `{id: string, record?: boolean}` | `{ok: true, ran: boolean}` | As in palette.md; `record: true` also makes `id` the most recent command (not in private windows): the address bar sets it |
| `commands.openSettings` | `{section: string}` (`[a-z0-9-]{0,40}`) | `{ok: true}` | Opens `veyra://settings/#<section>` (a section or a row: UI-022 deep links) in a new foreground tab. `400` otherwise |

`Command = {id, title, category, keywords, keys: Key[], palette: boolean}`, `Key = {spec, text, aria}`:

- `spec` the key string (`"Ctrl+Shift+T"`, Mac `"Shift+Cmd+T"`): what `shortcuts.set` takes and `ui/src/lib/keys.ts`
  matches against key events (by `keyCode`, so it works on every layout);
- `text` the display (`"Ctrl+Shift+T"`, `"⇧⌘T"`: Windows order Ctrl, Alt, Shift; Mac ⌃⌥⇧⌘);
- `aria` the `aria-keyshortcuts` form (`"Control+Shift+T"`, `"Shift+Meta+T"`).

The palette's `palette.list` commands also carry `specs: string[]` (the same keys as key strings): the palette's own
"close" and "search tabs" keys follow the user's keys for `palette.open` and `tab.search`.

### What the address bar shows (ui/src/components/omnibox/commandMatch.ts)

- Nothing for fewer than 2 characters, for text that looks like an address (`github.com`, `localhost:3000`, a path),
  and without a strong match: every typed word at a word start of the command's name, a synonym (`close dupes`,
  `kill tab`, `incognito`, `silence`, `copy url`), or a curated plain-language phrase of the intent lexicon (`make text
  bigger`, Arabic too). "settings <words>" looks up the Settings rows (`settings passwords`).
- At most 3 rows, below the top suggestion; first only when the text clearly names a command (its whole name, or every
  word of a multi-word query: `close duplicate tabs`). Enter on the field never runs a command: only a selected or
  clicked row does.
- A leading `>` asks for commands only: up to 8, matched loosely, recent first; no history, tab, inline or remote
  suggestions (nothing typed after `>` is sent to a search engine); Enter runs the top one.
- Hidden: palette-only rows (`palette: false`), `location.focus`, `palette.open`, `tab.search`,
  `window.exitFullscreen`; in private windows also `page.openInPrivate`, `site.clearData`, `window.newPrivate`.
- Settings rows come from `ui/src/pages/settings/sections.ts`, read from its source text (a lazy chunk;
  `parseSections`, checked against the module by `ui/tests/commands.test.mjs`), so new sections and rows appear
  without any change here.
- Local only: matching runs in the sidebar on the registry it was given; nothing typed leaves the device.
- Speed: under 1 ms per keystroke on a 200-command registry (median 0.4 ms, worst 0.7 ms; the intent index, 25 ms,
  is built after focus and kept while the registry's names stay the same).

Page and site commands added for it (window commands, `category: "Page"`; also in the palette and bindable):
`page.copyLink` (the active tab's URL to the clipboard), `page.copyCleanLink` (the same without tracking parameters,
Shields' list, http(s) only), `page.openInPrivate` (the active http(s) page in a new private window; not from a
private window), `site.clearData` (the privacy feature's `privacy.clearSiteData` for the active tab's origin:
cookies, storage and cache of that site; not in private windows). `ran: false` when the page has nothing to act on.

## Settings > Keyboard shortcuts (settings page only)

Accepted only from `veyra://settings/` (any other page host: `403`/`404`). The settings page's own commands
(docs/bridge/settings.md) are unchanged.

| Command | Args | Reply | Notes |
|---|---|---|---|
| `shortcuts.list` | `{}` | `{platform, commands: [{id, title, category, keywords, keys: Key[], defaults: Key[], custom: boolean, palette: boolean}]}` | Every command in registry order; `custom` when the user changed its keys |
| `shortcuts.check` | `{id, key: spec}` | `Check` | What `shortcuts.set` would say about one key, without changing anything |
| `shortcuts.record` | `{id}` | `Check` or `{cancelled: true}` | Waits (up to 60 s) for the next key combination pressed in the settings tab. Meanwhile the browser process holds every key of that tab: no shortcut, page or Chrome key acts on it. Modifier keys alone wait; Esc cancels; Tab / Shift+Tab cancel and move the focus on (KEY-005). One recording per window: a new `record` cancels the previous one |
| `shortcuts.cancel` | `{}` | `{ok: true}` | Ends a recording (the pending `record` answers `{cancelled: true}`). The page also sends it when it loses focus or is hidden |
| `shortcuts.set` | `{id, keys: spec[] (≤ 4), resolve?: "replace" \| "swap"}` | `{ok: true}` | The command's keys become exactly `keys` (`[]` = no shortcut). Each key must pass the rules below (`400` does not parse, `422` refused). A key another command has: `409 "used by <id>"`, unless `resolve`: `replace` takes it from the other command, `swap` also gives the other command the keys `id` gave up. Keys equal to the defaults reset the command |
| `shortcuts.reset` | `{id}` | `{ok: true}` | Back to the defaults |
| `shortcuts.resetAll` | `{}` | `{ok: true}` | Every command back to its defaults |

`Check = {spec, text, aria, problem: "" | "unsupported" | "needsModifier" | "reserved", reason: string, conflict: {id,
title} | null}`.

Rules (`app/services/commands/custom_shortcuts.cc`, `CheckUserChord`):

- **No single keys while typing**: every key but F1–F24 needs Ctrl or Alt (Windows) / ⌘ or ⌃ (Mac); Shift alone is
  not enough (it types). A command's own default keys are always allowed.
- **Reserved keys** the system or text editing needs, with the reason shown: Windows Alt+Tab, Alt+F4, Ctrl+Alt+Del,
  Ctrl+Esc, Ctrl+Shift+Esc, Alt+Space, Ctrl+C/V/X/A/Z/Y, Ctrl+Shift+Z/V, Ctrl+Backspace/Delete, Ctrl(+Shift)+arrows,
  Home, End; Mac ⌘Tab, ⌘Space, ⌃Space, ⌘Q, ⌘H, ⌥⌘H, ⌘M, ⌥⌘D, ⌃⌘F, ⌃⌘Q, ⇧⌘3–6, ⌥⌘Esc, ⌘C/V/X/A/Z, ⇧⌘Z,
  ⌘/⌥ arrows and Backspace, ⌃ arrows and the Emacs keys (⌃A/E/B/F/N/P/K/D/H/Y/T/O).
- **AltGr** combinations (they type characters) and keys without a name (media keys, Insert) are `unsupported`.
- A custom key always reaches its command first, even on a page that handles the key itself (custom keys are not
  "page first", unlike a few defaults such as Ctrl+F on pages with their own search).

## Storage and sync

Per profile, one pref per platform (keys differ between Windows and Mac): `shortcuts.win`, `shortcuts.mac`. Format:
one line per changed command, `id=Key Key` (space-separated key strings, `id=` alone = no shortcut), sorted; at most
400 commands, 4 keys each, 32 KB. Unknown ids and keys that no longer parse are ignored (the command keeps its
defaults). Both prefs are in the synced-settings allow-list (`settings_sync.cc`): a change on one PC reaches the
others of the same platform (the Mac pref travels too, untouched by Windows).

Every pref change rebuilds the registries of the profile's windows (`VeyraWindow::OnShortcutsChanged`); the sidebar
and the settings page see `settings.changed {key: "shortcuts.win" | "shortcuts.mac"}` (docs/bridge/settings.md) and
ask again. Conflicts inside a synced list (two commands with one key) keep the first command in registry order.

## For native UI: commands::ShortcutFor (app/services/commands/shortcut_table.h)

The macOS menu bar (and any native UI) reads the keys in effect without a window:

```cpp
std::string text = commands::ShortcutFor("tab.new");            // "⌘T", "" when none
std::vector<commands::Chord> keys = commands::ShortcutsFor("tab.new");  // primary first
int id = commands::AddShortcutsObserver([] { RebuildMenuKeyEquivalents(); });
commands::RemoveShortcutsObserver(id);
if (commands::ShortcutRecordingActive()) { /* a key equivalent must not act: the recorder holds the keys */ }
```

The table is the focused window's profile's: a window publishes its registry when it becomes active and whenever its
profile's shortcuts change (the first window publishes it at once, before any window has the focus); observers run only
when the table really changed. UI thread only.

The menu bar does both (app/features/menubar/menu_bar_mac.mm): take its key equivalents from the table (a menu item that keeps a fixed ⌘T catches ⌘T
before the window, so a user who gave ⌘T to another command would still get a new tab), and let key equivalents pass
while `ShortcutRecordingActive()` (else Settings > Keyboard shortcuts cannot record ⌘T, ⌘C and the other keys the menu
holds), in a few lines:

```cpp
std::optional<commands::Chord> MenuShortcutFor(std::string_view id) {
  const std::vector<commands::Chord> keys = commands::ShortcutsFor(id);
  return keys.empty() ? std::nullopt : std::optional<commands::Chord>(keys.front());
}
// Once, when the menu is built: commands::AddShortcutsObserver([] { RefreshKeyEquivalents(); });
// In the menu's key-equivalent path: if (commands::ShortcutRecordingActive()) return NO;
```

## Test hooks (`VEYRA_TEST_HOOKS` builds, `--veyra-commands-test`)

| Command | Args | Reply |
|---|---|---|
| `commands.testState` | `{}` | `{clipboard: string, recording: boolean, published: [{id, text}]}`: the last text the copy commands wrote (the real clipboard is left alone), whether a recording is pending, `ShortcutFor` of `tab.new`, `tab.duplicate`, `tab.close`, `page.find`; `clashes: string[]`: default keys two commands claim ("<key> <kept> <ignored>"; must be empty) |
| `commands.testKey` | `{key: spec, target?: "ui" \| "tab"}` | `{ok: true}`: sends the key (down and up) to the sidebar or the active tab, so `OnPreKeyEvent` sees it like a real key press: Windows through `CefBrowserHost::SendKeyEvent`, macOS as key events posted to Veyra's own event queue (`app/platform/page_test.h`; the browser gets the focus first) |

Tests: `tests/unit/commands_custom_test.cc`, `ui/tests/commands.test.mjs`, `tests/commands/commands_e2e.ps1`
(Windows), `tests/commands/commands_e2e_mac.sh` (Mac).
