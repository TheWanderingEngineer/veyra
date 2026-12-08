# sharedgroups bridge

Mirrored tab groups (SYNC-018) on top of Veyra Sync (`docs/SYNC_PROTOCOL.md` 13 and 13.1, `docs/bridge/sync.md`).
A tab group marked **"Mirror on all devices"** is open on every device of the account that syncs this profile (same
profile mapping as bookmarks): opening a tab in it (or moving one into it), closing, reordering, navigating and
renaming / recoloring on one device does the same on the others. Every other tab stays local.

Feature: `app/features/sharedgroups/sharedgroups_feature.cc` (one per profile; its own SQLite file
`<profile>/Veyra/shared_groups.db` holds the model's base state). Model and rules (CEF-free):
`app/features/sync/collections/core/shared_groups_sync.h`. Window side: `app/core/veyra_window_mirror.cc` (through
the FeatureHost's mirror methods). Records: per-profile collection `sharedgroups_<sync id>`, `PlainRecord` field 18.

Callers: the sidebar (group header menu, tab menu). **Private windows get 403 for everything**: their tabs and groups
are never shown to the model and a mirrored group never opens in a private window. Nothing about tabs (URLs, titles)
is logged.

| Command | Args | Reply | Notes |
|---|---|---|---|
| `sharedgroups.status` | `{}` | `{available: true, syncing: bool, count: int, max: 10}` | `syncing`: the profile is signed in, linked and the "Mirrored tab groups" type is on (otherwise mirrored groups stay as they are here and show a paused mark); `count`: mirrored groups in the account |
| `sharedgroups.mirror` | `{id: group id}` | `{ok: true}`; 404 unknown group / 412 not syncing / 409 already 10 mirrored groups | marks a local group "Mirror on all devices" (a new group record and one record per web tab; tabs on internal pages join once they show a web page); a group that is already mirrored replies ok |
| `sharedgroups.stop` | `{id: group id, closeElsewhere: bool}` | `{ok: true}`; 404 not a mirrored group | "Stop mirroring": the group stays here as a normal group; on the other devices it stays as a normal group too (`closeElsewhere: false`, "Keep it on other devices") or is closed there (`true`). Writes tombstones for the group and its tabs (`keep_open` = !closeElsewhere) |
| `sharedgroups.testState` | `{}` | `{local, view, syncing, strays}` | **test builds only** (`VEYRA_TEST_HOOKS`, `tests/sync/sharedgroups_cdp.mjs`): this profile's mirrored groups as the model sees them and the merged account view |

| Event | Data | When |
|---|---|---|
| `sharedgroups.changed` | `{}` | sync state, mirrored-group count or a group was mirrored / stopped; the sidebar reloads `sharedgroups.status` |

Window state (`tabs` state pushed to the sidebar): a group carries `mirrored: true` when it is mirrored
(`ui/src/lib/types.ts` `TabGroup`). The group header shows a small "mirror" mark after the name (paused style when
not syncing); the group menu offers "Mirror on all devices" / "Stop mirroring…" (asks "Keep it on other devices" /
"Close it on other devices" / Cancel); the tab menu offers "Add to new mirrored group". "Ungroup" on a mirrored group
stops mirroring first and keeps it on the other devices; "Close group" of a mirrored group asks first and closes it on
all devices.

Notices: `sharedgroups.full` ("A mirrored group holds up to 100 tabs…") when tabs moved into a full group are taken
out of it.

## Behaviour

- **Remote changes never take the focus.** New tabs open as sleeping placeholders in the background (MEM-006: no
  browser, no network, no history entry until the user selects them). A new URL for a sleeping tab only retargets its
  placeholder; an awake background tab is put to sleep with the new URL; the **active tab of a window is never
  navigated or closed** by a remote change: its new URL waits until the user leaves it, and a remote close takes it out
  of the group instead (it stays open as a normal tab).
- **Debounce.** Strip changes are read 250 ms after the last one; navigations and title changes 2 s after the last one
  (a page that redirects or changes its title while loading writes once). Only the URL of the main frame is mirrored,
  not the back/forward history.
- **Closes are events.** Only a tab the user closed (or dragged out of the group) is closed elsewhere, 1.5 s later (a
  tab moved to another window is not closed). A window that closes or the app quitting is not a close: the group stays
  in the session and in the account; if no window has it, the next reconcile opens it again in the active window.
- **Startup.** The model starts reconciling 2.5 s after the first strip change (session restore first), so a restored
  window is not mistaken for closed tabs.
- **Limits.** 10 mirrored groups per profile and 100 tabs per group (every tab is one record and a new device
  downloads them all); URLs up to 2 KiB, titles up to 256 bytes, favicons only as PNG data URLs up to 8 KiB (others are
  fetched by the page when it loads). Tabs beyond 100 are taken out of the group (notice). Two devices that mirror the
  10th group at the same time: the newer one stops mirroring on its device (it stays a normal group there).
- **Same page on two devices at once.** The same URL opened in the same group on two devices within 10 s (both never
  navigated since) gives one tab; every device decides the same from the record stamps.
- **Not mirrored:** the collapsed state (local UI, and syncing it would move things under the user), custom tab names,
  pinned state (pinned tabs cannot be in a group), muted / zoom, the tab's history.
- **Pinned tabs** sync on their own (SYNC-050, `docs/bridge/pinnedtabs.md`) with the same model in another collection;
  their tabs carry a mirror id starting with `p`, which this feature never touches (a tab that is still in a mirrored
  group when it is pinned keeps the group's id until this feature cleared it).
- **Settings → Sync → "Mirrored tab groups"** (type `sharedgroups`, on by default for every profile; mirroring itself
  is opt-in per group). Off: mirrored groups stay as they are here, nothing goes out or comes in, the mark shows paused;
  changes made meanwhile go out when it is on again.
- **Signing out / another account:** mirrored groups become normal groups; nothing of the old account goes to a new one.
- **Recently closed** items (a closed mirrored tab or group) lose their mirror IDs: reopening one gives a normal tab or
  group.
- Tabs in mirrored groups are not listed again under "Tabs from other devices" (SYNC-011).
