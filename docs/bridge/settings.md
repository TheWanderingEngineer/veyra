# settings bridge

The settings page (`veyra://settings/`) on top of the typed prefs store (`app/services/prefs/prefs.h`, values in
`<profile>/Veyra/prefs.db`). Code: `app/features/settings/` (validation in `core/settings_schema.h`). Requirements: UI-020, UI-022, THM-001, THM-013, TAB-015,
HIS-003 (partial). Search engines, keywords and suggestions (`search.*` prefs) belong to the search feature:
[search.md](search.md).

| Command | Args | Reply | Callers |
|---|---|---|---|
| `settings.getAll` | `{}` | `{items: Pref[]}` | sidebar, `veyra://settings` |
| `settings.set` | `{key: string ≤ 128, value: boolean \| integer \| string}` | `{key, value}` (the stored value) | sidebar, `veyra://settings` |
| `settings.reset` | `{key: string ≤ 128}` | `{key, value}` (the default) | sidebar, `veyra://settings` |
| `settings.getTheme` | `{}` | `{theme: "system" \| "light" \| "dark", finish: Finish, params: {[param]: 0..100}, groupTitleSize: string, groupTitleWeight: string, stickyNewTab: boolean}` (the active finish's parameters and the palette's `p*` entries, `#rrggbb` or integers, THM-014; the tab group name style and whether the sidebar's "New tab" row stays in view, the stored values as they are: the sidebar falls back to the defaults for anything unknown) | sidebar, every internal page |
| `settings.clearBrowsingData` | `{cookies?: boolean, cache?: boolean}` (at least one true) | `{ok: true, cookiesDeleted?: number, restartPending: boolean}` | sidebar, `veyra://settings` |
| `commands.runPage` | `{id: string}`: one of `downloads.open`, `history.open`, `bookmarks.manager`, `extensions.manage`, `vault.open`, `settings.themeDark`, `settings.themeLight`, `settings.themeSystem` | `{ok: true}` | `veyra://settings` only (core, `app/core/veyra_window.cc`): the actions intent search (UI-023) offers under "Best matches". `404` for any other id or when the command could not act |

| Event | Data | When |
|---|---|---|
| `settings.changed` | `{key: string, value: boolean \| number \| string}` | after every effective change of any registered pref, whoever made it (`settings.set`/`reset` or `Prefs::Set`/`Reset` in C++). Setting the current value sends nothing. |

Types:

- `Pref = {key, value, default, type: "bool" | "int" | "string", editable: boolean, choices?: string[]}`: every key
  registered in the prefs store, sorted by key. `editable` keys are on the allow-list below; others are shown for
  information only (their own feature edits them). `choices` is present for enum keys; `min` / `max` for integer
  keys of the allow-list.
- `Finish = "matte" | "glossy" | "frosted" | "satin" | "paper" | "aurora"` (THM-013).

## Allow-list (`settings.set` / `settings.reset`)

| Key | Type | Values | Default | Registered by |
|---|---|---|---|---|
| `appearance.finish` | string | `matte`, `glossy`, `frosted`, `satin`, `paper`, `aurora` | `matte` (THM-013) | settings |
| `appearance.<finish>.<param>` | integer | 0..100 (else 400 `<key>: out of range`) | per parameter, below (THM-013) | settings |
| `appearance.palette` | string | `""` (Veyra's Indigo) or `key=value;...` ≤ 1536 bytes written by the settings page (`ui/src/lib/palette.ts`): known keys only, each once, values `#rrggbb` / small integers / an id (else 400 `appearance.palette: not a valid palette`; `app/features/settings/core/palette_spec.h`). Its `p*` entries become `data-fx-p*` attributes of every veyra:// page (`public/palette.css`) and are part of `settings.getTheme`'s `params` | `""` (THM-014; syncs with the other appearance settings; themes THM-007, system accent THM-004: docs/bridge/themes.md) | settings |
| `appearance.density` | string | `compact`, `comfortable` | `compact` (UI-008: served as `data-fx-pdn=1` when comfortable; docs/bridge/themes.md) | settings |
| `appearance.groupTitleSize` | string | `small` (12 px), `default` (13 px), `large` (14 px), `larger` (15 px) | `default` (GRP-001: tab group names in the sidebar) | settings |
| `appearance.groupTitleWeight` | string | `regular`, `semibold`, `bold` | `semibold` (GRP-001) | settings |
| `appearance.stickyNewTab` | boolean | | `true` (VT-001: the sidebar's "New tab" row stays at the top while the tab list scrolls) | settings |
| `appearance.autoHideSidebar` | boolean | | `false` (VT-006: the sidebar hides and slides in over the page at the window's left edge; Ctrl+Shift+H / Ctrl+Cmd+S) | settings |
| `appearance.autoHideReveal` | string | `instant`, `quick`, `normal`, `relaxed` | `quick` (VT-006: how long the pointer rests at the edge first: 0, 120, 300, 600 ms) | settings |
| `appearance.autoHideEdge` | integer | 1..16 | `4` (VT-006: the edge's width in DIP; the settings page offers 2, 4, 8) | settings |
| `appearance.autoHideLinger` | string | `150`, `300`, `600`, `1000` | `300` (VT-006: ms the panel stays after the pointer left it) | settings |
| `appearance.theme` | string | `system`, `light`, `dark` | `system` (THM-001) | settings |
| `bookmarks.showBar` | boolean | | `false` (TB-004: the bookmarks bar above the page; also Ctrl/Cmd+Shift+B) | bookmarks |
| `tabs.linkClick` | string | `new-tab`, `same-tab`, `other-sites` | `new-tab` (TAB-015: what a plain click on a link does, see Behavior) | settings |
| `tabs.ghostDuration` | string | `30m`, `1h`, `6h`, `12h`, `1d`, `3d`, `1w`, `1mo` | `1d` (TAB-017: how long a ghost tab may stay unused before it closes; a tab's own choice, `tabs.setGhost {minutes}`, wins) | settings |
| `tabs.autoClose` | string | `off`, `1d`, `3d`, `7d`, `14d`, `30d` | `off` (TAB-013: close tabs not used for that long, checked at most once an hour; never pinned, playing or never-sleep tabs; `docs/bridge/spaces.md`) | settings |
| `tabs.shortTitles` | boolean | | `true` (TAB-018: shorter tab titles in the sidebar; the full one in the tooltip and hover card) | settings |
| `tabs.afterClose` | string | `recent`, `next` | `recent` (TAB-019: closing the active tab shows the tab used before it, or the one next to it) | settings |
| `downloads.directory` | string | `""` (OS default) or an absolute folder path ≤ 1024 bytes: `C:\…`, `\\server\share\…` or `/…`; no control characters, no `..` component; trailing separators removed | `""` | downloads |
| `downloads.askWhere` | boolean | | (downloads) | downloads |
| `security.httpsOnly` | boolean | | `false` (SEC-020: "Always use secure connections", docs/bridge/httpsonly.md) | httpsonly |

Any other key, or a listed key that no feature registered, fails with 400 `unknown setting`. A value of the wrong
JSON type or outside the choices fails with 400 and a message such as `appearance.theme: not one of the choices`.
JSON numbers must be integers.

Finish parameters, `appearance.<finish>.<param>` (defaults in parentheses; `FinishParams` in
`app/features/settings/core/settings_schema.cc`, labelled in `ui/src/pages/settings/finishes.ts`):

| Finish | Parameters |
|---|---|
| `matte` | `grain` (30), `tint` (15: accent tint of the surfaces), `edges` (50: hairline contrast), `corners` (50) |
| `glossy` | `sheen` (70), `depth` (60: shadows), `glass` (50: transparency), `blur` (50: overlay blur), `corners` (60) |
| `frosted` | `frost` (60), `clarity` (50: transparency), `tint` (50: the color under the frost), `grain` (40), `corners` (60) |
| `satin` | `luster` (55), `depth` (45), `pearl` (35: pearl undertone), `corners` (70) |
| `paper` | `grain` (55: the paper's tooth), `warmth` (60), `lift` (40: sheet shadows), `corners` (30) |
| `aurora` | `glow` (60), `hue` (50: the designed colors; 0 / 100 rotate them by -180 / +180 degrees), `glass` (55), `corners` (60) |

`corners` scales the radius tokens: 0 a quarter, 50 as designed, 100 1.75 times.

## Behavior

- **Theme.** Applied live and at startup (before the first window) with
  `CefRequestContext::SetChromeColorScheme(SYSTEM | LIGHT | DARK)` on the profile's request context (each profile
  has its own theme, PRF-001; `settings.changed` reaches only that profile's windows): Chromium's own UI
  (window frame, menus, dialogs, scrollbars) and `prefers-color-scheme` in every page (web content, internal pages,
  the sidebar) follow it. The UI additionally sets `<html data-theme>` (`ui/src/lib/theme.ts`; tokens in
  `ui/src/styles/tokens.css` use `light-dark()`):
  - sidebar: `settings.getTheme` once the bridge is up, then `settings.changed`;
  - internal pages: `settings.getTheme` at load and again on `prefers-color-scheme` changes and when the tab
    becomes visible (a page has a single event subscription, owned by its own code);
  - `veyra://settings`: also `settings.changed`.
  Private windows (separate request context) are not changed by this; they apply their own tint (THM-010).
- **Finish** (THM-013). Matte (flat, calm, a fine grain; the default), Glossy (lit glass, specular sheen, deep soft
  shadows), Frosted (milky acrylic glass over soft color), Satin (soft luster, pearl undertone), Paper (warm fibrous
  stock, lifted sheets) or Aurora (luminous color bands under clear glass), combined with the theme, each with its
  own parameters, per profile, applied live in all of the profile's windows (private windows opened from it follow
  it like the theme):
  - pages: the browser serves every veyra:// page of the profile's request context with
    `<html data-finish="<finish>" data-fx-<param>="<value>" ...>` and `<link id="veyra-finish" href="/finish.css">`
    already in the HTML (`MarkHtmlFinish`, `app/core/ui_scheme.cc`; names checked, values clamped), so they paint in
    their finish from the first frame. `finish.css` (`ui/public/`, outside the page bundles) is served at the root of
    every veyra:// host and reads the parameters with `attr()`;
  - live switch: `ui/src/lib/theme.ts` sets `data-finish` and the `data-fx-*` attributes: the sidebar asks
    `settings.getTheme` again on every `settings.changed` about the finish or one of its parameters; internal pages with an event subscription on any `settings.changed` (`page-bridge.ts`
    re-dispatches it as a `veyra:settings` window event and the page asks `settings.getTheme` again), the others
    when they are shown again. `veyra://settings` restyles itself while a slider moves and stores the value about
    120 ms after the last move (and on release);
  - the native title strip, bookmarks bar and notice bar take the sidebar body's background color (`frame.colors`),
    which is the top of the finish's background, mixed with the mean of its grain layer if it has one
    (`ui/src/lib/panel.ts`);
  - the command palette gets it in its URL (`finish=`, `fx=`, [palette.md](palette.md)); palette commands
    `settings.finishMatte`, `settings.finishGlossy`, `settings.finishFrosted`, `settings.finishSatin`,
    `settings.finishPaper`, `settings.finishAurora`.
- **Link clicks** (TAB-015, `app/core/link_open_rules.h`, `app/core/veyra_window_links.cc`). Tabs (moved from Appearance -> Links in 0.2.9),
  "When you click a link": `new-tab` (default) opens the link in a new tab right after the current one (in its group;
  after the pinned tabs for a pinned tab) and switches to it; `same-tab` navigates in place; `other-sites` keeps links
  within the same site (registrable domain; the exact host for IP addresses and localhost) in the tab. Only a plain,
  trusted left click or Enter on a link in the top frame of an http(s) page that navigates the tab (no target, `_self`,
  `_top`, `_parent`; no `download` attribute), reported by the page's renderer watch at the press (a report that
  comes after the navigation started holds its request up to 150 ms) and matched with a link
  navigation that has a user gesture, is GET, http(s) and not a redirect; everything else keeps Chromium's behaviour
  (Ctrl/Cmd/Shift/middle clicks, `target=_blank`, forms, script navigations, reloads, back/forward, address bar,
  bookmarks, Veyra's own pages, iframes, fragments, SPA links, `javascript:` / `mailto:`). The new tab loads the URL
  without Referer or opener; a link tab that ends without a page (download, 204) closes again; closing a link tab
  returns to its opener unless the user switched tabs. Applies at once in all windows of the profile, private windows
  included; synced with the profile's settings (`settings` collection).
- **Search engine.** Moved to the search feature ([search.md](search.md)): `search.engine` is no longer on this
  allow-list (custom engines make the list dynamic); `veyra://settings` uses `search.*` commands for it.
- **Clear browsing data.** `cookies` deletes every cookie of the calling window's profile (`CefCookieManager::DeleteCookies`),
  `cache` clears the HTTP cache (`CefRequestContext::ClearHttpCache`). Other site data (local storage, IndexedDB,
  service workers) is not covered yet. History is cleared with `history.clearAll` / `history.deleteRange`.
  Either flag also leaves a marker (`<profile>/Veyra/clear-host-lists.pending`, PRIV-022): at the next start, before
  Chromium opens the profile, its hidden lists of visited sites are deleted in full (`app/core/profile_files.h`
  `ChromiumHostListFiles`: `Network/Network Persistent State`, `Network/Reporting and NEL`, `Network/TransportSecurity`,
  `DIPS`, `Shared Dictionary`, ...). `restartPending` is true when the marker was written. `cookies` also clears the
  HTTP auth logins (`ClearHttpAuthCredentials`).

## Commands the settings page uses from other features

`session.getStartup` / `session.setStartup`, `newtab.getConfig` / `newtab.setConfig`, `history.getSettings`,
`history.setRetention`, `history.addExcludedHost` / `history.removeExcludedHost`, `history.clearAll` /
`history.deleteRange`, `about.version`, and the `search.*` engine commands (lazy Search section). The page hides or disables a section when its commands fail, and refreshes
on `settings.changed`, `history.changed` and `newtab.changed`.

Page structure: one section at a time, chosen in the left navigation (a horizontal bar at narrow widths). The
sections are listed in `ui/src/pages/settings/sections.ts` (id, title, description, icon, lazily loaded component
and search entries); each is its own lazy chunk, and adding one is one entry there. Their rows share
`ui/src/pages/settings/settings.css`; preferences go through `prefs.svelte.ts`.

Deep links (UI-022): `veyra://settings/#<id>` opens a section (`profiles`, `appearance`, `search`, `default`,
`startup`, `newtab`, `privacy`, `shields`, `downloads`, `memory`, `ambient`, `sounds`, `updates`, `system`, `about`) or the section of a
setting and scrolls to it (`theme`, `finish`, `bookmarks-bar`, `link-click`, `search-engine`, `startup-mode`, `ntp-style`,
`history-retention`, `clear-history`, `clear-data`, `excluded-sites`, `third-party-cookies`, `site-settings`,
`referrer`, `webrtc`, `secure-dns`, `download-folder`, `download-ask`, `memory-sleep`, `system-gpu`, ...: the
`entries` of sections.ts) and highlights it. Unknown ids open the first section. Hash changes never reload or remount the page (`route.ts`).

The search field matches every typed word against a section's title and its entries' words, shows the matching
sections one under the other (rows of other entries hidden) and highlights the words (CSS Custom Highlight API).

`veyra://settings/site/` and `veyra://settings/site/<origin>` (PERM-003) are a second route of the same document
(`main.ts` switches between `Settings.svelte` and the lazy `Sites.svelte` on the path, with `history.pushState`; the
scheme handler serves `settings.html` and its assets for those paths). The page keeps one event subscription; each
route sets its listener with `api.onEvent`.

Errors: 400 bad arguments / unknown setting / invalid value, 403 not allowed for this page, 404 unknown command,
503 cookie store not available.
