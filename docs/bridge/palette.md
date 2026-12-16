# palette bridge (command palette, commands)

The command palette (KEY-003, KEY-004, KEY-007, TAB-009) is `veyra://palette/`, shown only in its own frameless
overlay window (`app/core/palette_window.h`) above the browser window that opened it. It is handled by the core,
not by a feature: every command acts in, or reads from, **the window that opened the palette** (its profile, its
private-ness). Architecture: `docs/ARCHITECTURE.md` ("Commands, shortcuts and the command palette").

Opening: Ctrl/Cmd+Shift+P (all), Ctrl/Cmd+Shift+A (tab search, starts with `@`), the main menu, or the sidebar
command `palette.open`. The page URL carries what the first paint needs in its fragment:
`veyra://palette/#mode=all|tabs|keys&theme=system|light|dark&finish=<finish>&fx=<param>:<0..100>,...&private=0|1&mac=0|1`
(validated by the page; unknown values fall back to the defaults). `finish` is one of `matte`, `glossy`, `frosted`,
`satin`, `paper`, `aurora` and `fx` its parameters (THM-013, [settings.md](settings.md)).

## Commands the palette page may call

| Command | Args | Reply | Notes |
|---|---|---|---|
| `palette.list` | `{}` | `{platform: "win" \| "mac", private: boolean, commands: Command[], recent: string[], tabs: Tab[]}` | Everything in the registry (window + feature commands), the profile's recent command ids (most recent first, only ids that still exist), and the open tabs of every window of the opener's profile **with the same private-ness** |
| `palette.run` | `{id: string}` (a registered command id) | `{ok: true}` | Records `id` as the most recent command (not in private windows), closes the palette, then runs the command in the opener window. `404` for an unknown id |
| `palette.activateTab` | `{tabId: integer}` | `{ok: true}` | The tab must belong to a window of the opener's profile with the same private-ness (`404` otherwise). Closes the palette, activates the tab and focuses its window |
| `palette.openUrl` | `{url: string ≤ 8192, where?: "tab" \| "current"}` | `{ok: true}` | Bookmark/history rows. Only `http://`, `https://` and `file://` URLs (`400` otherwise: no `veyra://`, `javascript:`, `data:`, `chrome://`). `tab` (default) opens a foreground tab in the opener, `current` loads it in the opener's active tab (Shift+Enter) |
| `palette.openSettings` | `{section: string}` (`[a-z0-9-]{0,40}`) | `{ok: true}` | Opens `veyra://settings/#<section>` (UI-022 deep link) in a new tab of the opener; `""` opens the settings page |
| `palette.resize` | `{height: integer}` | `{ok: true}` | The window follows the page's height, clamped to 56..520 px (DIP) |
| `palette.close` | `{}` | `{ok: true}` | Closes the palette |

