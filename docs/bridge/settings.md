# settings bridge

The settings page (`veyra://settings/`) on top of the typed prefs store (`app/services/prefs/prefs.h`, values in
`<profile>/Veyra/prefs.db`). Code: `app/features/settings/` (validation in `core/settings_schema.h`). Requirements: UI-020, UI-022, THM-001,
HIS-003 (partial). Search engines, keywords and suggestions (`search.*` prefs) belong to the search feature:
[search.md](search.md).

| Command | Args | Reply | Callers |
|---|---|---|---|
| `settings.getAll` | `{}` | `{items: Pref[]}` | sidebar, `veyra://settings` |
| `settings.set` | `{key: string ≤ 128, value: boolean \| integer \| string}` | `{key, value}` (the stored value) | sidebar, `veyra://settings` |
| `settings.reset` | `{key: string ≤ 128}` | `{key, value}` (the default) | sidebar, `veyra://settings` |
| `settings.getTheme` | `{}` | `{theme: "system" \| "light" \| "dark"}` | sidebar, every internal page |
| `settings.clearBrowsingData` | `{cookies?: boolean, cache?: boolean}` (at least one true) | `{ok: true, cookiesDeleted?: number}` | sidebar, `veyra://settings` |

| Event | Data | When |
|---|---|---|
| `settings.changed` | `{key: string, value: boolean \| number \| string}` | after every effective change of any registered pref, whoever made it (`settings.set`/`reset` or `Prefs::Set`/`Reset` in C++). Setting the current value sends nothing. |

Types:

- `Pref = {key, value, default, type: "bool" | "int" | "string", editable: boolean, choices?: string[]}`: every key
  registered in the prefs store, sorted by key. `editable` keys are on the allow-list below; others are shown for
  information only (their own feature edits them). `choices` is present for enum keys.

## Allow-list (`settings.set` / `settings.reset`)

| Key | Type | Values | Default | Registered by |
|---|---|---|---|---|
| `appearance.theme` | string | `system`, `light`, `dark` | `system` (THM-001) | settings |
| `bookmarks.showBar` | boolean | | `false` (TB-004: the bookmarks bar above the page; also Ctrl/Cmd+Shift+B) | bookmarks |
| `downloads.directory` | string | `""` (OS default) or an absolute folder path ≤ 1024 bytes: `C:\…`, `\\server\share\…` or `/…`; no control characters, no `..` component; trailing separators removed | `""` | downloads |
| `downloads.askWhere` | boolean | | (downloads) | downloads |

Any other key, or a listed key that no feature registered, fails with 400 `unknown setting`. A value of the wrong
JSON type or outside the choices fails with 400 and a message such as `appearance.theme: not one of the choices`.
JSON numbers must be integers.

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
- **Search engine.** Moved to the search feature ([search.md](search.md)): `search.engine` is no longer on this
  allow-list (custom engines make the list dynamic); `veyra://settings` uses `search.*` commands for it.
- **Clear browsing data.** `cookies` deletes every cookie of the calling window's profile (`CefCookieManager::DeleteCookies`),
  `cache` clears the HTTP cache (`CefRequestContext::ClearHttpCache`). Other site data (local storage, IndexedDB,
  service workers) is not covered yet. History is cleared with `history.clearAll` / `history.deleteRange`.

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
`startup`, `newtab`, `privacy`, `shields`, `downloads`, `memory`, `updates`, `system`, `about`) or the section of a
setting and scrolls to it (`theme`, `bookmarks-bar`, `search-engine`, `startup-mode`, `ntp-style`,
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
