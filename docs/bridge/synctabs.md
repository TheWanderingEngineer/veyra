# synctabs bridge

"Tabs from other devices" (SYNC-011) and "Send tab to device" (SYNC-012) on top of Veyra Sync
(`docs/SYNC_PROTOCOL.md` 13, `docs/bridge/sync.md`). Feature: `app/features/synctabs/synctabs_feature.cc` (one per
profile). Data: the per-profile `tabs_<sync id>` collection (`app/features/sync/collections/core/tabs_sync.h`) and the
account-wide `send_tab` collection (`send_tab_sync.h`). The account's device list (names, platforms, removed devices)
comes from the sync server (`sync.devices`) and is cached by the feature (refreshed on `sync.devicesChanged`, at sign-in
and when older than 10 minutes).

Callers: the sidebar (all commands), the command palette (`synctabs.devices`, `synctabs.send`), `veyra://settings`
(`synctabs.setSidebar`). **Private windows get
403 for everything** (sync data is not shown there and their tabs cannot be sent). Nothing about tabs (URLs, titles) or
devices is logged.

| Command | Args | Reply | Notes |
|---|---|---|---|
| `synctabs.list` | `{}` | `TabsList` | other devices' open tabs for this profile; `state` says why there are none |
| `synctabs.setSidebar` | `{show?: bool}` and / or `{deviceId: string (base64url, ≤ 64), folded: bool}` (at least one) | `{ok: true}`; 400 | the sidebar section: shown or not (pref `synctabs.sidebar`), a device folded or unfolded there (pref `synctabs.sidebarFolded`); every window of the profile follows through `synctabs.changed` |
| `synctabs.open` | `{urls: string[1..100], background?: bool, newWindow?: bool}` | `{ok: true}`; 400 non-http(s) URL | opens in the calling window (first in front unless `background`; the rest in the background), or one new window |
| `synctabs.devices` | `{}` | `{signedIn: bool, devices: SendTarget[], offline?: bool}` | the account's other devices (not revoked, not an old copy of another device), most recently seen first; fetched from the server when the cache is older than 10 minutes |
| `synctabs.send` | `{deviceId ≤ 64, tabId?: int}` or `{deviceId, url, title?}` or `{deviceId}` | `{ok: true, device: string}`; 400 / 403 (private tab) / 404 (unknown tab or device) / 409 (not signed in, not http(s), this device) | `tabId`: a tab of this profile; neither: the calling window's active tab (palette). Writes one `send_tab` record with a 30-day TTL. From the palette (or the page context menu) the sending window's sidebar gets `synctabs.sent` |
| `synctabs.received` | `{}` | `Received` | tabs sent to this device that belong to this profile, oldest first; `windowId` is the caller's window, `activeWindowId` the profile's active normal window |
| `synctabs.openReceived` | `{id, background?: bool}` | `{ok: true}`; 404 unknown / already handled | opens it in the calling window and **deletes the message** on the server (protocol rule: the target opens it and deletes it) |
| `synctabs.dismissReceived` | `{id}` | `{ok: true}`; 404 | deletes the message without opening it |

