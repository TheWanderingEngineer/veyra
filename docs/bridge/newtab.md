# newtab bridge

The new tab page (`veyra://newtab/`) configuration and the user's pinned shortcuts. Stored in
`<profile>/Veyra/newtab.db` (`app/features/newtab/`). Requirements: NTP-001, NTP-003, NTP-004.

| Command | Args | Reply | Callers |
|---|---|---|---|
| `newtab.getConfig` | `{}` | `Config` | sidebar, `veyra://newtab`, `veyra://settings` |
| `newtab.setConfig` | partial `Config` (same shape, any subset of keys) | `Config` (after the change) | sidebar, `veyra://newtab`, `veyra://settings` |
| `newtab.listShortcuts` | `{}` | `{items: Shortcut[], max: 24}` | sidebar, `veyra://newtab` |
| `newtab.addShortcut` | `{url: string ≤ 2048, title?: string, index?: integer}` | `Shortcut` | sidebar, `veyra://newtab` |
| `newtab.updateShortcut` | `{id: integer, title?: string, url?: string}` (at least one of title/url) | `Shortcut` | sidebar, `veyra://newtab` |
| `newtab.removeShortcut` | `{id: integer}` | `{ok: true}` | sidebar, `veyra://newtab` |
| `newtab.moveShortcut` | `{id: integer, index: integer}` (clamped to `0..count-1`) | `{items: Shortcut[], max: 24}` | sidebar, `veyra://newtab` |

| Event | Data | When |
|---|---|---|
| `newtab.changed` | `{what: "config" \| "shortcuts"}` | after any successful write (from any window or page) |

## Types

```ts
type Background = 'none' | 'dusk' | 'ocean' | 'forest' | 'ember' | 'graphite';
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
             greeting: boolean (true) };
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
`session.reopen` (see `docs/bridge/history.md`, `docs/bridge/session.md`), plus the core page commands
`nav.go {text}` (opens in the same tab) and `tabs.new {url, background}`. It refreshes on `history.changed`,
`session.changed` and `newtab.changed`.
