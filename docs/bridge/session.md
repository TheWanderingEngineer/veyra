# session bridge

Session saving/restore, crash recovery, recently closed tabs and windows, and the startup setting
(SES-001..003, STR-001, STR-002), pinned tabs (PIN-002), tab groups (GRP-001) and lazy restore (MEM-006). Code:
`app/features/session/`.

| Command | Args | Reply | Callers |
|---|---|---|---|
| `session.lastSession` | `{}` | `LastSession` | sidebar, `veyra://newtab` |
| `session.restoreLast` | `{}` | `{ok: true}` | sidebar, `veyra://newtab` |
| `session.recentlyClosed` | `{limit?: integer 1..25}` (default 25) | `{items: ClosedEntry[]}` (newest first) | sidebar, `veyra://newtab` |
| `session.reopen` | `{id: integer ≥ 1}` (a `ClosedEntry.id`) | `{ok: true}` | sidebar, `veyra://newtab` |
| `session.removeClosed` | `{id: integer ≥ 1}` (a `ClosedEntry.id`) | `{ok: true}` | sidebar, `veyra://newtab` |
| `session.undoRemoveClosed` | `{id: integer ≥ 1}` (the id just removed) | `{ok: true}` | sidebar, `veyra://newtab` |
| `session.getStartup` | `{}` | `{mode: StartupMode, pages: string[]}` | sidebar, `veyra://settings` |
| `session.setStartup` | `{mode: StartupMode, pages?: string[] (≤ 20)}` | `{ok: true}` (after the write) | sidebar, `veyra://settings` |

| Event | Data | When |
|---|---|---|
| `session.changed` | `{}` | the recently-closed list changed (tab/window closed, reopened), or `lastSession.available` changed (after `restoreLast`) |

Private windows (INC-001): their tabs are never saved and never listed as recently closed. Called from a private
window (`BridgeRequest::is_private`), `lastSession` answers `available: false`, `recentlyClosed` an empty list, and
`restoreLast` / `reopen` fail with 403; Ctrl+Shift+T does nothing there.

Types:

- `LastSession = {available: boolean, windows: number, tabs: number, savedAt: number (ms since epoch), crashed: boolean}`
  - The previous session, read at startup before this run starts writing its own. `available` is false when
    there is none, after it was restored once in this run (`restoreLast`, or `restore` startup mode), or when
    the storage is unavailable; then `windows`, `tabs` and `savedAt` are 0.
  - Sessions with nothing worth restoring (only new tab pages / `about:blank`) are not saved, so after such a
    run this is the most recent earlier session that had real tabs (at most the last 3 are kept).
  - `crashed`: the previous run did not exit cleanly (crash, kill, power loss). Independent of `available`.
    The new tab page should show the restore offer prominently when `crashed && available`.
- `ClosedEntry = {id: number, kind: "tab" | "window", url: string, title: string, tabs: number, closedAt: number (ms since epoch)}`
  - For a window, `url`/`title` are those of its active tab and `tabs` is its tab count; for a tab, `tabs` is 1.
  - `id` is valid for the current run only (entries kept from the previous run get new ids at startup).
  - New tab pages are never listed; a window is listed only if it had at least one other page.
- `StartupMode = "newtab" | "restore" | "pages"`
  - `restore` (the default after 0.2.9, SES-001; 0.2.9 and earlier defaulted to `newtab`): reopen the previous run's windows automatically (also after a
    crash, SES-003). If the previous run left nothing worth restoring, behaves like `newtab`. A profile that never
    chose a mode (no `startup_mode` key) gets `restore`; a stored choice is kept.
  - `newtab` (STR-001): one window with the new tab page, which offers "Restore previous session".
  - `pages`: open `pages` in one window. With an empty list, behaves like `newtab`.
- Startup page URL: `http://` or `https://` URL, or an internal tab page (`veyra://newtab/`, `veyra://history/`,
  ...), 1..2048 characters, no spaces or control characters. The sidebar URL `veyra://ui/` is rejected.

Behavior:

- `restoreLast` opens each window of the previous session as a new window (tabs in order, same active tab).
  If the calling tab (`veyra://newtab`) is the only tab of its window, that tab is closed afterwards so no empty
  window is left. Works once per run; then `available` becomes false and `session.changed` is sent.
- `reopen` opens a closed tab as a new foreground tab in the most recently active window, or a closed window as
  a new window, and removes it from the list. Ctrl+Shift+T does the same for the newest entry.
