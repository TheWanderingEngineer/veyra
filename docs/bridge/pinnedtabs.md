# pinsync bridge (pinned tabs sync)

Pinned tabs on every device (SYNC-050, client 0.2.10) on top of Veyra Sync (`docs/SYNC_PROTOCOL.md` 13 and 13.1 "Pinned tabs",
`docs/bridge/sync.md`). The pinned tabs of a profile's normal windows are the same on every device of the account
that syncs this profile (same profile mapping as bookmarks): pinning a tab, unpinning it, closing it, reordering the
pinned tabs and navigating a pinned tab on one device does the same on the others. On by default; Settings → Sync →
"Pinned tabs" turns it off for the profile (the type `pinnedtabs` in `sync.setProfileSync`).

Feature: `app/features/pinsync/pinsync_feature.cc` (one per profile; its own SQLite file
`<profile>/Veyra/pinned_tabs.db` holds the model's base state). Model and rules (CEF-free): the mirrored-groups model
of SYNC-018 (`app/features/sync/collections/core/shared_groups_sync.h`) with `MirrorModelOptions::pinned`, plus
`pinned_tabs_sync.h` (the one fixed group, ids, adapter). Window side: `VeyraWindow::OpenPinnedMirrorTab` /
`MovePinnedMirrorTab` (`app/core/veyra_window_mirror.cc`) through the FeatureHost's `OpenPinnedTab`, `MovePinnedTab`,
`SetTabPinned`. Records: per-profile collection `pinnedtabs_<sync id>`, `PlainRecord` field 18 (the same
`MirroredGroupItem` records as the mirrored groups, in a collection of their own).

There is no UI of its own: pinned tabs look and work as before. **Private windows get 403**; their tabs, and ghost
tabs (TAB-017), never take part. Nothing about tabs (URLs, titles) is logged.

| Command | Args | Reply | Notes |
|---|---|---|---|
| `pinsync.testState` | `{}` | `{local: Tab[], view: {id, url}[], others: string[], syncing: bool, strays: int}` | **test builds only** (`VEYRA_TEST_HOOKS`, `tests/sync/syncpin_cdp.mjs`): `local` = this profile's pinned tabs as the model sees them (`{id, mirrorId, url, title, sleeping, active}`, window then strip order), `view` = the merged account list, `others` = URLs of the unpinned tabs of the normal windows |

Notice: `pinsync.full` ("Up to 100 pinned tabs sync…") when a tab pinned beyond 100 synced pinned tabs is unpinned
again (it stays open here).

## Behaviour

- **Remote changes never take the focus.** A pinned tab from another device opens as a sleeping placeholder (MEM-006:
  no browser, no network, no history entry until the user selects it) among the pinned tabs of the most recently
  used normal window. A new URL for a sleeping tab only retargets it; an awake background tab is put to sleep with
  the new URL; **the tab the user is on is never navigated or closed** by a remote change: its new URL waits until
  the user leaves it, a remote close unpins it instead (it stays open).
- **Unpin elsewhere = unpin here** (the tab stays open as a normal tab); **close elsewhere = close here** (1.5 s after
  the close, only for a tab the user closed). A window that closes or the app quitting is not a close: the tab stays
  in the session and in the account.
- **Order.** The pinned tabs of all normal windows are one list (window order, then strip order). A move from another
  device moves the tab among the pinned tabs of its own window; with pinned tabs in several windows the order is only
  approximate (KNOWN_GAPS).
- **Session restore and first sync.** A synced pinned tab keeps its account id in the session (`TabInfo::mirror_id`
  "p" + 32 hex), so a restored pinned tab is the same tab, never a second one. On the first sync (new device, or the
  switch turned on again) pinned tabs that show the same page as a pinned tab of another device are matched to it
  (same URL without the fragment), whatever the time between: no duplicates. Pinned tabs of one device with the same
  page twice stay two tabs.
- **Sync off / signed out.** Nothing is written and nothing changes: the pinned tabs stay as they are. Turning it on
  again merges as on the first sync.
- **Debounce and startup.** As the mirrored groups: strip changes 250 ms, navigations 2 s after the last one; the
  model starts 2.5 s after the first strip change (session restore first).
- **Limits.** 100 synced pinned tabs per profile (each is one record); URLs up to 2 KiB, titles up to 256 bytes,
  favicons only as PNG data URLs up to 8 KiB.

## Pages that do not sync

Only **http(s)** pages sync. A pinned tab on any other page stays a local pinned tab and does not appear on the other
devices:

- `veyra://` pages, including the workspace pages `veyra://kanban/`, `veyra://canvas/`, `veyra://mindmap/`,
  `veyra://dashboard/`, `veyra://pomodoro/` (with or without `?id=…`): their content lives in the profile's own
  databases (the ids mean nothing on another device), and settings / history / new tab pages are per device anyway;
- `file://`, `view-source:`, `chrome://`, `about:` and `data:` pages.

A synced pinned tab that is navigated to such a page keeps its last web address on the other devices (KNOWN_GAPS).
A pinned tab that is still part of a mirrored group (SYNC-018) is left to that feature until it is out of the group.
