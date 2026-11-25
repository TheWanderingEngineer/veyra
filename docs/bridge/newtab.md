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

| Event | Data | When |
|---|---|---|
| `newtab.changed` | `{what: "config" \| "shortcuts" \| "wallpaper"}` | after any successful write (from any window or page); `wallpaper` after the image is stored or removed |

## Types

```ts
// none; static gradients and patterns (CSS); animated scenes (WebGL, drawn by the page); the stored image.
type Background =
  | 'none'
  | 'dusk' | 'ocean' | 'forest' | 'ember' | 'graphite' | 'plum' | 'midnight' | 'mist' | 'dune' | 'sage' | 'linen'
  | 'aurora' | 'night' | 'rain' | 'snow' | 'fireflies' | 'embers' | 'clouds' | 'waves' | 'lagoon' | 'bokeh' | 'lava' | 'flow'
  | 'image';
type Density = 'comfortable' | 'compact';

interface Config {
  style: 'search' | 'minimal' | 'clock';   // default 'search' (NTP-003)
  clock24h: boolean;                       // default true
  greetingName: string;                    // ≤ 40 characters, default '' (cleaned: control chars removed, trimmed)
  recentlyClosed: boolean;                 // "Recently closed" widget (NTP-004), default false
  search:  { rows: 1..4 (2), density: Density ('comfortable'), shortcuts: boolean (true),
             topSites: boolean (true), background: Background ('none') };
  minimal: { background: Background ('none') };
  clock:   { rows: 1..4 (1), density: Density ('comfortable'), shortcuts: boolean (true),
             topSites: boolean (true), background: Background ('dusk'), seconds: boolean (false),
             greeting: boolean (true), weight: 'thin' | 'light' | 'regular' | 'bold' ('light'),
             size: 'small' | 'medium' | 'large' ('large') };
  layout:   { align: 'top' | 'center' ('top'), searchBox: 'solid' | 'glass' | 'outline' ('solid') };
  backdrop: { dim: 0..80 (0, percent of black over the background), blur: 0..30 (0, px; image and scenes only),
              brightness: 50..150 (100, percent), motion: 'normal' | 'slow' | 'off' ('normal'; 'off' = a still
              frame), text: 'auto' | 'light' | 'dark' ('auto': text color over the background),
              imageTone: 'dark' | 'light' ('dark'; measured by the page when the image is chosen) };
  tiles:    { shape: 'rounded' | 'square' | 'circle' ('rounded'), labels: boolean (true) };
  widgets:  { focus: boolean (false), quote: boolean (false) };      // NTP-004, both local only
  focus:    { text: string (≤ 80, cleaned like greetingName, ''), done: boolean (false),
              day: 0..99991231 (0; yyyymmdd it was set, the page treats another day as unset) };
}

interface Shortcut {
  id: number;        // positive integer
  title: string;     // ≤ 80 characters, may be empty (the page shows the host)
  url: string;       // canonical http(s) URL
  position: number;  // 0-based, contiguous
}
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
| 404 | Unknown shortcut id |
| 409 | 24 shortcuts already (`"shortcut limit reached"`) or URL already pinned (`"already a shortcut"`) |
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
