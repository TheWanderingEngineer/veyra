# shields bridge

Feature: `app/features/shields/` (SHLD-001..SHLD-005, SHLD-008, SHLD-011, PRIV-011, PRIV-012, PRIV-013,
PRIV-017, PRIV-018, INC-007). The engine is Brave's adblock-rust (ADR-0005) behind a C ABI
(`app/services/shields/rust/`), wrapped by the CEF-free service `app/services/shields/`. The feature is the
`CefResourceRequestHandler` of every window (`Feature::GetResourceRequestHandler`).

Callers: the sidebar (`veyra://ui/`) may call everything; `veyra://settings/` may call `shields.getSettings`,
`shields.setSettings`, `shields.setList`, `shields.updateLists`, `shields.setSiteList`, `shields.setSite` (with
`host`), `shields.export`, `shields.import`, `shields.addList`, `shields.removeList`, `shields.refreshList` and
`shields.setPopups` and `shields.setFingerprint` (with `host`).

| Command | Args | Reply | Callers |
|---|---|---|---|
| `shields.get` | `{tabId?: number}` (default: the caller window's active tab) | `TabShields` | sidebar |
| `shields.setSite` | `{tabId?: number, host?: string, enabled?: boolean, level?: SiteLevel}` | `TabShields` when called for a tab, else `Settings` | sidebar, settings (`host` only) |
| `shields.getSettings` | `{}` | `Settings` | sidebar, settings |
| `shields.setSettings` | `{level?: Level, stripTrackingParams?: boolean, gpc?: boolean, autoUpdate?: boolean, fingerprinting?: "standard" \| "off"}` | `Settings` | sidebar, settings |
| `shields.setList` | `{id: string, enabled: boolean}` | `Settings` | sidebar, settings |
| `shields.updateLists` | `{}` | `{ok: true}`; progress arrives as `shields.settingsChanged` | sidebar, settings |
| `shields.setSiteList` | `{list: "allow" \| "block", hosts: string[]}` (≤ 5000 entries, replaces the list) | `Settings` plus `rejected: string[]` (entries that are not host names) | sidebar, settings |
| `shields.export` | `{}` | `{text: string}` (JSON, see below) | sidebar, settings |
| `shields.import` | `{text: string}` (≤ 1 MB) | `Settings` plus `imported: {allow, block, sites}` counts; 400 if the text is not an export | sidebar, settings |
| `shields.startPicker` | `{tabId?: number}` (default: the caller window's active tab) | `{ok: true}`; 403 private window, 404 no tab, 409 not available (not a web page, Shields off, page not loaded) | sidebar |
| `shields.getRules` | `{}` | `Rules` | sidebar, settings |
| `shields.validateRules` | `{text: string}` (≤ 128 KB) | `{errors: RuleError[]}` | sidebar, settings |
| `shields.setCustomRules` | `{text: string}` (≤ 128 KB, replaces the custom rules; invalid lines are kept and ignored) | `Rules`; 403 from private windows | sidebar, settings |
| `shields.removePickerRule` | `{rule: string}` (a `pickerRules[].rule`) | `Rules`; open tabs of the site show the element again at once; 404 unknown rule, 403 private | sidebar, settings |
| `shields.addList` | `{url: string}` (https; ≤ 2048 chars) | `Settings` plus `added: string` (the new `UserList.id`); the download starts at once (progress: `shields.settingsChanged`). 400 not an https address, 409 already added or 20 lists, 403 private | sidebar, settings |
| `shields.removeList` | `{id: string}` (a `UserList.id`) | `Settings`; 404 unknown | sidebar, settings |
| `shields.refreshList` | `{id: string}` | `Settings`; downloads that list now (conditional request) | sidebar, settings |
| `shields.setPopups` | `{tabId?: number, host?: string, allow: boolean}` | `TabShields` for a tab, else `Settings`; SEC-023 "Allow on this site" (`allow: false` also removes parent domains that cover the site); 403 private | sidebar, settings (`host` only) |
| `shields.setFingerprint` | `{tabId?: number, host?: string, protect: boolean}` | `TabShields` for a tab, else `Settings`; PRIV-018 per-site fingerprint protection (`protect: false` adds the site to `fingerprintAllow`, `protect: true` removes it and parent domains that cover it); reload to apply; 403 private | sidebar, settings (`host` only) |
| `shields.testPerf` | `{tabId?: number}` | `{perf: string}` (the content agent's last timing report, JSON; asks the tab for a new one) | test builds only |
| `shields.testPopups` | `{clear?: boolean}` | `{decisions: {tabId, url, reason, blocked}[]}` (the last 50 pop-up decisions) | test builds only |

`shields.setSite`: `enabled: false` turns Shields off for the site (adds it to the allowlist), `enabled: true`
removes it from the allowlist. `level: "default"` removes the per-site level. Without `tabId` and `host`, the
caller window's active tab is used. A tab whose page is not `http(s)` gets 409. Changes made from a **private
window** (or for a private tab) are kept in memory only and are forgotten with the last private window
(INC-001); they never change the normal profile's lists.

| Event | Data | When |
|---|---|---|
| `shields.changed` | `TabShields` (at least `{tabId, blocked, host, siteEnabled, level}`) | the blocked count of a tab changed (at most 4 per second per tab, the last change always arrives), a tab navigated to another page (count reset to 0), or the site's settings changed |
| `shields.settingsChanged` | `Settings` | any setting, list state (update started/finished/failed) or site list changed |
| `shields.rulesChanged` | `Rules` | an element was hidden with the picker, a picked rule was removed, or the custom rules changed |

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
  popups: number,          // SEC-023: pop-ups / new tabs blocked on this page (also counted in blocked)
  popupsAllowed: boolean,  // the pop-up guard is off for this site ("Allow on this site")
  fingerprint: number,     // PRIV-018 panel switch: 0 none (setting Off / not a web page), 1 protected, 2 site excepted
  fingerprintOn: boolean,  // protection applies to this site now (setting on, Shields not off for it, no exception)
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
  userLists: UserList[],          // SHLD-002: lists the user added by address (≤ maxUserLists)
  maxUserLists: number,           // 20
  popupAllow?: string[],          // SEC-023: sites that may open pop-ups (pref shields.popupAllow)
  fingerprinting?: "standard" | "off", // PRIV-018, default "standard" (pref shields.fingerprinting)
  fingerprintAllow?: string[],    // PRIV-018: sites with fingerprint protection off (pref shields.fingerprintAllow)
}

UserList = {
  id: string,                     // 'user-' + 16 hex digits (a hash of the address)
  url: string,
  title: string,                  // the list's "! Title:" ('' if none)
  enabled: boolean,
  updated: number,                // ms of the active copy's download (0: not downloaded yet)
  rules: number,                  // rule lines of the active copy
  status: 'ok' | 'updating' | 'error',
  error: string,                  // last download error ('' if none); the last good copy stays in use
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

Rules = {                         // SHLD-007
  customRules: string,            // the user's own rules (pref shields.customRules), one per line
  errors: RuleError[],            // lines of customRules the engine ignores (≤ 200)
  pickerRules: {rule: string, site: string, selector: string}[],  // "<site>##<selector>" from the picker
  maxCustomBytes: number,         // 131072
}

RuleError = { line: number /* 1-based */, text: string, message: string }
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
- **Scriptlets (SHLD-006):** `##+js(...)` rules run Veyra's own scriptlet library
  (`app/services/shields/rust/js/`, no uBO/AdGuard code). The lists' scriptlet rules travel to each renderer
  with the tab (CEF `extra_info`, zstd) and run when a frame's JavaScript context is created: in the page's main
  world, in every frame, before any page script. Trusted scriptlets (`trusted-*`) only from the uBlock Origin
  lists, never from custom rules. The agent's first message ("hello") carries the generations of the policy and
  the scriptlet data the frame ran with, and a hash of the custom `+js` rules. A renderer that started with older
  data is updated by process messages (a renderer never goes back to an older policy, even when CEF hands it the
  tab's original `extra_info` again for a later document); a frame that ran with the wrong on/off decision, or a
  main frame that missed list or custom scriptlets naming its host, is loaded once more (at most once per URL per
  30 s).
- **Custom rules:** `shields.customRules` holds uBO/ABP lines of the user's own (≤ 128 KB): network, cosmetic,
  procedural and untrusted `+js` rules. `@@` exceptions beat the lists' rules (their own small engine, checked
  before the lists).
- **Cosmetic filtering (v2):** a content agent in every frame applies hide selectors (one constructed
  stylesheet), procedural filters (`:has-text`, `:upward`, `:xpath`, `:matches-css`, `:matches-attr`,
  `:matches-path`, `:min-text-length`, `:has`) and actions (`:style`, `:remove`, `:remove-attr`,
  `:remove-class`), and asks the browser about the classes and ids it sees (generic `##.class` / `###id`
  rules) as the page changes (throttled mutation observer, ≤ 50 ms of procedural work per batch).
- **Network options:** `$redirect` / `$redirect-rule` (Veyra's own resources: noop scripts, GPT, IMA, analytics,
  VAST/VMAP stubs, ...), `$removeparam` (subresources and the main-frame URL). `$csp` and `$header` are parsed
  but not applied (CEF cannot rewrite response headers without proxying the response).
- **Element picker (SHLD-007):** "Hide element…" in the page's context menu or the Shields panel. The page never
  sees the picker's mouse and keyboard events (the agent's capture listeners run first); its UI lives in a closed
  shadow root. Hide stores `<site>##<selector>` in the pref `shields.pickerRules` (≤ 64 KB); the browser checks
  the selector and the site itself, never trusting the page.
  After Hide, the agent shows a translucent striped placeholder where the element was with a "Hidden · Undo"
  chip for about 4.5 s (hover or focus keeps it; Esc dismisses; no animation with reduced motion; the chip sits at
  the element's inline end, so on the left in RTL pages). Undo (focused, so Enter works) shows the element at once
  and sends `{t: 'undoPick', selector}`; the browser removes the rule only if it is the one this tab's picker just
  added (≤ 60 s, same site, main frame).
- **Pop-up guard (SEC-023, `core/popup_guard.h`).** Veyra cancels every native pop-up and opens allowed ones as
  tabs; before that the guard decides. Blocked: `$popup` list / custom rules (kept as document rules in an engine
  of their own: adblock-rust drops them); about:blank / javascript: targets; no user gesture; more than one tab
  per click; clicks on an invisible full-page overlay; a link whose address changed between press and click to
  another site (the original link opens instead); script pop-ups to another site from a page-wide click handler
  (window / document / html / body), from a click on plain page content, or from an ad iframe nobody clicked.
  Allowed: the link the user clicked, middle / Ctrl / Cmd clicks, the site's own button handlers, known sign-in,
  payment and share pages. A tab-under (the page sends itself to another site within 1.5 s of a pop-up, not to
  the link clicked) is cancelled. The content agent reports presses and clicks (`click`), `window.open` /
  scripted link clicks (`open`) and defuses invisible click-catchers (an invisible iframe or link to another site
  over ≥ 30% of the page: the click is swallowed and the overlay gets `pointer-events: none`; other invisible
  layers only after the browser blocked a pop-up they caused). Each blocked pop-up counts in `blocked` and
  `popups`. `shields.setPopups` turns the guard off per site (pref `shields.popupAllow`, synced); reload to apply
  to open pages. The scriptlet `veyra-defuse-overlays.js` (`defuse-overlays.js`) does the same for lists.
- **Fingerprint protection (PRIV-018, `core/fingerprint.h`, `fingerprint_renderer.cc`).** Brave-style "farbling":
  the browser makes a random 32-byte session key at start (one for the profile, one for private windows, made new
  when the last private window closes; never stored) and sends it with the renderer policy (`fp`, `fpKey`,
  `fpAllow`). Each frame's seed is SipHash(key, eTLD+1 of the top-level page), so iframes of any origin use the
  top site's values. At `OnLoadStart` (before any page script, every frame, about:blank / srcdoc / data: / blob:
  included) native CEF functions replace: canvas `toDataURL` / `toBlob` / 2D `getImageData`, `OffscreenCanvas`
  `convertToBlob` / its 2D `getImageData` (a noised copy is read; the canvas itself is untouched), WebGL / WebGL2
  `readPixels` (RGBA / UNSIGNED_BYTE) and `getParameter` (UNMASKED_VENDOR / UNMASKED_RENDERER generalized to the
  GPU maker, e.g. "ANGLE (NVIDIA, NVIDIA Graphics Direct3D11 vs_5_0 ps_5_0, D3D11)"), `AudioBuffer`
  `getChannelData` / `copyFromChannel` and the four `AnalyserNode` get*Data methods, `navigator.hardwareConcurrency`
  (2/4/6/8, never above the real count) and `deviceMemory` (4 or 8, never above the real value; below 4 unchanged), and the
  `BatteryManager` getters (a desktop on mains: charging, level 1). Noise: the low bit of a colour channel of
  about 8 + pixels/2048 opaque pixels (never alpha), audio samples scaled by 1 ± 2^-20, analyser bytes ±1; the
  noise depends on the seed and on the content, so re-reading the same content gives the same values. Applies when
  `shields.fingerprinting` is not "off", Shields are not off for the site, and the site is not in
  `shields.fingerprintAllow`; independent of the Shields level. The decision reaches the browser in the agent's
  hello (arg 4); a renderer that started on stale data is reloaded once. Install failures keep the original
  functions (test builds log `FPTEST`). Cost (Windows, measured by `tests/privacy/fingerprint_e2e`): each replaced call
  crosses into native code and back, about 6 µs (a WebGL `getParameter` 6 µs instead of 0.14 µs); a 1000×1000
  `getImageData` 3.1 ms instead of 2.4 ms. Gaps (workers, worklets, fonts): `docs/KNOWN_GAPS.md`.
- **Lists added by address (SHLD-002).** `shields.addList` takes an https address (redirects are not followed:
  the error names the new address). Only that address is fetched, at once and then with the daily update
  (ETag / If-Modified-Since); ≤ 10 MB and ≤ 300,000 rules, ≥ 1 rule; a failed download keeps the last good copy.
  They join the standard engine (all levels except off). Process-wide like the built-in lists; the list of
  addresses (with on/off) is mirrored to the pref `shields.userLists` and so syncs; a device with none adopts the
  synced ones at start or when they change.
- **Sync (SHLD-010):** `shields.customRules`, `shields.pickerRules`, `shields.userLists`, `shields.popupAllow`,
  `shields.fingerprinting`, `shields.fingerprintAllow` and the level prefs sync with the other settings (the
  `shields.` prefix); the per-site lists in `shields.db` do not
  sync yet.
- **Switches (tests):** `--veyra-shields-test[=keep]` runs the offline end-to-end check
  (`tests/shields/shields_e2e.ps1`); `--veyra-shields-no-update` disables automatic list updates;
  `--veyra-test-shields-rules=<file>` adds rules to the standard engine (`tests/shields/shields_v2_e2e.ps1`);
  `--veyra-test-shields-http-lists` (test builds) lets `shields.addList` take http:// addresses for a local list
  server (`tests/shields/shields_v3_e2e.ps1`).
