# profiles bridge

Multiple profiles (PRF-001..003, PRF-007). The profile list is **process-wide** (one list for every window), so
these commands are handled by the core (`app/core/profile_hub.{h,cc}`, called from `VeyraWindow::OnQuery` and
from the startup picker window), not by a per-profile feature. Storage: `app/services/profiles/` (CEF-free,
`<root>/Veyra/profiles.db`). Decision record: `docs/adr/0011-profiles.md`.

| Command | Args | Reply | Callers |
|---|---|---|---|
| `profiles.list` | `{}` | `{profiles: Profile[], currentId: number, pickerAtStartup: boolean}` | sidebar, `veyra://settings`, `veyra://profiles` |
| `profiles.create` | `{name?: string, color?: ColorId, avatar?: string, open?: boolean}` | `{profile: Profile}` | sidebar, `veyra://settings`, `veyra://profiles` |
| `profiles.update` | `{id: number, name?: string, color?: ColorId, avatar?: string}` (at least one field) | `{profile: Profile}` | sidebar, `veyra://settings` |
| `profiles.delete` | `{id: number}` | `{ok: true}` | sidebar, `veyra://settings` |
| `profiles.open` | `{id: number}` | `{ok: true}` | sidebar, `veyra://settings`, `veyra://profiles` |
| `profiles.reorder` | `{ids: number[]}` (every profile id exactly once) | `{ok: true}` | sidebar, `veyra://settings` |
| `profiles.setPickerAtStartup` | `{enabled: boolean}` | `{ok: true}` | sidebar, `veyra://settings`, `veyra://profiles` |
| `profiles.getKeepRunning` | `{}` | `{supported: boolean, enabled: boolean}` | sidebar, `veyra://settings` |
| `profiles.setKeepRunning` | `{enabled: boolean}` | `{ok: true}`; 409 `only on macOS` where `supported` is false | sidebar, `veyra://settings` |

`profiles.getKeepRunning` / `setKeepRunning`: the process-wide macOS option "Keep Veyra running when its last window
closes" (Settings › On startup, shown only where `supported` is true, i.e. macOS). Stored in `profiles.db` (meta
`keep_running_without_windows`), off by default. Off (and always on Windows): closing the last tab of the last
window, or the last window, quits Veyra. On: the app stays in the Dock without a window (profiles unloaded, session
saved; the closed window stays in the session like at a quit); a click on the Dock icon or File › New Window opens a
new window, and Quit (Cmd+Q, Dock › Quit) quits (`VeyraWindow::QuitIfIdle`).

| Event | Data | When |
|---|---|---|
| `profiles.changed` | `{}` | after any change of the list (create, rename, recolor, avatar, reorder, delete, picker toggle) and when a profile's first window opens or its last window closes (`open` changed). Sent to every window of every profile and to subscribed internal pages. |

Types:

- `Profile = {id: number, name: string, color: ColorId, avatar: string, isDefault: boolean, open: boolean,
  createdAt: number (ms), lastUsed: number (ms)}`, in display order. `avatar` is `""` (show the initials of
  `name`) or one emoji. `open`: the profile has at least one window. The Default profile has `id` 1 and is
  always first in a new list; it can be renamed, recolored and reordered but never deleted.
- `ColorId = "indigo" | "blue" | "teal" | "green" | "amber" | "orange" | "red" | "pink" | "slate"` (preset palette;
  the UI maps ids to its own light/dark values).
- `currentId`: the calling window's profile (0 in the startup picker window, which belongs to no profile).

## Validation (browser process, ARC-005)

- `name`: string, trimmed, 1..40 characters (UTF-8, at most 120 bytes), no control characters; must be unique
  (case-insensitive) or the command fails with 409 `a profile with this name exists`. `create` without `name`
  picks "Profile N".
- `color`: one of the ids above, else 400. `create` without `color` picks the next unused palette color.
- `avatar`: `""` or a single emoji: valid UTF-8, at most 32 bytes and 8 code points, no ASCII letters or digits
  except inside a keycap sequence, no whitespace or control characters; else 400.
- `id`: a positive integer naming an existing profile, else 404. `delete` of the Default profile: 409.
- `reorder`: a list containing every existing id exactly once, else 400.

## Behavior

- **open**: focuses the most recently active window of that profile; if it has none, loads the profile (its own
  request context and features) and lets its session feature restore its windows (startup mode of that profile),
  else opens one window with a new tab page.
- **create** with `open: true` opens a window of the new profile right away.
- **delete** (PRF-007): closes every window of the profile (normal and private windows opened from it), shuts down
  its features, releases its request context, then removes its directory. If Chromium still holds files, the
  directory is marked and removed at the next startup. If no other window would remain, a Default window opens
  first so the app keeps running.
- **pickerAtStartup** (default off): when on and more than one profile exists, Veyra starts with the profile
  picker (`veyra://profiles`, a small window of its own) instead of restoring profiles, unless the command line
  names a profile or start pages. In the picker window, a successful `profiles.open` closes the picker; closing
  it without a choice quits the app.
- **Private windows** opened from a profile keep using the shared off-the-record context of the Default profile
  for storage, but belong to the opening profile for features (bookmarks, settings, search engine); the sidebar
  state reports that profile.

## Sidebar state

The sidebar's `state` snapshot (ui/BRIDGE.md) carries the window's profile:
`profile: {id: number, name: string, color: ColorId, avatar: string}` and `profileCount: number`. The window
title ends in " - <profile name>" when more than one profile exists.