- `removeClosed` (NTP-004, the X on a new tab page entry) removes a tab or window from the list without reopening
  it; the list is saved without it (debounced like every change), so it does not come back after a restart, and
  `session.changed` updates every page showing it. The last 8 removed entries are kept in memory (never saved):
  `undoRemoveClosed` puts one back where it was by closing time, with the same id (the toast's Undo); once only,
  and not if it would now fall off the end of a full list (404).
- `setStartup` without `pages` keeps the stored page list (switching modes does not lose it).
- Saved per window (schema v3, WIN-004): its normal bounds in screen DIP and whether it was maximized or full screen
  (`Feature::OnWindowPlacementChanged`). Restored windows and reopened closed windows open there; bounds off every
  current monitor are moved onto one; sessions saved before v3 (no placement) open like new windows (cascade).
- Saved per tab (schema v2): URL, title, pinned state (PIN-002), group, and the favicon as a small PNG data URL (for
  the placeholder); since schema v5 also the name the user gave the tab (TAB-014, `tabs.rename` in `ui/BRIDGE.md`;
  empty: not renamed; sessions saved before v5 have none); since schema v7 whether it is a ghost tab (TAB-017), its
  own duration in minutes (0: the setting's) and when it was last used (wall clock ms). Ghost tabs are saved for
  "continue where you left off" only: they never enter recently closed (a closed ghost is gone; a closed window keeps
  only its normal tabs), and a restored ghost past its time is dropped before it loads. Restored tabs, reopened closed tabs and windows, and the
  pinned tabs reopened at startup keep their names; a `ClosedEntry.title` is the name of a renamed tab; per window: its groups with name, color (a palette id or a custom "#rrggbb") and collapsed state
  (GRP-001; a color the build does not know is restored as the default). The window code reports
  order, pinned state, groups and favicons through `Feature::OnTabStripChanged`; a tab moved to another window keeps
  its entry (it is not closed and reopened).
- Since schema v8: per tab whether it was muted (restored muted), per window whether its tab panel (sidebar) was
  hidden and whether it was in the system full screen (the macOS green button / Ctrl+Cmd+F) rather than only
  Veyra's own (F11). A page's full screen (a video) is never saved as the window's.
- When it is saved: 1 s after a change, at least every 5 s while changes keep coming (so a crash loses a few seconds
  at most), and synchronously on every way out: the last window closed, Quit (Cmd+Q / the menu), an update restart,
  and the end of the OS session (Windows WM_ENDSESSION on a hidden `VeyraSessionEndWatcher` window, macOS
  `NSWorkspaceWillPowerOffNotification`; `Feature::OnSessionEnding`), which also marks the run as a clean exit.
- Not restored: a tab's back/forward history (CEF has no API to set a browser's navigation entries; a restored tab
  starts with one entry, KNOWN_GAPS).
- Restored windows (`restore` mode, `restoreLast`, reopened closed windows) create only the active tab's browser;
  the other tabs are placeholders (saved title and favicon, `state.tabs[].sleeping`) that load when first activated
  (MEM-006).
- Pinned tabs come back at every start (PIN-002): in `newtab` and `pages` mode the previous run's pinned tabs (of
  every window, in order) open first in the startup window, before the new tab page / startup pages, which is
  active. Then `lastSession` and `restoreLast` leave those pinned tabs out (they are open already); a previous
  session with nothing else is not offered.
- Which session is restored (SES-012, schema v10): the newest snapshot, as long as no later run wrote one of its own
  (`runs.wrote`, set by a run's first save). A run that crashed, was killed or quit before its first save (1 s after
  the first change) therefore never replaces the last good session: the start after it restores from that one. Only
  a run that saved (that is, showed its tabs and lived a second) becomes the new restore source.
- Crash loop (SES-007: three startup crashes in a row, a kill counting as one): the session still comes back, asleep.
  Every window opens with its tabs as placeholders (none loads by itself) and a new tab page in front; the notice
  `session.crashLoop` says "Veyra closed unexpectedly 3 times in a row while opening <page>. Your tabs are back,
  asleep: each one loads when you open it." with **Load it anyway**, which brings the tabs that were in front each
  time to the front (they load). <page> is the tab's custom name, else its host (`www.` dropped), else its title.
  In `newtab` / `pages` mode only the pinned tabs come back (as always) and startup pages are skipped.
- Recently closed tabs keep their pinned state and group: `reopen` / Ctrl+Shift+T reopens a pinned tab pinned, and
  a grouped tab into a group of the same name and color in the target window (a new one if there is none).

Errors: 400 bad arguments (wrong type, out of range, invalid URL), 403 not allowed for this page,
404 unknown command or unknown `reopen` / `removeClosed` id or nothing to undo, 409 `restoreLast` with nothing to restore, 500 storage error.