Intent search (UI-023, page side only, no command): plain phrases ("make text bigger", "dark mode", "أين التنزيلات")
rank the registry's commands and every Settings row through `ui/src/lib/intent/` (a curated synonym index with
stemming and fuzzy matching, built from `palette.list` and `ui/src/pages/settings/sections.ts`); strong matches come
first. Settings rows open with `palette.openSettings`. On-device: no network, no AI.
| `settings.getTheme` | | | as in `docs/bridge/settings.md` (every internal page) |
| `bookmarks.search` | | | read only, as in `docs/bridge/bookmarks.md` (`*` prefix and plain queries) |
| `history.search` | | | read only, as in `docs/bridge/history.md` (`#` prefix and plain queries; private windows see the profile's history, like Chrome's incognito omnibox) |
| `session.recentlyClosed`, `session.reopen` | | | as in `docs/bridge/session.md` (`@` mode); empty / `403` for private windows |
| `profiles.list`, `profiles.open`, `profiles.create` | | | as in `docs/bridge/profiles.md` ("Switch to profile", "New profile") |
| `synctabs.devices`, `synctabs.send` | | | as in `docs/bridge/synctabs.md` ("Send tab to <device>" rows, SYNC-012; `synctabs.send {deviceId}` sends the opener's active tab; private windows: 403, no rows) |

Nothing else: every other command answers `403` (feature command not allowed for host `palette`) or `404`. The page
has no event subscription (`events.subscribe` is refused: it is short-lived and reloads its data when opened).
After a command that does not close the palette by itself (`session.reopen`, `profiles.open`, `profiles.create`)
the page calls `palette.close`.

Types:

- `Command = {id: string, title: string, category: string, keywords: string, keys: string[], specs: string[], palette:
  boolean}`: `keys` are the command's shortcuts formatted for the platform (`"Ctrl+Shift+T"`, `"⇧⌘T"`), first =
  primary, the user's own once changed (KEY-002, [commands.md](commands.md)); `specs` the same as key strings
  (`"Ctrl+Shift+T"`, `"Shift+Cmd+T"`): the palette's own close and tab-search keys follow `palette.open` and `tab.search`;
  `palette: false` commands (Go to tab 1–8, Exit full screen) are only listed in the shortcut list.
- `Tab = {id: number, windowId: number, title: string, url: string, active: boolean, here: boolean}`: `active` =
  active tab of its window, `here` = in the window that opened the palette.

## Core commands for the sidebar (ui/BRIDGE.md)

| Command | Args | Reply | Notes |
|---|---|---|---|
| `commands.run` | `{id: string, record?: boolean}` | `{ok: true, ran: boolean}` | Runs a registered command in this window (main menu, the address bar's Actions, future toolbar/context menus). `ran: false` when it could not act (e.g. Find on a tab without a find bar). `record: true` makes it a recent command. `404` for an unknown id. `commands.list` and `commands.openSettings`: [commands.md](commands.md) |
| `palette.open` | `{mode?: "all" \| "tabs" \| "keys"}` | `{ok: true}` | Opens the palette over this window (a second call with the same mode closes it). `400` for another mode |

## Trust boundary (ARC-005, SEC-006)

- The palette browser is an Alloy BrowserView of the global context that only ever shows `veyra://palette/`: other
  navigations, subframes and popups are refused (`PaletteWindow::OnBeforeBrowse` / `OnBeforePopup`).
- Tabs never load `veyra://palette/`, not even from Veyra itself (`IsOverlayOnlyPage`, `VeyraWindow::OnBeforeBrowse`),
  and a tab's bridge calls never get the `palette` host (`VeyraWindow::OnQuery`). Web content cannot navigate to
  any `veyra://` page anyway. `--veyra-palette-test` checks that a tab cannot show it.
- Every argument is validated in C++ (types, lengths, URL schemes, section names, tab ownership).

## Command ids

Window commands (`app/core/veyra_window_commands.cc`): `tab.new`, `window.new`, `window.newPrivate`, `tab.close`,
`window.close`, `window.minimize`, `window.maximize` (caption buttons), `tab.next`, `tab.previous`, `tab.select1`..`tab.select8`, `tab.selectLast`, `tab.search`,
`location.focus`, `palette.open`, `palette.shortcuts`, `sidebar.toggle` (hides the sidebar), `tabPanel.toggle` (Ctrl/Cmd+Shift+,: icon rail),
`tabPanel.toggleExpandOnHover`, `tabPanel.resetWidth`, `nav.back`, `nav.forward`, `page.reload`,
`page.hardReload`, `page.find`, `page.findNext`, `page.findPrevious` (Cmd+G / Cmd+Shift+G on macOS; no keys on Windows), `page.print`, `page.zoomIn`, `page.zoomOut`, `page.zoomReset`, `devtools.toggle`,
`page.toggleDialogs` (UI-032: block / allow the active page's JavaScript dialogs while the tab stays on its site),
`window.fullscreen`, `window.exitFullscreen`, `extensions.manage`, `app.quit`.
Feature commands: `bookmarks.add`, `bookmarks.manager`, `history.open`, `downloads.open`, `session.reopenClosed`,
`settings.open`, `settings.themeLight`, `settings.themeDark`, `settings.themeSystem`, `settings.finishMatte`,
`settings.finishGlossy`, `settings.finishFrosted`, `settings.finishSatin`, `settings.finishPaper`,
`settings.finishAurora`.
The palette shows the default shortcuts of each (KEY-001 table in requirements 22.4); Ctrl+Shift+B (bookmarks
bar), AI, translate, reader mode and task manager have no command yet.
