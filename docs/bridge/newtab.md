# newtab bridge

The new tab page (`veyra://newtab/`) configuration and the user's pinned shortcuts. Stored in
`<profile>/Veyra/newtab.db` (`app/features/newtab/`), including the user's own background image. Requirements:
NTP-001, NTP-003, NTP-004.

Private windows (owner's decision, 2026-12-14): `setConfig` and the shortcut commands work there too and are saved
like in a normal window (each is an explicit user action, like bookmarking in a private window); the wallpaper and
live background downloads/previews are refused (403), as below.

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
| `newtab.liveList` | `{}` | `{available: boolean, collections: LiveCollection[], items: LiveItem[], favorites: string[]}` (fetches nothing) | `veyra://newtab` |
| `newtab.livePosters` | `{ids: string[]}` (at most 256; unknown ids skipped) | `{queued: integer}` (posters not on this device yet, queued) | `veyra://newtab` (`{queued: 0}` in private windows) |
| `newtab.livePreview` | `{id: string}` | `LiveItem` (its hover preview queued ahead of posters) | `veyra://newtab` (403 from private windows; 404 unknown id; 409 no preview or no update server) |
| `newtab.liveDownload` | `{id: string}` | `LiveItem` (poster and video queued; the page applies the clip once it is ready) | `veyra://newtab` (403 from private windows) |
| `newtab.liveRemove` | `{id: string}` | `LiveItem` (the video deleted from this device) | `veyra://newtab` (403 from private windows) |
| `newtab.liveFavorite` | `{id: string, on: boolean}` | `{favorites: string[]}` (the favorite ids after the change; see "Favorites") | `veyra://newtab` (also in private windows; 400 bad args; 404 unknown id) |

| Event | Data | When |
|---|---|---|
| `newtab.changed` | `{what: "config" \| "shortcuts" \| "wallpaper"}` | after any successful write (from any window or page); `wallpaper` after the image is stored or removed; `config` also when a synced background arrives |
| `newtab.live` | `{item: LiveItem}` or `{favorites: string[]}` | a live background's download state changed (progress at most every 250 ms); or the favorites changed (here, on another page or from sync); new tab pages only |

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
  style: 'search' | 'minimal' | 'clock'   // default 'search' (NTP-003)
       | 'pomodoro' | 'dashboard' | 'zen' | 'split' | 'agenda' | 'cinema';   // NTP-008 ('pomodoro' is shown as "Focus")
  clockFace: ClockFace;                    // default 'default' (NTP-009); every layout with a clock
  clockDate: boolean;                      // the date under the clock, default true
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
  // The layouts of NTP-008 (the clock's weight, size and seconds are clock.*, shared by every layout with a clock):
  pomodoro:  { background ('midnight'), minutes: 5..120 (25), breakMinutes: 1..60 (5),
               until: 0..2147483647 (0; end of the running phase in seconds since 2026-01-01T00:00Z, 0 = idle),
               phase: 'focus' | 'break' ('focus') };
  dashboard: { background ('graphite'), shortcuts (true), topSites (true), greeting (true) };
  zen:       { background ('clouds'), time (true), search (true), shortcuts (false) };   // search/shortcuts on mouse move
  split:     { background ('plum'), rows: 1..4 (3), density ('comfortable'), shortcuts (true), topSites (true),
               greeting (true) };
  agenda:    { background ('linen'), week (true), sites (true),
               note: string (≤ 400 characters, ''; line breaks kept, cleaned per line; device-local like the rest) };
  cinema:    { background ('aurora'), bar: 'bottom' | 'top' ('bottom'), time (true), search (true) };
}
// Digital: default (the original), stack, bold, flip, terminal, soft. Analog: minimal, classic, railway, ring, glass.
type ClockFace = 'default' | 'stack' | 'bold' | 'flip' | 'terminal' | 'soft'
               | 'minimal' | 'classic' | 'railway' | 'ring' | 'glass';

interface Shortcut {
  id: number;        // positive integer
  title: string;     // ≤ 80 characters, may be empty (the page shows the host)
  url: string;       // canonical http(s) URL
  position: number;  // 0-based, contiguous
}