| Event | Data | When |
|---|---|---|
| `synctabs.changed` | `{}` | other devices' tabs, the device list or the sidebar prefs (`synctabs.sidebar`, `synctabs.sidebarFolded`) changed (at most every 200 ms); the sheet and the sidebar section reload `synctabs.list` |
| `synctabs.received` | `{windowId: int, count: int}` | the received list changed (a tab arrived, was opened or dismissed, sign-in/out) or the window that showed it closed; only the sidebar of `windowId` (the profile's active normal window) shows the card; it fetches `synctabs.received` |
| `synctabs.show` | `{windowId: int}` | command `synctabs.show` ("Tabs from other devices", palette / main menu): the sidebar of that window opens or closes the sheet |
| `synctabs.sent` | `{windowId: int, device: string, error: string}` | a send from the palette or the page context menu of `windowId`: a toast "Sent to <device>" (or the error when `device` is empty) |

Types:

```ts
type TabsList = {
  state: 'signed_out' | 'not_synced' | 'tabs_off' | 'ok';   // not_synced: the profile is not linked or paused;
                                                            // tabs_off: its "Open tabs" switch is off
  devicesKnown: boolean;                                    // the device list was fetched (removed devices are known)
  sidebar: boolean;                                         // pref synctabs.sidebar: the sidebar section is shown
  folded: { [deviceId: string]: boolean };                  // devices folded (true) / unfolded (false) in the sidebar
                                                            // by the user; others: folded when stale
  devices: {
    id: string; name: string; platform: string;             // "windows-x64", "macos-arm64", ... ('' if unknown)
    updated: number;                                        // ms: when its tabs record was written
    lastSeen: number;                                       // ms: the server's last-seen time of the device, 0 unknown
    stale: boolean;                                         // not updated for 30 days: the sheet folds and dims it
    removed: boolean;                                       // no longer in the account (or revoked): not shown
                                                            // (old copies of a device, sync::MarkOldCopies, are left out)
    windows: { tabs: { url: string; title: string; pinned: boolean; group: string; active: boolean }[];
               groups: { id: string; title: string; color: string; collapsed: boolean }[] }[];
  }[];                                                      // newest first; this device is never listed
};
type SendTarget = { id: string; name: string; platform: string; lastSeen: number };
type Received = { windowId: number; activeWindowId: number;
                  items: { id: string; url: string; title: string; sent: number; from: string; platform: string }[] };
```

## Rules

- **Sidebar section** (`ui/src/components/synctabs/SidebarSynced.svelte`, a lazy chunk `host.ts` mounts into
  `TabList.svelte`'s `[data-synctabs-slot]` once `synctabs.list` has something to show): under this window's own tabs,
  "On other devices", one foldable block per device (platform icon, name, "3 min ago"; stale devices folded and dimmed
  unless unfolded by the user; removed devices never listed), its tabs (favicon borrowed from a tab open here on the same
  site, title, the URL in the tooltip; groups as a small label with their color), at most 8 per device until "Show N
  more". Click opens a copy here, Ctrl / middle click in the background, Shift in a new window (`synctabs.open`);
  nothing changes on the other device. Device menu (right-click, the "…" button, the context-menu key or Shift+F10):
  Open all, Search tabs from other devices… (the sheet), Hide from sidebar (`synctabs.setSidebar {show: false}`, a
  toast with Undo). Nothing is drawn when signed out, not synced, "Open tabs" off, the section switched off
  (Settings → Sync, "Show other devices' open tabs in the sidebar" under the current profile's data types), without
  other devices' tabs, in private windows (403) and in the collapsed rail (`:root[data-rail]`). Both prefs are
  device-local (not on the synced-settings allow-list); `synctabs.sidebarFolded` is `"<device id>:<0|1>,…"`, the 64
  newest changes (`app/features/synctabs/core/sidebar_state.h`).

- **Tabs record** (`tabs_<sync id>`, natural ID = device ID): this device's normal-window http(s) tabs (titles: the
  tab's own name if renamed), pinned state, groups (name, color, collapsed) and active tab; at most 50 windows / 500
  tabs. Written 3 s after the last tab change (at most 15 s after the first one; changes that leave the record as it was
  send nothing); when the profile's sync stops (last window closed, quit, sign-out, switch off) a pending change goes into
  the engine's outbox at once and is uploaded at the latest at the next start. Respects the profile's "Open tabs" switch:
  off, nothing is uploaded and nothing is listed.
- **Send tab**: only http(s) URLs (≤ 2048 bytes), never from private windows. A message names the sender's profile (sync
  ID); the target shows it in **its profile linked to the same account profile, else in its Default profile**. Several
  queue up (oldest first) and are shown in the profile's most recently active normal window; a message that arrived
  while Veyra was closed is shown at the next start (kept in `<user data root>/Veyra/send_tab.db`). Opening or dismissing
  deletes it on the server (a tombstone that keeps only the message ID, with the rest of the TTL); unopened messages
  expire after 30 days (server TTL; the client hides expired ones).
- Page context menu: "Send page to device ›" on the page menu (no link, selection or field) of http(s) pages of normal
  windows, listing the cached devices (`Feature::PageContextMenu`, `app/core/page_basics.h` kCmdFeatureMenu*).
