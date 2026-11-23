# privacy bridge

Feature: `app/features/privacy/` (PRIV-010, PRIV-014, PRIV-015, SEC-022, SEC-023, SEC-024, PERM-003, PERM-006,
PERM-007, INC-007). CEF-free logic in `core/` (site/origin keys and cookie exception patterns `site_keys.h`, referrer
capping, pref values, external-protocol policy and permission names `privacy_policy.h`, secure DNS `secure_dns.h`;
unit tests `tests/unit/privacy_*_test.cc`). The feature's `CefResourceRequestHandler`
(`privacy_request_handler.h`) is chained with Shields' (`CombineResourceRequestHandlers`, `app/features/feature.h`).

UI: the "Privacy and security" section of `veyra://settings/` (`ui/src/pages/settings/PrivacySection.svelte`, lazy)
and the site settings route `veyra://settings/site/` (all sites, default permissions) and
`veyra://settings/site/<origin>` (one site; `Sites.svelte`, lazy). The route is part of the settings document: the
scheme handler serves `settings.html` for `/site/...` and the shared assets below it
(`InternalPageFile`, `app/core/internal_pages.cc`); the page switches routes with `history.pushState` (pages cannot
navigate to `veyra://` URLs). Data layer: `ui/src/pages/settings/privacyApi.ts`.

Callers: the sidebar may call every command; `veyra://settings/` every command except `privacy.openSiteSettings`.
**Private windows:** the site commands (`listSites`, `getSite`, `setSitePermission`, `setSiteCookies`, `resetSite`,
`clearSiteData`, `clearAllSiteData`, `setDefault`) answer 403 for a caller in a private window: they read and change
the normal profile's data (INC-001). `getSettings` / `setSettings` / `setDns` work there (profile-wide settings).