interface LiveCollection { id: string; name: string; description: string }   // in display order
interface LiveItem {
  id: string; name: string;
  collection: string;                 // a LiveCollection id
  tags: string;                       // lowercase words, space separated (search)
  bytes: number; posterBytes: number; previewBytes: number;   // previewBytes 0: no preview
  width: number; height: number;
  seconds: number;                    // loop length
  tone: 'dark' | 'light';             // for the text color in "auto" mode
  poster: string | null;              // veyra://livebg/<poster>.webp once on this device and verified
  posterState: LiveState;
  preview: string | null;             // veyra://livebg/<preview>.webm (library hover loop) once on this device
  previewState: LiveState;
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
`syncBackground` is off on a device. What counts as "the background": every layout's `background` value and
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

Downloadable video loops (NTP-003) in a library (NTP-006); only the clips in use stay on the device (NTP-007). The
catalog is compiled into the browser: `app/features/newtab/core/live_catalog_entries.inc`, one line per clip:

```
{"<id>", "<Name>", "<collection>", "<tags>", "<file>.webm", <bytes>, "<sha256>", "<poster>.webp", <poster bytes>,
 "<poster sha256>", "<preview>.webm", <preview bytes>, "<preview sha256>", <width>, <height>, "<dark|light>", <seconds>},
```

(on one line; no preview: `"", 0, ""`). Collections (moods) are `live_collections.inc`: `cozy-rooms`,
`rainy-days`, `snow-winter`, `night-lights`, `nature-water`, `sky-stars`, `characters`, `pixel-art`, with a
name and a one-line description each. Limits: video WebM (VP9 or AV1, no audio) at most 64 MiB and 3840x2160;
poster WebP at most 1 MiB; preview WebM at most 1 MiB; tags at most 160 characters of `a-z 0-9 -` and spaces;
seconds 1..3600; ids, files unique; at most 256 clips.

- **Library.** Customize shows the current clip (poster, name, state) and "Open library". The library is its own
  lazily loaded chunk: a large sheet with a search (name, tags and collection; every word must match, typo-tolerant
  from 4 letters, prefix matches), filter chips (All, Downloaded, the collections, with counts that follow the
  search), a grid of 16:9 poster cards (sections per collection when nothing is filtered) and a footer "On this
  device: N clips, X MB". Hover or focus on a card for 220 ms plays its muted preview (none with reduced motion).
  Click or Enter chooses the clip: on the device, it applies at once; otherwise it downloads with a progress ring
  on the card and applies when ready (choosing another meanwhile cancels that download unless another style shows
  it). Keys: arrows move between cards (mirrored right to left), Enter chooses, `/` goes to the search, Escape clears
  the search, then closes.
- **What is fetched.** Nothing until a page asks: `livePosters` for library cards as they come near the view
  (batched), `livePreview` on hover or focus, `liveDownload` for a chosen or synced clip. Two transfers at most:
  one for videos, one for posters and previews (newest request first, so the posters in view come before ones
  scrolled past).
- **What stays.** Once a clip is applied (a profile's config shows it and its video is on this device) every
  other downloaded video that no profile on this device shows is deleted (3 s later; the cleanup reads every
  profile's `newtab.db` read-only and does nothing if any cannot be read; videos verified in the last 10 s and
  transfers in flight are kept). The same runs once shortly after start. Posters stay (small). Previews are a
  cache of at most 32 MB, least recently used deleted first. `liveRemove` still deletes one clip's video.
- Files come from the update server: `<feed>/backgrounds/<file>` (Settings > Updates > Update server; no server, no
  downloads: `available` is false and `liveDownload`/`livePreview` fail with 409). Fetched by the browser process
  without cookies or credentials, no redirects, no HTTP cache. A cut transfer resumes with a Range request;
  network and 5xx errors are retried twice (after 2 s and 8 s). A file is kept only when its size and SHA-256
  match the catalog (otherwise `failed`, "the download did not match the expected file", and deleted).
- Stored once per browser (shared by all profiles) in `<user data>/Veyra/backgrounds/`. Files no longer in the
  catalog (and partial downloads of them) are deleted at start.
- Served to new tab pages only at `veyra://livebg/<file>`: verified files only, byte ranges (206/416), `nosniff`,
  `no-store`, a sandboxing CSP; any other page or a top-level load gets 404. The new tab page's CSP adds
  `media-src veyra://livebg` and `img-src veyra://livebg` and nothing else.
- The page shows the poster at once and fades the muted loop in when it plays; it plays only while the page is
  visible, at half speed with motion "slow", and not at all (poster only) with "off" or the system's reduced-motion
  setting. Dim, blur and brightness apply to it as to scenes. Sync carries only the choice (`live:<id>`); a device
  that does not have the clip downloads it.
- Adding a clip: `tools/design/encode_background.ps1` (makes the loop, the poster and the preview and prints the
  catalog line), paste the line into `live_catalog_entries.inc`, commit, `tools/release/publish_backgrounds.ps1 -Id
  <id> -Yes` (the owner; copies the video, poster and preview to the feed host; `-All` for the whole catalog), ship
  a release. A changed clip gets a new version (a new file name); clients clean up the old file themselves.
- Test builds only: `--veyra-livebg-catalog-test=<catalog.json>` (`{"items": [...]}` with the keys `id`, `name`,
  `collection`, `tags`, `file`, `bytes`, `sha256`, `poster`, `posterBytes`, `posterSha256`, `preview`,
  `previewBytes`, `previewSha256`, `width`, `height`, `tone`, `seconds`; `tags` and the preview keys may be left
  out) and `--veyra-livebg-base-test=<http://127.0.0.1:port/>` (`tests/newtab/livebg_e2e.ps1`, fixture
  `tests/newtab/livebg_fixture.mjs`, 70 clips). `liveList {posters: true}` fetches every missing poster (tests).

## Favorites (NTP-010)

Any clip of the catalog can be marked as a favorite, downloaded or not; the library lists them under "Favorites"
(choosing one there downloads it). A favorite is a mark, not a file: removing a clip from the device (choosing
another one) keeps it a favorite.

- Kept in two prefs: `newtab.liveFavoritesLocal` (device-local, what this device shows) and `newtab.liveFavorites`
  (synced through settings sync, like `newtab.background`). Both hold the same text: `+id@ms` (a favorite since)
  and `-id@ms` (removed at), space separated, sorted by id, at most 512 marks (the oldest removals go first).
- Merged per clip, so two devices that change different clips both keep their change: for each id the later mark
  wins (a tie keeps the favorite). On start and whenever the synced pref changes the device merges both and writes
  the result back to both when it differs. Removals stay as marks (tombstones) so a removal syncs too.
- Independent of `syncBackground` (a list, not the look of the page). Works in private windows (it is not
  browsing data).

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
