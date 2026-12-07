# newtab bridge

The new tab page (`veyra://newtab/`) configuration and the user's pinned shortcuts. Stored in
`<profile>/Veyra/newtab.db` (`app/features/newtab/`), including the user's own background image. Requirements:
NTP-001, NTP-003, NTP-004.

| Command | Args | Reply | Callers |
|---|---|---|---|
| `newtab.getConfig` | `{}` | `Config` | sidebar, `veyra://newtab`, `veyra://settings` |
| `newtab.setConfig` | partial `Config` (same shape, any subset of keys) | `Config` (after the change) | sidebar, `veyra://newtab`, `veyra://settings` |
| `newtab.listShortcuts` | `{}` | `{items: Shortcut[], max: 24}` | sidebar, `veyra://newtab` |
| `newtab.addShortcut` | `{url: string ≤ 2048, title?: string, index?: integer}` | `Shortcut` | sidebar, `veyra://newtab` |
| `newtab.updateShortcut` | `{id: integer, title?: string, url?: string}` (at least one of title/url) | `Shortcut` | sidebar, `veyra://newtab` |
| `newtab.removeShortcut` | `{id: integer}` | `{ok: true}` | sidebar, `veyra://newtab` |
| `newtab.moveShortcut` | `{id: integer, index: integer}` (clamped to `0..count-1`) | `{items: Shortcut[], max: 24}` | sidebar, `veyra://newtab` |
| `newtab.getWallpaper` | `{}` | `{image: string \| null, bytes: integer}` (`image` is `data:image/<jpeg\|png\|webp>;base64,...`) | `veyra://newtab` |
| `newtab.setWallpaper` | `{token: string, part: integer, parts: integer, data: string}` (one base64 chunk, see below) | `{ok: true, complete: boolean, bytes?: integer}` | `veyra://newtab` (403 from private windows) |
| `newtab.clearWallpaper` | `{}` | `{ok: true}` | `veyra://newtab` (403 from private windows) |
| `newtab.liveList` | `{posters?: boolean}` | `{available: boolean, items: LiveItem[]}` (with `posters`: missing posters are fetched) | `veyra://newtab` |
| `newtab.liveDownload` | `{id: string}` | `LiveItem` (poster and video queued) | `veyra://newtab` (403 from private windows) |
| `newtab.liveRemove` | `{id: string}` | `LiveItem` (the video deleted from this device) | `veyra://newtab` (403 from private windows) |

| Event | Data | When |
|---|---|---|
| `newtab.changed` | `{what: "config" \| "shortcuts" \| "wallpaper"}` | after any successful write (from any window or page); `wallpaper` after the image is stored or removed; `config` also when a synced background arrives |
| `newtab.live` | `{item: LiveItem}` | a live background's download state changed (progress at most every 250 ms); new tab pages only |

## Types