| Command | Args | Reply |
|---|---|---|
| `privacy.getSettings` | `{}` | `Settings` |
| `privacy.setSettings` | `{blockThirdPartyCookies?: boolean, referrerPolicy?: 'chromium' \| 'trim' \| 'strict', webrtcPolicy?: 'default' \| 'public-only' \| 'proxy-only'}` (at least one) | `Settings` |
| `privacy.setDns` | `{mode: 'off' \| 'automatic' \| 'secure', provider?: string, custom?: string ≤ 512}`; `provider` required for `secure` (`cloudflare`, `quad9`, `mullvad`, `nextdns` with `custom` = configuration ID, `custom` with `custom` = https URI template) | `Settings`; 400 invalid provider/template, 409 managed by policy |
| `privacy.listSites` | `{}` | `{sites: SiteSummary[], totalCookies: number}` |
| `privacy.getSite` | `{origin: string ≤ 2048}` (`https://example.com`, `http://127.0.0.1:8080`, or a host: https assumed) | `SiteDetails` |
| `privacy.setSitePermission` | `{origin, name: Permission, value: 'default' \| 'allow' \| 'block' \| 'ask'}` (`ask` only where `canAsk`) | `{name, value, effective}` |
| `privacy.setSiteCookies` | `{site: host or URL, rule: CookieRule}` | `{site, rule}` |
| `privacy.resetSite` | `{origin}` | `{ok: true}`: every permission of the origin back to default, the site's cookie rule removed |
| `privacy.clearSiteData` | `{origin}` | `{cookiesDeleted, storageCleared}`: cookies of the site key, storage of `<origin>`, `https://site`, `http://site` (+ `www.`) |
| `privacy.clearAllSiteData` | `{}` | `{cookiesDeleted}`: every cookie of the profile, storage of every origin derived from them |
| `privacy.getDefaults` | `{}` | `{permissions: {name, value, canAsk}[]}` |
| `privacy.setDefault` | `{name: Permission, value: 'allow' \| 'block' \| 'ask'}` | `{name, value}` |
| `privacy.openSiteSettings` | `{tabId?: number}` (default: the caller window's active tab) | `{ok: true}`; opens `veyra://settings/site/<origin of the tab>` in a new tab; 409 not a web page. Sidebar only: an entry point for a future site-info button |

| Event | Data | When |
|---|---|---|
| `privacy.changed` | `{what: 'settings' \| 'sites'}` | a privacy setting, secure DNS, a site permission, cookie rule, default or site data changed |

Types:

```ts
Settings = {
  blockThirdPartyCookies: boolean,        // PRIV-010, default true
  referrerPolicy: 'chromium' | 'trim' | 'strict',          // PRIV-014, default 'trim'
  webrtcPolicy: 'default' | 'public-only' | 'proxy-only',  // PRIV-015, default 'public-only'
  referrerPolicies: string[], webrtcPolicies: string[],
  thirdPartyAllowed: string[],            // sites with the cookie rule 'allow'
  dns: { mode: 'off' | 'automatic' | 'secure', provider: string /* '' = none */, custom: string, editable: boolean },
  dnsProviders: { id, name, template }[],
}
SiteSummary = { site, origin /* to open its page */, cookies: number, cookieRule: CookieRule, permissions: number }
SiteDetails = {
  origin, site,
  permissions: { name, value /* 'default' = no exception */, effective, default /* global default */, canAsk }[],
  cookieRule: CookieRule, thirdPartyCookiesBlocked: boolean,
  cookies: { name, domain, path, size /* value length */, secure, httpOnly, session, expires /* ms, 0 */, sameSite }[],  // ≤ 500, no values
  cookieCount: number,
  storageUsage: number,                   // bytes of quota-managed storage of the origin, -1 unknown
}
Permission = 'location' | 'camera' | 'microphone' | 'notifications' | 'clipboard' | 'automaticDownloads' | 'popups' | 'javascript' | 'images' | 'sound' | 'autoplay'
CookieRule = 'default' | 'allow' /* third-party cookies allowed while on this site */ | 'session' /* cleared when Veyra closes */ | 'block'
```

## Behavior

- **Third-party cookies (PRIV-010, PERM-006).** Chromium's own blocking: the feature writes
  `profile.cookie_controls_mode = 1` (block) or `2` (Chromium's default: block in incognito only) on the profile's
  request context at startup and on change; Veyra's pref `privacy.blockThirdPartyCookies` is the source of truth.
  Storage partitioning and CHIPS are left as Chromium ships them (on). Private windows: always blocked
  (`veyra_window.cc`, INC-007). Cookie rules are Chromium cookie exceptions in
  `profile.content_settings.exceptions.cookies` written through `SetPreference` (Chromium's pref provider reloads the
  dictionary on change): `allow` = `"*,[*.]site"` ALLOW (top-level site; CEF's `SetContentSetting` can only write the
  default scope, which keys the embedded site instead), `session` / `block` = `"[*.]site,*"` SESSION_ONLY / BLOCK. IP
  literals have no `[*.]`. Other exceptions in the dictionary (Chromium's own) are kept unchanged.
- **Referrer (PRIV-014).** Chromium's default policy is strict-origin-when-cross-origin, but a page may loosen it.
  `trim` (default): every request whose referrer has another origin carries at most `<origin>/`, nothing on an
  https→http downgrade, and the request's policy is tightened so a later cross-origin redirect cannot leak more;
  `strict`: no referrer for other origins (policy same-origin); `chromium`: unchanged. In `PrivacyRequestHandler::
  OnBeforeResourceLoad` (`CefRequest::SetReferrer`), for main frames, subframes and subresources of every tab,
  private ones included.
- **WebRTC (PRIV-015).** `webrtc.ip_handling_policy` on the profile context: `public-only` →
  `default_public_interface_only` (default; no local addresses even after camera/mic permission, where Chromium's
  mDNS hiding is switched off), `default` → `default` (mDNS names), `proxy-only` → `disable_non_proxied_udp`.
  Private windows read the Default profile's value (Chromium reads incognito prefs through).
- **Secure DNS (SEC-022).** Chromium's `dns_over_https.mode` / `dns_over_https.templates` in Local State (global
  preference manager), so the setting is installation-wide. Default: Chromium's `automatic` (see
  `docs/NETWORK_ENDPOINTS.md` R12 for why). Templates are validated (`ValidateDohTemplate`: https, a host name, a
  path, only `{?dns}`) before they are stored; off/automatic clear the templates.
- **Site permissions (PERM-003, SEC-023).** `CefRequestContext::GetContentSetting` / `SetContentSetting` with the
  origin as requesting and top-level URL (Chromium's default scope for each type); `value` is `default` unless an
  exception in `profile.content_settings.exceptions.<type>` matches the origin. Pop-ups: Chromium's blocker (default
  block) stays in charge; Veyra's `OnBeforePopup` only runs for pop-ups Chromium allowed (it opens them as tabs).
- **Autoplay (MED-005).** Permission `autoplay` (`allow` | `block`, no `ask`). Chromium decides autoplay per tab
  from the main frame URL when a navigation commits: `media.autoplay_allowed` (true) or a matching
  ContentSettingsPattern in `media.autoplay_whitelist` (the enterprise AutoplayAllowed / AutoplayAllowlist prefs,
  read whether or not a policy manages them) gives it "no user gesture required"; otherwise Chromium's default
  "document user activation required" applies: audible playback waits until the user interacted with the page (or a
  same-site page it came from), muted videos may autoplay. Veyra disables `MediaEngagementBypassAutoplayPolicies`,
  so frequently played sites do not earn autoplay with sound (Chromium also allows it where the site has camera or
  microphone access). Storage: the default is the Veyra pref `privacy.autoplayDefault` (`block`, mirrored into the
  AUTOPLAY content setting default); per-site rules are AUTOPLAY content setting exceptions (Chromium does not act on
  them; they persist, list and reset like other permissions). Veyra writes `media.autoplay_allowed` from the default
  and `media.autoplay_whitelist` from the `allow` exceptions at startup, after each change and when Chromium reports
  an AUTOPLAY change (setting observer). A changed rule applies from the site's next navigation. **`block` means
  Chromium's default rule for the site** (sound needs an interaction, muted autoplay still plays): Chromium has no
  per-site deny list or "no autoplay at all" mode, so a site's `block` cannot take effect while the default is
  `allow`; `getSite` then reports `effective: "allow"`. The policy is a per-tab web preference, so by
  Chromium's code an allowed site's cross-site frames may autoplay too (not tested). Private windows read the Default profile's rules.
- **External protocols (SEC-024).** `PrivacyRequestHandler::OnProtocolExecution`: browser-internal, file, script and
  abused Windows schemes (`search-ms`, `ms-msdt`, `ms-officecmd`, `ms-appinstaller`, ...) are never launched; other
  schemes go to Chromium's "Open <app>?" dialog with "always allow this site" (it also refuses repeated launches
  without a user gesture and launches from sandboxed frames); `mailto:`, `news:`, `snews:` (which Chromium launches
  without asking) get Veyra's own confirmation (a native Yes/No box on its own thread, default No) before
  `ShellExecuteW`. Requests without a tab never launch. Only the scheme is logged.
