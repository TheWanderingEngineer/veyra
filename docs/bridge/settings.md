# settings bridge

The settings page (`veyra://settings/`) on top of the typed prefs store (`app/services/prefs/prefs.h`, values in
`<profile>/Veyra/prefs.db`). Code: `app/features/settings/` (validation and the engine list in
`core/settings_schema.h`). Requirements: UI-020, UI-022, THM-001, OMN-005, HIS-003 (partial).

| Command | Args | Reply | Callers |
|---|---|---|---|
| `settings.getAll` | `{}` | `{items: Pref[], searchEngines: Engine[]}` | sidebar, `veyra://settings` |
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
- `Engine = {id, name, template}`: the built-in search engines in display order; `template` contains `{q}`.

## Allow-list (`settings.set` / `settings.reset`)

| Key | Type | Values | Default | Registered by |
|---|---|---|---|---|
| `appearance.theme` | string | `system`, `light`, `dark` | `system` (THM-001) | settings |
| `search.engine` | string | `brave`, `duckduckgo`, `startpage`, `ecosia`, `google`, `bing` | `brave` (OMN-005, decision Q-06) | settings |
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
- **Search engine.** Address-bar searches, `nav.go` from internal pages (new tab page search box), `tabs.new` and
  `--veyra-start-url` resolve text with the selected engine's template of the window's profile
  (`FeatureHost::SetSearchTemplate`), live.
- **Clear browsing data.** `cookies` deletes every cookie of the calling window's profile (`CefCookieManager::DeleteCookies`),
  `cache` clears the HTTP cache (`CefRequestContext::ClearHttpCache`). Other site data (local storage, IndexedDB,
  service workers) is not covered yet. History is cleared with `history.clearAll` / `history.deleteRange`.

## Commands the settings page uses from other features

`session.getStartup` / `session.setStartup`, `newtab.getConfig` / `newtab.setConfig`, `history.getSettings`,
`history.setRetention`, `history.addExcludedHost` / `history.removeExcludedHost`, `history.clearAll` /
`history.deleteRange`, `about.version`. The page hides or disables a section when its commands fail, and refreshes
on `settings.changed`, `history.changed` and `newtab.changed`.

Deep links (UI-022): `veyra://settings/#<id>` scrolls to a section (`appearance`, `search`, `startup`, `newtab`,
`privacy`, `downloads`, `about`) or a setting (`theme`, `search-engine`, `startup-mode`, `history-retention`,
`clear-history`, `clear-data`, `excluded-sites`, `third-party-cookies`, `site-settings`, `referrer`, `webrtc`,
`secure-dns`, `download-folder`, `download-ask`, ...) and highlights it.

The "Privacy and security" section's rows are a lazy chunk (`PrivacySection.svelte`: history, clear data, and the
privacy feature's settings, `docs/bridge/privacy.md`). `veyra://settings/site/` and `veyra://settings/site/<origin>`
(PERM-003) are a second route of the same document (`main.ts` switches between `Settings.svelte` and the lazy
`Sites.svelte` on the path, with `history.pushState`; the scheme handler serves `settings.html` and its assets for
those paths). The page keeps one event subscription; each route sets its listener with `api.onEvent`.

Errors: 400 bad arguments / unknown setting / invalid value, 403 not allowed for this page, 404 unknown command,
503 cookie store not available.