```ts
// none; static gradients and patterns (CSS); animated scenes (WebGL, drawn by the page); the stored image;
// a live background (a downloaded video loop, "live:" + catalog id, see below).
type Background =
  | 'none'
  | 'dusk' | 'ocean' | 'forest' | 'ember' | 'graphite' | 'plum' | 'midnight' | 'mist' | 'dune' | 'sage' | 'linen'
  | 'aurora' | 'night' | 'rain' | 'snow' | 'fireflies' | 'embers' | 'clouds' | 'waves' | 'lagoon' | 'bokeh' | 'lava' | 'flow'
  | 'image'
  | `live:${string}`;   // id: [a-z0-9][a-z0-9-]{0,31}; any well-formed id is stored (a clip unknown here shows nothing)
type Density = 'comfortable' | 'compact';

interface Config {
  style: 'search' | 'minimal' | 'clock';   // default 'search' (NTP-003)
  clock24h: boolean;                       // default true
  greetingName: string;                    // ≤ 40 characters, default '' (cleaned: control chars removed, trimmed)
  recentlyClosed: boolean;                 // "Recently closed" widget (NTP-004), default false
  syncBackground: boolean;                 // this device shares and follows the account's background (true); device-local
  search:  { rows: 1..4 (2), density: Density ('comfortable'), shortcuts: boolean (true),
             topSites: boolean (true), background: Background ('none') };
  minimal: { background: Background ('none') };
  clock:   { rows: 1..4 (1), density: Density ('comfortable'), shortcuts: boolean (true),
             topSites: boolean (true), background: Background ('dusk'), seconds: boolean (false),
             greeting: boolean (true), weight: 'thin' | 'light' | 'regular' | 'bold' ('light'),
             size: 'small' | 'medium' | 'large' ('large') };
  layout:   { align: 'top' | 'center' ('top'), searchBox: 'solid' | 'glass' | 'outline' ('solid') };
  backdrop: { dim: 0..80 (0, percent of black over the background), blur: 0..30 (0, px; image, scenes, live),
              brightness: 50..150 (100, percent), motion: 'normal' | 'slow' | 'off' ('normal'; 'off' = a still
              frame), text: 'auto' | 'light' | 'dark' ('auto': text color over the background),
              imageTone: 'dark' | 'light' ('dark'; measured by the page when the image is chosen) };
  tiles:    { shape: 'rounded' | 'square' | 'circle' ('rounded'), labels: boolean (true) };
  widgets:  { focus: boolean (false), quote: boolean (false),        // NTP-004, all local only
              readingList: boolean (true),                        // newest unread items (readinglist.list); not in private windows
              meters: boolean (false) };                          // Veyra's own usage (meters.sample, docs/bridge/meters.md)
  focus:    { text: string (≤ 80, cleaned like greetingName, ''), done: boolean (false),
              day: 0..99991231 (0; yyyymmdd it was set, the page treats another day as unset) };
}

interface Shortcut {
  id: number;        // positive integer
  title: string;     // ≤ 80 characters, may be empty (the page shows the host)
  url: string;       // canonical http(s) URL
  position: number;  // 0-based, contiguous
}

interface LiveItem {
  id: string; name: string; category: string; bytes: number; width: number; height: number;
  tone: 'dark' | 'light';             // for the text color in "auto" mode
  poster: string | null;              // veyra://livebg/<poster>.webp once on this device and verified
  posterState: LiveState;
  video: string | null;               // veyra://livebg/<file>.webm once on this device and verified
  state: LiveState;                   // of the video
  received: number;                   // bytes of the video so far
  error?: string;                     // when state is 'failed'
}
type LiveState = 'none' | 'queued' | 'downloading' | 'verifying' | 'ready' | 'failed';
```

`shortcuts` hides the tile grid of that style; `topSites` fills the remaining tiles with most-visited sites
(`history.topSites`). `rows` × tiles per row (6 comfortable, 8 compact) caps the number of tiles.

## Background image (`newtab.setWallpaper`)

The page decodes the file the user picks (≤ 25 MB), scales it to at most 2560 px on the long side and re-encodes it as
WebP (which also drops EXIF data such as a GPS position), then sends the base64 text in chunks: `parts` 1..96, `part`
`0..parts-1` in order, all with the same `token` (1..32 characters `[0-9a-z]`; a new token starts a new upload), each
`data` ≤ 49 152 base64 characters (a multiple of 4 except the last; `=` padding only at the very end). On the last
chunk the browser decodes the whole image, requires a JPEG, PNG or WebP file signature and at most 3 MiB, and stores
it in `newtab.db` (one image; a new one replaces it). An invalid chunk fails with 400 and drops the upload. The image
is never sent anywhere: only `newtab.getWallpaper` reads it back (re-checked on every read). Private windows cannot
store or remove it (403). Deleting the profile deletes it.

## Background sync

The background follows the user across devices signed in to sync (settings sync, `docs/bridge/sync.md`), unless
`syncBackground` is off on a device. What counts as "the background": the three styles' `background` values and
the backdrop adjustments that belong to them, `backdrop.dim`, `backdrop.blur`, `backdrop.brightness` and
`backdrop.text`. Device-local: `backdrop.motion` (a power choice for each machine), `backdrop.imageTone` (measured
from this device's image), `style` and everything else, and the image itself.

- Carried by one synced pref, `newtab.background` (JSON of the changed fields plus `"v": 1`), one settings-sync
  record (whole-record last writer wins). A device remembers what it last saw (`newtab.backgroundSeen`,
  device-local) and applies only the fields that changed since, so a field set to `image` on this device is not
  overwritten by an unrelated change elsewhere.
- **Your own picture stays on this device.** It can be up to 3 MiB; a sync record holds 256 KiB (about 190 KB of
  payload after encryption and encoding), and a picture re-encoded to fit would look visibly worse on a large
  screen. Choosing the image sends nothing; on another device a style set to `image` keeps that device's own
  choice. Removing the image (back to `none`) is not sent either.
- A live background is sent as its `live:<id>`; a device that does not have the clip downloads it when a new tab
  shows it (poster and a note meanwhile). A device whose catalog does not know the id keeps its own value.
- A new device never uploads its defaults: it takes the account's background on its first sync. Turning
  `syncBackground` on adopts the account's background (or shares this device's when the account has none);
  turning it off keeps this device's background and stops sending and receiving. 0.2.5 and older ignore the pref.

