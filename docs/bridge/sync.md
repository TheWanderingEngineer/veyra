# sync bridge

Veyra Sync (SYNC-*, docs/SYNC_PROTOCOL.md, docs/SYNC_ACCOUNTS_SPEC.md). One process-wide sync engine serves the
whole install (one account per install, `app/features/sync/sync_service.h`); each profile's `sync` feature answers
these commands and forwards the events to that profile's windows. Callers: the sidebar and `veyra://settings`
(Settings -> Sync). Private windows get `sync.status` only (403 for the rest).

Account commands start a **flow** in the browser and reply at once with the status; the dialog then follows
`status.flow` (through `sync.changed`). Refusals that need no server round trip (weak password, passwords that
differ, bad username, another flow running) answer **409** with a user-visible sentence; malformed arguments **400**.
Passwords and recovery keys pass through these commands and are wiped after use; they are never logged or stored
(the recovery key of a new account stays in the OS keystore only until the user confirms the kit).

| Command | Args | Reply | Notes |
|---|---|---|---|
| `sync.status` | `{}` | `SyncStatus` | |
| `sync.syncNow` | `{}` | `SyncStatus` | checks the key bundle, then syncs every active collection |
| `sync.setServer` | `{url: string ≤ 512}` | `SyncStatus`; 400 bad URL or signed in | the server for the next sign-in / registration |
| `sync.register` | `{server, username ≤ 64, password, password2}` | `SyncStatus` (flow `register`) | 7.0: Argon2id twice (`deriving`), then `recovery_kit` |
| `sync.signIn` | `{server, username ≤ 64, password, defaultProfile?: "" \| "new" \| "none"}` | `SyncStatus` (flow `signin`) | 7.5; `defaultProfile`: the local Default profile joins the account's first profile (`""`), becomes a new account profile, or is not synced |
| `sync.recover` | `{server, who ≤ 64 (username or account ID), recoveryKey ≤ 128}` | `SyncStatus` (flow `recover`) | 7.3; accounts with a password continue with step `new_password` |
| `sync.setNewPassword` | `{password, password2}` | `SyncStatus` | forgot password: after `recover`, step `new_password` (7.6, recovery-signed) |
| `sync.changePassword` | `{current, password, password2}` | `SyncStatus` (flow `change_password`) | 7.6; a wrong current password fails before anything is sent |
| `sync.confirmKit` | `{}` | `SyncStatus`; 409 none pending | the user saved the recovery kit |
| `sync.recoveryKit` | `{}` | `{text: string}` | the kit of a not yet confirmed registration (`""` otherwise) |
| `sync.startPairing` | `{}` | `SyncStatus` (flow `pair_show`) | existing device: `show_code` -> `waiting` -> `compare` |
| `sync.confirmPairing` | `{}` | `SyncStatus` | existing device, after the user compared the 6 digits |
| `sync.joinPairing` | `{server, code ≤ 32}` | `SyncStatus` (flow `pair_join`) | new device: `waiting` -> `compare` -> `done` |
| `sync.cancelFlow` | `{}` | `SyncStatus` | also cancels a pairing on the server |
| `sync.dismissFlow` | `{}` | `SyncStatus` | closes a `done` / `error` flow |
| `sync.deleteAccount` | `{password}` | `SyncStatus` (flow `delete`) | 7.7; signs this device out afterwards |
| `sync.signOut` | `{}` | `{ok: true, serverError: string}` | revokes this device on the server and deletes its keys; `serverError` set if the server could not be told (signed out locally anyway) |
| `sync.devices` | `{}` | `{devices: Device[]}`; 502/503 server errors | |
| `sync.removeDevice` | `{id ≤ 64}` | `{ok: true}`; 409/503 | removing this device = sign out |
| `sync.setProfileSync` | `{dir ≤ 128, enabled: bool, types: string[]}` | `SyncStatus`; 404 unknown profile; 409 cannot link | `enabled` links the profile to a new account profile (or unlinks it: nothing is deleted); `types` ⊆ bookmarks, history, tabs, settings, passwords |
| `sync.diagnostics` | `{}` | `Diagnostics` | "Show sync details" (SYNC-010) |

| Event | Data | When |
|---|---|---|
| `sync.changed` | `SyncStatus` | any status or flow change (at most every 150 ms) |
| `sync.devicesChanged` | `{}` | the account's device list changed (event stream, pairing) |

Types:

```ts
type SyncStatus = {
  state: 'loading' | 'signed_out' | 'signing_in' | 'ok' | 'syncing' | 'offline' | 'error' | 'removed';
  message: string;            // user-visible sentence for errors / warnings, '' when fine
  server: string;             // account server, or the server for the next sign-in
  username: string;           // '' for accounts without one (setup token, or not signed in)
  accountId: string; deviceId: string; deviceName: string;   // deviceId '' = signed out
  lastSync: number;           // ms since epoch, 0 = never
  lastError: number;
  connected: boolean;         // live event stream
  rollbackWarning: boolean;   // the server presented older data (SYNC-028)
  recoveryKitPending: boolean;
  pendingChanges: number;     // outbox entries
  collections: string[];      // active wire collections ("profiles", "bookmarks_k7q29xmd", ...)
  flow: {
    kind: '' | 'register' | 'signin' | 'recover' | 'change_password' | 'pair_show' | 'pair_join' | 'delete' | 'signout';
    step: '' | 'working' | 'deriving' | 'recovery_kit' | 'new_password' | 'show_code' | 'compare' | 'waiting' | 'done' | 'error';
    progress: number;         // 0..1
    error: string;            // step 'error'
    recoveryKey: string; kitText: string;   // step 'recovery_kit' only
    code: string;             // 'K7Q2-9XMD' (pair_show)
    sas: string;              // '482 913' (compare)
    peerName: string;         // the other device in a pairing
  };
  profiles: { dir: string; name: string; color: string; avatar: string; current: boolean;
              enabled: boolean; types: string[]; syncId: string }[];   // syncId '' = not linked
};
type Device = { id: string; name: string; platform: string; created: number; lastSeen: number;
                current: boolean; revoked: boolean; verified: boolean; enrolledVia: string };
type Diagnostics = { collections: { name: string; lastSeq: number; maxSeenSeq: number; records: number;
                                    pending: number; fullResync: boolean; lastSync: number }[];
                     log: { time: number; kind: string; collection: string; message: string }[] };
```

Tabs from other devices and Send tab to device (SYNC-011, SYNC-012) have their own commands: `docs/bridge/synctabs.md`.
`status.collections` lists the account-wide `send_tab` collection next to `profiles` while signed in.

Network: only the configured sync server (`docs/NETWORK_ENDPOINTS.md` B7), through Chromium's network stack without
cookies, stored credentials or the HTTP cache. Signed out: no requests at all.
