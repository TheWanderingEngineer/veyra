# shields bridge

Feature: `app/features/shields/` (SHLD-001..SHLD-005, SHLD-008, SHLD-011, PRIV-011, PRIV-012, PRIV-013,
PRIV-017, INC-007). The engine is Brave's adblock-rust (ADR-0005) behind a C ABI
(`app/services/shields/rust/`), wrapped by the CEF-free service `app/services/shields/`. The feature is the
`CefResourceRequestHandler` of every window (`Feature::GetResourceRequestHandler`).

Callers: the sidebar (`veyra://ui/`) may call everything; `veyra://settings/` may call `shields.getSettings`,
`shields.setSettings`, `shields.setList`, `shields.updateLists`, `shields.setSiteList`, `shields.setSite` (with
`host`), `shields.export` and `shields.import`.

| Command | Args | Reply | Callers |
|---|---|---|---|
| `shields.get` | `{tabId?: number}` (default: the caller window's active tab) | `TabShields` | sidebar |
| `shields.setSite` | `{tabId?: number, host?: string, enabled?: boolean, level?: SiteLevel}` | `TabShields` when called for a tab, else `Settings` | sidebar, settings (`host` only) |
| `shields.getSettings` | `{}` | `Settings` | sidebar, settings |
| `shields.setSettings` | `{level?: Level, stripTrackingParams?: boolean, gpc?: boolean, autoUpdate?: boolean}` | `Settings` | sidebar, settings |
| `shields.setList` | `{id: string, enabled: boolean}` | `Settings` | sidebar, settings |
| `shields.updateLists` | `{}` | `{ok: true}`; progress arrives as `shields.settingsChanged` | sidebar, settings |
| `shields.setSiteList` | `{list: "allow" \| "block", hosts: string[]}` (≤ 5000 entries, replaces the list) | `Settings` plus `rejected: string[]` (entries that are not host names) | sidebar, settings |
| `shields.export` | `{}` | `{text: string}` (JSON, see below) | sidebar, settings |
| `shields.import` | `{text: string}` (≤ 1 MB) | `Settings` plus `imported: {allow, block, sites}` counts; 400 if the text is not an export | sidebar, settings |

`shields.setSite`: `enabled: false` turns Shields off for the site (adds it to the allowlist), `enabled: true`
removes it from the allowlist. `level: "default"` removes the per-site level. Without `tabId` and `host`, the
caller window's active tab is used. A tab whose page is not `http(s)` gets 409. Changes made from a **private
window** (or for a private tab) are kept in memory only and are forgotten with the last private window
(INC-001); they never change the normal profile's lists.

| Event | Data | When |
|---|---|---|
| `shields.changed` | `TabShields` (at least `{tabId, blocked, host, siteEnabled, level}`) | the blocked count of a tab changed (at most 4 per second per tab, the last change always arrives), a tab navigated to another page (count reset to 0), or the site's settings changed |
| `shields.settingsChanged` | `Settings` | any setting, list state (update started/finished/failed) or site list changed |

Types:

```ts
Level = 'off' | 'standard' | 'aggressive'
SiteLevel = 'default' | 'standard' | 'aggressive'

TabShields = {
  tabId: number,
  host: string,            // site key: the page host without a leading "www." ("" for non-web pages)
  applicable: boolean,     // false for veyra://, chrome://, file:, data: ... pages (Shields do not apply)
  blocked: number,         // requests blocked in this tab since its last main-frame navigation
  siteEnabled: boolean,    // false: Shields are off for this site (allowlist)
  siteLevel: SiteLevel,    // the per-site level ('default': follows the global level)
  level: Level,            // effective level for this tab ('off' when siteEnabled is false)
  globalLevel: Level,
  private: boolean,        // private window: at least 'standard' (INC-007), site changes memory-only
}

Settings = {
  level: Level,                   // global level, default 'standard'
  stripTrackingParams: boolean,   // PRIV-012, default true
  gpc: boolean,                   // PRIV-013, default true
  autoUpdate: boolean,            // SHLD-003, default true (applies to every profile: the lists are shared)
  updating: boolean,              // a list update is running
  lastCheck: number,              // ms since epoch of the last completed update check (0: never)
  lists: List[],
  allowlist: string[],            // sites with Shields off (sorted)
  blocklist: string[],            // hosts always blocked (sorted); subdomains included
  siteLevels: {host: string, level: 'standard' | 'aggressive'}[],
}

List = {
  id: string,                     // 'easylist', 'easyprivacy', 'ubo-filters', ...
  name: string,
  homepage: string,
  license: string,
  level: 'standard' | 'aggressive', // the lowest level that uses the list
  enabled: boolean,
  source: 'bundled' | 'downloaded',
  updated: number,                // ms: when the active copy was downloaded; for the bundled snapshot its date
  status: 'ok' | 'updating' | 'error',
  error: string,                  // last update error ('' if none); the last good copy stays in use
}
```

Export format (also accepted by `shields.import`; unknown keys are ignored, entries are validated like
`shields.setSiteList`; import merges into the existing lists):

```json
{"format": "veyra-shields", "version": 1, "allowlist": ["example.com"], "blocklist": ["tracker.example"],
 "siteLevels": [{"host": "news.example", "level": "aggressive"}]}
```

## Behaviour

See ADR-0005 and `app/features/shields/shields_feature.h` for the full description. In short:

- **Levels (SHLD-005).** `off`: nothing is blocked, no cosmetic filtering, no parameter stripping. `standard`
  (default): the standard lists; third-party requests matching a blocking rule are cancelled, first-party
  requests only for `$important` rules and the custom blocklist; cosmetic filtering (hostname-specific and
  generic non-class/id hide rules, cookie banners). `aggressive`: also first-party requests and the annoyance
  list (Fanboy's Annoyance List).
- **Never blocked:** the main-frame document of a tab (v1), the sidebar and internal pages, requests of pages
  whose site has Shields off.
- **Private windows (INC-007):** the effective level is at least `standard` even if the global level is
  `off`; an explicit per-site "off" (made in that private session or in the normal profile) still applies.
- **Counts** are per tab and reset on every main-frame navigation; they are never stored.
- **Tracking parameters (PRIV-012)** are removed from main-frame navigations unless Shields are off for the
  destination site or `stripTrackingParams` is false.
- **GPC (PRIV-013):** `Sec-GPC: 1` on every request of every tab while `gpc` is true, and
  `navigator.globalPrivacyControl === true` in new renderer processes (see ADR-0005 for the limits).
- **Lists** are shared by every profile (one engine in memory, SHLD-008): `shields.setList` and `autoUpdate`
  change them for all profiles. Their state lives in `<user data>/Shields/state.tsv`.
- **Storage:** prefs `shields.level`, `shields.stripTrackingParams`, `shields.gpc` (in `host.Prefs()`, not on the
  `settings.set` allow-list: change them with `shields.setSettings`); `<profile>/Veyra/shields.db` for the
  allowlist, blocklist and per-site levels. `setSiteList` and `import` are refused (403) from private windows.
- **Switches (tests):** `--veyra-shields-test[=keep]` runs the offline end-to-end check
  (`tests/shields/shields_e2e.ps1`); `--veyra-shields-no-update` disables automatic list updates.