## Live backgrounds

Downloadable video loops (NTP-003). The catalog is compiled into the browser
(`app/features/newtab/core/live_catalog_entries.inc`): id, name, category (`anime`, `cozy`, `rain`, `nature`,
`pixel`, `city`, `space`), video file (WebM, VP9 or AV1, no audio, at most 64 MiB, at most 3840x2160; made at most
2560x1440), poster (WebP, at most 1 MiB), the exact size and SHA-256 of both, width, height and tone. The Customize
panel lists the catalog once it has entries.

- Files come from the update server: `<feed>/backgrounds/<file>` (Settings > Updates > Update server; no server, no
  downloads: `available` is false and `liveDownload` fails with 409). Fetched by the browser process without
  cookies or credentials, no redirects, one at a time, posters first. A cut transfer resumes with a Range request;
  network and 5xx errors are retried twice (after 2 s and 8 s). A file is kept only when its size and SHA-256
  match the catalog (otherwise `failed`, "the download did not match the expected file", and deleted).
- Stored once per browser (shared by all profiles) in `<user data>/Veyra/backgrounds/`. Files no longer in the
  catalog (and partial downloads of them) are deleted at start. `liveRemove` deletes a clip's video (Customize:
  "Remove unused downloads"; the poster stays, it is small).
- Served to new tab pages only at `veyra://livebg/<file>`: verified files only, byte ranges (206/416), `nosniff`,
  `no-store`, a sandboxing CSP; any other page or a top-level load gets 404. The new tab page's CSP adds
  `media-src veyra://livebg` and `img-src veyra://livebg` and nothing else.
- The page shows the poster at once and fades the muted loop in when it plays; it plays only while the page is
  visible, at half speed with motion "slow", and not at all (poster only) with "off" or the system's reduced-motion
  setting. Dim, blur and brightness apply to it as to scenes.
- Adding a clip: `tools/design/encode_background.ps1` (makes the loop, the poster and prints the catalog line),
  paste the line into `live_catalog_entries.inc`, commit, `tools/release/publish_backgrounds.ps1 -Id <id> -Yes`
  (the owner; copies the files to the feed host), ship a release. A changed clip gets a new version (a new file
  name); clients clean up the old file themselves.
- Test builds only: `--veyra-livebg-catalog-test=<catalog.json>` (`{"items": [...]}` with the keys `id`, `name`,
  `category`, `file`, `bytes`, `sha256`, `poster`, `posterBytes`, `posterSha256`, `width`, `height`, `tone`)
  and `--veyra-livebg-base-test=<http://127.0.0.1:port/>` (`tests/newtab/livebg_e2e.ps1`).

## Validation

- `setConfig`: every key must be known and of the right type (integers as JSON integers); choices and
  ranges are checked; at most 64 keys. All or nothing: any invalid key fails the whole call with 400 and a
  message such as `"search.rows: out of range"`. Stored values that no longer validate fall back to defaults.
- Shortcut URLs: `http`/`https` only (text without `://` gets `https://`, or `http://` for `localhost`, `127.0.0.1`, `[::1]` and `*.localhost`), host must be valid, optional port
  1..65535, no `user:password@`, no whitespace/control characters, ≤ 2048 bytes. Scheme and host are
  lowercased. Titles: control characters and bidi overrides removed, whitespace collapsed, ≤ 80 characters.
- At most 24 shortcuts; the same URL can be pinned once.

## Errors

| Code | When |
|---|---|
| 400 | Bad arguments, invalid URL or config value |
| 403 | Command not allowed for the calling page |
| 404 | Unknown shortcut id or live background id |
| 409 | 24 shortcuts already (`"shortcut limit reached"`) or URL already pinned (`"already a shortcut"`); no update server for live backgrounds |
| 500 | Storage error |
| 503 | Feature not started / shutting down |

## Commands the new tab page uses from other features

The page calls these and hides the related UI when they fail (e.g. 404 before the feature exists):
`about.version`, `history.topSites`, `session.lastSession`, `session.restoreLast`, `session.recentlyClosed`,
`session.reopen`, `session.removeClosed` / `session.undoRemoveClosed` (the X on a recently-closed entry, shown on
hover and keyboard focus, and the toast's Undo) (see `docs/bridge/history.md`, `docs/bridge/session.md`), plus the
core page commands
`nav.go {text}` (opens in the same tab) and `tabs.new {url, background}`. It refreshes on `history.changed`,
`session.changed` and `newtab.changed`.
