# update bridge

Automatic updates (UPD-001, UPD-002, UPD-004, UPD-005, UPD-006; design: `docs/adr/0004-updates-installer-signing.md`,
pipeline: `docs/RELEASE.md`). One process-wide update client serves every profile; each profile's `update`
feature instance answers these commands and forwards `update.changed` to that profile's windows.

| Command | Args | Reply | Callers |
|---|---|---|---|
| `update.status` | `{}` | `UpdateStatus` | sidebar, `veyra://settings` |
| `update.check` | `{}` | `UpdateStatus` (409 with the reason when updates are off, e.g. "Update server not configured") | sidebar, `veyra://settings` |
| `update.restart` | `{}` | `{ok:true}`, then Veyra closes every window (session saved as on Exit) and the launcher starts the new version. 409 when no update is ready | sidebar, `veyra://settings` |
| `update.setChannel` | `{channel: "stable" \| "dev"}` | `UpdateStatus` | sidebar, `veyra://settings` |
| `update.setFeedUrl` | `{url: string ≤ 512}`: `""` (updates off) or an absolute `http://` / `https://` URL without user name, password or fragment | `UpdateStatus`; 400 invalid URL; 409 when the URL is fixed by `--veyra-update-feed` | sidebar, `veyra://settings` |
| `update.setAutoCheck` | `{enabled: boolean}` | `UpdateStatus` | sidebar, `veyra://settings` |

| Event | Data | When |
|---|---|---|
| `update.changed` | `UpdateStatus` | any change: state, progress (at most every 500 ms), settings, a staged update |

Types:

```ts
type UpdateStatus = {
  state: 'off' | 'idle' | 'checking' | 'downloading' | 'verifying' | 'ready' | 'error';
  // Why updates are off (state 'off'), else '':
  //   'not-installed'  running from a build folder, not an installed copy (development builds)
  //   'no-feed'        no update server configured ("Update server not configured")
  //   'no-key'         this build has no update signing key (placeholder key, fail closed)
  //   'unsupported'    platform without the updater (none since macOS got it in 0.2.3)
  //   'translocated'   macOS: runs translocated or from a read-only volume (the .dmg): move it to Applications
  //   'not-writable'   macOS: the folder holding Veyra.app cannot be changed by this user
  //   ('not-installed' on macOS: Veyra.app is outside /Applications and ~/Applications, e.g. a build folder)
  off: '' | 'not-installed' | 'no-feed' | 'no-key' | 'unsupported' | 'translocated' | 'not-writable';
  message: string;      // one short user-visible sentence for the current state
  version: string;      // running Veyra version (MAJOR.MINOR.PATCH)
  channel: 'stable' | 'dev';
  feedUrl: string;      // '' = none
  feedLocked: boolean;  // feed URL given on the command line (tests): read-only in settings
  autoCheck: boolean;   // check every 6 h (first check a few minutes after start)
  lastCheck: number;    // ms since epoch of the last successful check, 0 = never
  error: string;        // last failure ('' when the last check worked)
  progress: number;     // 0..1 while downloading, else 0
  available: Release | null;  // newer release the feed offers (downloading, or failed to install)
  ready: Release | null;      // downloaded, verified and unpacked: applies on restart
  installed: boolean;   // running from an installed layout (%LOCALAPPDATA%\Programs\Veyra; macOS: Veyra.app in Applications)
};
type Release = {
  version: string;
  critical: boolean;    // security fix: the UI prompts more prominently (UPD-001)
  notes: string;        // plain-text release notes (≤ 8 KB)
  published: string;    // ISO 8601 date-time from the manifest, or ''
};
```

Network: with `off` set there are no requests at all. Otherwise the client fetches only
`<feedUrl>/windows-x64/<channel>.json` (macOS: `<feedUrl>/macos-arm64/<channel>.json`) and the package named in it
(same folder), through Chromium's network
stack without cookies or stored credentials (`docs/NETWORK_ENDPOINTS.md` R2).
