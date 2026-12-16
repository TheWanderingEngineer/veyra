# sync bridge

Veyra Sync (SYNC-*, docs/SYNC_PROTOCOL.md, docs/SYNC_ACCOUNTS_SPEC.md). One process-wide sync engine serves the
whole install (one account per install, `app/features/sync/sync_service.h`); each profile's `sync` feature answers
these commands and forwards the events to that profile's windows. Callers: the sidebar, `veyra://settings`
(Settings -> Sync; every command below except the three internals-only ones) and `veyra://sync-internals` (only
`sync.status`, `sync.internals`, `sync.syncNow`, `sync.resetCollection`, `sync.exportDiagnostics`,
`sync.devices`). Private windows get `sync.status` only (403 for the rest).

Account commands start a **flow** in the browser and reply at once with the status; the dialog then follows
`status.flow` (through `sync.changed`). Refusals that need no server round trip (weak password, passwords that
differ, bad username, another flow running) answer **409** with a user-visible sentence; malformed arguments **400**.
Passwords and recovery keys pass through these commands and are wiped after use; they are never logged or stored
(the recovery key of a new account stays in the OS keystore only until the user confirms the kit).

| Command | Args | Reply | Notes |
|---|---|---|---|
| `sync.status` | `{}` | `SyncStatus` | |
| `sync.syncNow` | `{}` | `SyncStatus` | checks the key bundle, then syncs every active collection. While `keysLocked` it first reads the keys from the OS keystore again (the "Try again" button): readable -> signed in as before; still refused -> unchanged; definitely missing -> signed out |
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
| `sync.signOut` | `{}` | `{ok: true, serverError: string}` | revokes this device on the server and deletes its keys; `serverError` set if the server could not be told (signed out locally anyway; also while `keysLocked`, when requests can't be signed). Then the old enrollment is removed from the account automatically after the next sign-in to the same account |
| `sync.devices` | `{}` | `{devices: Device[]}`; 502/503 server errors; 503 while `keysLocked` | |
| `sync.removeDevice` | `{id ≤ 64}` | `{ok: true}`; 409/503 | removing this device = sign out |
| `sync.setProfileSync` | `{dir ≤ 128, enabled: bool, types: string[]}` | `SyncStatus`; 404 unknown profile; 409 cannot link | `enabled` links the profile to a new account profile (or unlinks it: nothing is deleted); `types` ⊆ bookmarks, history, tabs, settings, passwords, sharedgroups, readinglist, clipboard (0.2.9, `docs/bridge/clipshare.md`), pinnedtabs, ambient (0.2.10, `docs/bridge/pinnedtabs.md`, `docs/bridge/ambient.md` "Sync"; both on by default), spaces (0.4.0, `docs/bridge/spaces.md` "Sync"; on by default) |
| `sync.diagnostics` | `{}` | `Diagnostics` | the short summary (e2e scripts) |
| `sync.openInternals` | `{}` | `{ok: true}` | "Show sync details": opens `veyra://sync-internals/` in a new tab |
| `sync.rotateKeys` | `{password, removeDeviceId?: string ≤ 64}` | `SyncStatus` (flow `rotate`) | SYNC-027, SYNC_PROTOCOL 3.6: removes the device first if given, then new keys: `deriving` (password check + new recovery key), `working` (progress), `recovery_kit` (the **new** kit, `sync.confirmKit`). `password` may be `''` only for accounts without a username. While `rotationPending`, finishes the interrupted rotation (no password needed once the new key reached the server) |
| `sync.setMeteredMode` | `{mode: "all" \| "except_history" \| "none"}` | `SyncStatus`; 400 unknown mode | "Sync on metered connections" (SYNC-014), an install setting |
| `sync.internals` | `{}` | `Internals` | sync-internals page only (SYNC-010, SYNC-044) |
| `sync.resetCollection` | `{name ≤ 64}` | `SyncStatus`; 409 not connected / unknown | sync-internals only: deletes the collection on the server; this device uploads its copy again, devices behind the purge horizon merge theirs back (SYNC-046) |
| `sync.exportDiagnostics` | `{}` | `{json: string, filename: string}` | sync-internals only: `Internals` + devices as pretty JSON (`format: "veyra-sync-diagnostics/1"`), redacted: server URL `http(s)://(redacted)`, username `(set)`, no device names, IDs cut to 4 characters |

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
  epoch: number;              // key epoch (3.6)
  rotationPending: boolean;   // a rotation started here is not finished
  meteredMode: 'all' | 'except_history' | 'none';   // default 'except_history'
  onMetered: boolean;         // the OS reports a metered network now
  deferred: string[];         // wire collections waiting for an unmetered network
  keysLocked: boolean;        // enrolled, but the OS keystore refused the sync keys (state 'error', message "Veyra couldn't
                              // unlock its sync keys ... Try again"): nothing syncs, nothing was deleted (KNOWN_GAPS #16)
  flow: {
    kind: '' | 'register' | 'signin' | 'recover' | 'change_password' | 'pair_show' | 'pair_join' | 'delete' | 'signout' | 'rotate';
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
                current: boolean; revoked: boolean; verified: boolean; enrolledVia: string;
                // an old copy of the device with this ID (same name and platform, last active before that one was
                // added and idle for over a day; sync::MarkOldCopies), else '': Settings labels it "old copy", synctabs never lists it
                replacedBy: string };
type Diagnostics = { collections: { name: string; lastSeq: number; maxSeenSeq: number; records: number;
                                    pending: number; fullResync: boolean; lastSync: number }[];
                     log: { time: number; kind: string; collection: string; message: string }[] };
type Internals = {
  account: { state: string; message: string; server: string; serverId: string; accountId: string; deviceId: string;
             deviceName: string; username: string; epoch: number; rotationPending: boolean;
             recoveryKitPending: boolean; rollbackWarning: boolean; lastSync: number; lastError: number };
  stream: { connected: boolean; lastEventMs: number; reconnectDelayMs: number; pollDelayMs: number };  // lastEventMs: time
  network: { metered: boolean; mode: string };
  collections: { name: string; type: string; lastSeq: number; maxSeenSeq: number; records: number; pending: number;
                 stuck: number;          // outbox entries backed off after 5 conflicts in a row
                 oldestPendingMs: number; fullResync: boolean; lastSync: number; deferred: boolean;
                 lastError: string; lastErrorMs: number }[];
  log: { time: number; kind: 'conflict' | 'integrity' | 'error' | 'rollback' | 'info'; collection: string;
         message: string }[];   // newest first, at most 300; engine sentences only (no URLs, titles or names)
};
```

Tabs from other devices and Send tab to device (SYNC-011, SYNC-012) have their own commands: `docs/bridge/synctabs.md`.
`status.collections` lists the account-wide `send_tab` collection next to `profiles` while signed in.

Network: only the configured sync server (`docs/NETWORK_ENDPOINTS.md` B7), through Chromium's network stack without
cookies, stored credentials or the HTTP cache. Signed out: no requests at all.
