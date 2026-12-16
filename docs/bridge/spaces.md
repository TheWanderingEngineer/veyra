# spaces bridge

Spaces (WS-002) and tab tidying (TAB-013). Window side: `app/core/veyra_window_spaces.cc` (one block in
`veyra_window.h`); CEF-free cores `app/features/spaces/core/space_list.*` (the list) and `tab_tidy.*` (sorting, the
cleanup rules); the feature `app/features/spaces/spaces_feature.cc` registers the prefs; sync adapter
`app/features/sync/collections/core/spaces_sync.*` (collection `spaces_<sync id>`, SYNC_PROTOCOL 13 / 13.1 "Spaces").
Sidebar: `ui/src/components/spaces/` (lazy chunks started from `PanelChrome.svelte`).

## The model

A **space** is a set of tabs (with its own pinned tabs and groups) inside a window: `{id, name, icon, color, order}`.
The profile's list is the pref `spaces.list` (`""`: the implicit single space `default`, named "Home"; at most 24;
names ≤ 40 characters; icon one emoji or letter; colour a tab-group colour id or `#rrggbb`). Every window of the
profile shows the same list and shows one space at a time; another window may show another space.

- The shown space's tabs are the window's tab strip; every other space's tabs wait in their own strip models
  ("parked") and are hidden (they sleep like any background tab, MEM-001). With one space nothing is ever parked and
  the window behaves exactly as before spaces: existing users see no change until they add a second space.
- A new tab opens in the shown space. A tab of another space that is activated (palette tab search, a reopened tab,
  undo) brings its space forward first. Switching shows the space's last active tab (a new tab page in an empty
  space).
- Moving tabs to a space: whole groups move with their name, colour and mirroring; a tab from part of a group leaves
  the group; pinned tabs stay pinned. Moving is not an undo step.
- Deleting a space moves its tabs to another space (default: the one before it) or closes them (recently closed
  keeps them). Other windows of the profile move their tabs of a deleted space to the first space, whatever deleted it
  (another window, another device).
- Session (schema v12): each tab's space and last-used time; recently closed tabs remember their space (reopened
  there when it still exists). A v11 profile restores with every tab in the first space.
- Private windows have one space and no spaces UI: every `spaces.*` command answers 403.

**Keys and commands** (command registry, palette): `space.next` "Next space" (Ctrl+Alt+Right, ⌃⌥→ on macOS),
`space.previous` (Ctrl+Alt+Left, ⌃⌥←), `space.new` "New space"; `tab.sortBySite`, `tab.sortByTitle`,
`tab.sortByLastUsed`, `tab.cleanUp` "Clean up tabs" (sends `spaces.cleanup` to the sidebar).

**Sidebar** (only while there are two spaces or more): the switcher under the tab list (one round button per space:
its emoji or first letter, the shown one filled and dotted; click switches; right click / Shift+F10 / the menu key
opens the editor: name, emoji, colour, move earlier / later, "Delete space…" asking where its tabs go; Left / Right /
Home / End move between buttons, one tab stop; "+" adds a space), a faint tint of the shown space's colour rising from
the bottom of the panel (THM-008, `--group-*` tokens), a two-finger sideways swipe over the panel (one step per
gesture; the list follows the fingers and slides in from the new space's side; vertical scrolling never switches;
right-to-left layouts swap the direction). With two spaces or more the tab menu has "Move to space ▸" (the other spaces, "New space") for a
tab, a selection and a group; a tab or group dragged onto a space button moves there.

## Commands

| Command | Args | Reply | Notes |
|---|---|---|---|
| `spaces.list` | `{}` | `State` | also sends `spaces.state` |
| `spaces.switch` | `{id}` | `{ok: true}`; 404 | |
| `spaces.step` | `{delta: -1 \| 1}` | `{ok: true, switched: bool}`; 400 | wraps around (swipe, keys) |
| `spaces.create` | `{name?, icon?, color?, switch?: bool, ids?: int[]}` | `{ok: true, id}`; 409 too many | `ids`: tabs to move there; colour default: the first one no space uses |
| `spaces.update` | `{id, name?, icon?, color?}` | `{ok: true}`; 404 | sanitized like the list |
| `spaces.reorder` | `{id, index}` | `{ok: true}`; 404 | |
| `spaces.delete` | `{id, moveTo?: id, close?: bool}` | `{ok: true}`; 404; 409 the last space | |
| `spaces.moveTabs` | `{space, ids?: int[] ≤ 500, group?: int}` | `{ok: true, moved: bool}`; 400; 404 unknown space or tab | any space's tabs |
| `spaces.sortTabs` | `{by: "site" \| "title" \| "lastUsed"}` | `{ok: true, changed: bool}`; 400 | the shown space; pinned tabs first and in place, groups stay together (sorted inside), then loose tabs; "lastUsed": the active tab first, then most recent; one undo step (TAB-016) |
| `spaces.cleanupList` | `{days?: 1..365}` (default 7) | `{ok, days, tabs: CleanupTab[]}` | the shown space |
| `spaces.cleanupClose` | `{ids: int[] 1..500}` | `{ok: true, count}`; 400; 404 | the shown space's tabs; one undo step; recently closed lists them |

`State` = `{active: id, spaces: [{id, name, icon, color, tabs: int}]}` (the same object as the event).
`CleanupTab` = `{id, title, url, favicon, stale: bool, duplicate: bool, idleDays: int}`: tabs not used for `days`
(`stale`) and duplicate copies (`duplicate`: same page as another tab of the space, compared like TAB-012; the copy kept
is a protected one, else the most recently used). Never offered: the active tab, pinned tabs, tabs playing sound,
never-sleep tabs (MEM-009), tabs of mirrored groups, ghost tabs (they close by themselves), new tab pages. A tab whose
last use is unknown (restored from a v11 session) is never stale.

Test-only (`VEYRA_TEST_HOOKS`): `spaces.testState` (each space's tab ids, the visible tabs, the order with spaces and
last-used times, the auto-close counter, timer and notice), `spaces.testAge {id, days}`, `spaces.testAutoClose`.

## Events

| Event | Data | When |
|---|---|---|
| `spaces.state` | `State` | the list, the shown space or a space's tab count changed (sent only when it changed) |
| `spaces.cleanup` | `{open: true}` | the `tab.cleanUp` command: the sidebar opens the "Clean up tabs" sheet |

## Settings

| Key | Values | Default |
|---|---|---|
| `tabs.autoClose` | `off`, `1d`, `3d`, `7d`, `14d`, `30d` | `off`. "Close tabs not used for": one check per window at most once an hour (a delayed task; none while off), every space; the same rules as the cleanup sheet but duplicates are not closed for being duplicates; closed tabs go to recently closed and a calm notice says how many. Settings → Tabs → "Unused tabs" |
| `spaces.list` | (not editable in Settings) | `""` |

## Sync

The type `spaces` (Settings → Sync, on by default) syncs the list only: name, icon, colour and order, one record per
space (`default` shared by every device). Which tab is in which space and the shown space stay on each device. A
profile that never added or edited a space uploads nothing. A space deleted on another device: its tabs on this
device move to the first space. Pinned-tab sync (SYNC-050) keeps one list per window across its spaces: a pinned tab
that arrives from another device opens in the shown space.
