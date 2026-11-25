# memory bridge

Sleeping tabs (MEM-001..MEM-004, PERF-044): the settings of the memory feature (`app/features/memory/`). The rules
are CEF-free in `app/core/tabs/tab_sleep.h` (unit tested); putting a tab to sleep is window code
(`app/core/veyra_window_memory.cc`). The manual commands are core tab-strip commands: `tabs.sleep` and
`tabs.sleepOthers` in `ui/BRIDGE.md` 3.1, `tab.sleep` / `tab.sleepOthers` in the command registry.

| Command | Args | Reply | Callers |
|---|---|---|---|
| `memory.getSettings` | `{}` | `Settings` | sidebar, `veyra://settings` |
| `memory.setSettings` | `{sleepAfter?: SleepAfter, sleepPinned?: boolean}` (at least one) | `Settings` | sidebar, `veyra://settings` |
| `memory.addSite` | `{site: string ≤ 2048 bytes}` | `Settings` | sidebar, `veyra://settings` |
| `memory.removeSite` | `{site: string ≤ 2048 bytes}` | `Settings` | sidebar, `veyra://settings` |

| Event | Data | When |
|---|---|---|
| `memory.changed` | `Settings` | after every change of one of its prefs, whoever made it (the bridge or C++). The settings feature also sends `settings.changed` for these keys. |

Types:

- `SleepAfter = "auto" | "off" | "5" | "15" | "30" | "60" | "120"`: minutes of inactivity before a background tab
  sleeps. `auto` (default) follows the installed RAM (MEM-001): ≤ 8 GB (up to 12 GB) → 15 min, 16 GB (up to
  28 GB) → 30 min, ≥ 32 GB → 60 min; unknown RAM → 15 min. `off` turns automatic sleeping off, including the
  reaction to memory pressure (the user's choice wins); the manual commands still work.
- `Settings = {sleepAfter: SleepAfter, autoMinutes: number, ramGb: number, sleepPinned: boolean,
  neverSleepSites: string[]}`. `autoMinutes` is what `auto` means on this machine, `ramGb` the installed RAM in
  whole GB (0 if unknown), `sleepPinned` (default `false`) lets pinned tabs sleep automatically, `neverSleepSites`
  the normalized hosts that never sleep automatically nor through "Sleep other tabs" (subdomains included).

Prefs (per profile, PRF-001): `memory.sleepAfter` (string), `memory.sleepPinned` (bool), `memory.neverSleepSites`
(string, one host per line; at most 200). They are not on the `settings.set` allow-list: change them through the
commands above.

Validation: `sleepAfter` must be one of the values (400 otherwise), `sleepPinned` a boolean. A site is accepted as
`example.com`, `Example.COM.`, `https://www.example.com/x` or `localhost:3000`; the host part is lowercased and
kept (`www.example.com` stays `www.example.com` and covers only itself and its subdomains). Invalid input fails
with 400 `not a valid site (e.g. example.com)`; adding to a full list fails with 409. Adding a listed site or
removing an unlisted one is a successful no-op.

## Behavior

- **When.** A background tab sleeps once it has been inactive (not the active tab of its window) for the timeout.
  One delayed task waits for the earliest due tab (re-planned on tab events and setting changes, coalesced to
  10 s steps): no polling (PERF-040).
- **Never automatically (MEM-002):** the active tab of any window; tabs that are already placeholders; pinned tabs
  (unless `sleepPinned`); never-sleep sites; pages other than http(s), file, data and `veyra://`; tabs whose page
  check finds audible media (playing, not muted, volume > 0; also in cross-site frames, from the tab audio watch
  of TAB-005) or picture-in-picture, a media element showing a live MediaStream (camera, microphone, screen
  capture or a call), an edited form field (text-like inputs and
  textareas whose non-empty value differs from the markup, changed checkboxes/radios/selects, chosen files;
  search boxes ignored), or a beforeunload listener on a page the user typed into since it loaded; tabs with
  DevTools open. A tab refused by its page check is not checked again for 5 minutes. A tab the tab audio watch
  already reports as playing is refused without a page check. The page check runs over the DevTools protocol, and
  CEF 158 cannot detach its client again: while one is attached Chromium ignores an unresponsive renderer, so a tab
  the check keeps awake (form, capture, picture-in-picture, beforeunload after typing) gets no hung-page notice
  (SES-006) until it closes or sleeps; slept tabs close their browser, and scroll restore uses no DevTools.
- **Memory pressure (MEM-003):** on each OS low-memory signal (Windows: the low-memory resource notification;
  macOS: the memory-pressure dispatch source, warn and critical; at most one signal per 30 s while it lasts) the
  least recently used eligible tabs that have been inactive for at least a minute go to sleep, timeout ignored:
  a third of the eligible tabs, at least 1, at most 4 per signal.
- **Sleeping** closes the tab's browser after the page check (no beforeunload prompt) and keeps the tab with its
  title, favicon and URL, dimmed in the sidebar (`tabs[].sleeping`). Activating it loads the URL in a new browser;
  http(s) pages scroll back to where they were (retried for a few seconds while the page grows, stopped by any
  user scroll, key or click). Back/forward history is not kept (CEF 158 cannot restore it, `docs/KNOWN_GAPS.md`).
- **Private windows** behave the same; sleeping writes nothing to disk (`tests/memory/memory_e2e.ps1` checks).

Errors: 400 bad arguments, 404 unknown command, 409 the list is full.