- **Site data (PERM-007).** Cookies from `CefCookieManager::VisitAllCookies`, grouped by cookie domain without a
  leading `.` / `www.` (no public-suffix list outside Chromium: subdomains are separate rows); deleting uses the
  visitor's delete flag. Storage: DevTools protocol on a normal tab of the profile (the calling tab when possible,
  `CefBrowserHost::ExecuteDevToolsMethod`): `Storage.getUsageAndQuota` (IndexedDB, Cache Storage, service workers,
  file systems; not the HTTP cache) and `Storage.clearDataForOrigin` (`storageTypes: "all"`). Sites that only store
  local storage / IndexedDB without cookies or exceptions are not listed (Chromium's browsing-data model is not
  exposed by CEF); their data is shown and deleted on the site's own page.

## Defaults and why (2026-11-22, for the developer to confirm)

| Setting | Default | Why | Alternatives offered |
|---|---|---|---|
| Third-party cookies | Blocked (`cookie_controls_mode = 1`) | PRIV-010 / PERM-006; Chromium only blocks them in incognito by default | Off (= Chromium's "incognito only", so private windows keep blocking, INC-007); per-site "allow" rule |
| Referrer | `trim` | Same as Chromium's strict-origin-when-cross-origin for well-behaved pages, but a page can no longer opt into leaking full URLs to other origins (`unsafe-url`, `no-referrer-when-downgrade`); very rarely breaks anything | `strict` (may break sites that check the Referer of cross-origin form posts), `chromium` |
| WebRTC | `public-only` (`default_public_interface_only`) | Chromium's default hides host addresses with mDNS only until a site gets camera/mic access; public-only never exposes a local address. Cost: no host candidates, so LAN-only peer-to-peer goes through the public address | `default`, `proxy-only` (also hides the public address without a proxy, breaks most calls) |
| Secure DNS | `automatic` (Chromium's default, left unchanged) | Never adds a new party: it only upgrades to the DoH endpoint of the provider the OS already uses, falls back to plain DNS, and adds no idle traffic where the OS resolver is not a known DoH provider (measured with `netlog_idle.ps1`, see NETWORK_ENDPOINTS R12). Forcing one provider ("secure") would send every lookup to a third party the user did not choose | `off`, `secure` with Cloudflare / Quad9 / Mullvad / NextDNS / custom template |
| Pop-ups, mixed content, file://, permissions | Chromium's defaults (pop-ups blocked, active mixed content blocked, `file://` not reachable from web pages and unique-origin, permissions ask) | Verified by the e2e test or read back; Veyra adds per-site exceptions and defaults UI only | per-site and default values on `veyra://settings/site/` |
| External protocols | Internal/abused schemes blocked, others behind Chromium's dialog, mailto/news behind Veyra's confirmation | SEC-024: never launch silently | — |

Errors: 400 bad arguments, 403 not allowed for this page or private window, 404 unknown command / tab, 409 managed by
policy or not a web page, 500 a Chromium pref could not be written, 503 profile context not available.
