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

Callers: the sidebar may call every command; `veyra://settings/` every command except `privacy.openSiteSettings`;
`veyra://error/` only `privacy.dnsCheck` and `privacy.openDnsSettings`.
**Private windows:** the site commands (`listSites`, `getSite`, `setSitePermission`, `setSiteCookies`, `resetSite`,
`clearSiteData`, `clearAllSiteData`, `setDefault`) answer 403 for a caller in a private window: they read and change
the normal profile's data (INC-001). `getSettings` / `setSettings` / `setDns` work there (profile-wide settings).

| Command | Args | Reply |
|---|---|---|
| `privacy.getSettings` | `{}` | `Settings` |
| `privacy.setSettings` | `{blockThirdPartyCookies?: boolean, referrerPolicy?: 'chromium' \| 'trim' \| 'strict', webrtcPolicy?: 'default' \| 'public-only' \| 'proxy-only'}` (at least one) | `Settings` |
| `privacy.setDns` | `{mode: 'off' \| 'automatic' \| 'secure', provider?: string, custom?: string ≤ 512}`; `provider` required for `secure` (`cloudflare`, `quad9`, `mullvad`, `nextdns` with `custom` = configuration ID, `custom` with `custom` = https URI template) | `Settings`; 400 invalid provider/template, 409 managed by policy |
| `privacy.dnsCheck` | `{host?: string ≤ 253}` (the host of a page that failed with a DNS error) | `{mode, provider /* short name, e.g. 'Quad9'; '' if none */, hint: 'none' \| 'unreachable' \| 'privateName'}` (see Behavior: Secure DNS) |
| `privacy.openDnsSettings` | `{}` | `{ok: true}`; opens `veyra://settings/#secure-dns` in a new foreground tab of the caller's window |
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
  dns: { mode: 'off' | 'automatic' | 'secure', provider: string /* '' = none */, providerName: string /* 'Quad9', a custom host */,
         custom: string, editable: boolean },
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
  preference manager), so the setting is installation-wide (every profile and private windows). Templates are
  validated (`ValidateDohTemplate`: https, a host name, a path, only `{?dns}`) before they are stored; off/automatic
  clear the templates.
  - **Default: `secure` with Quad9** (`https://dns.quad9.net/dns-query`; privacy audit P7, decided 2026-12-13):
    the ISP no longer sees site names. `privacy::ApplySecureDnsDefault` (`secure_dns_startup.h`) runs first in
    `VeyraApp::OnContextInitialized`, after Local State is loaded and before any window, tab or Veyra request, so the
    first navigation already uses it. It writes templates then mode once, for fresh installs and for installs whose
    user never chose (no user value of `dns_over_https.mode` in Local State), and records the decision in Veyra's own
    Local State pref `veyra.secure_dns.default_version` (registered in `OnRegisterCustomPreferences`). A user value
    (`off`, `automatic`, `secure`) is kept; `privacy.setDns` sets the marker too, so a later "automatic" or "off"
    is never overwritten. A policy-managed setting is left alone (no marker: the default applies if the policy
    goes away and the user never chose). Decision: `DecideDnsDefault` (unit tested). Deleting Local State resets
    both the setting and the marker together (= a fresh install).
  - **No fallback.** `secure` never falls back to plain DNS: when the provider cannot be reached (Wi-Fi with a
    sign-in page, a network that blocks DNS over HTTPS) every name fails. Veyra's error page (`veyra://error`,
    kind `dns`) then asks `privacy.dnsCheck` (unless this tab's VPN is on: names are looked up by the VPN then).
    The check resolves the provider's **own** host name (e.g. `dns.quad9.net`) through secure DNS with the
    profile's resolver (`CefRequestContext::ResolveHost`, 8 s limit); the failed site name is never looked up
    again. Hints (`DnsFailureHint`): `unreachable` (the provider did not answer: "Secure DNS (Quad9) could not be
    reached", a "Secure DNS settings" button) or `privateName` (single-label names, `.lan`, `.home`,
    `.internal`, `.intranet`, `.corp`, `.localdomain`, `.home.arpa`, `.ts.net`: names only a home network or
    Tailscale MagicDNS knows, which a public DoH provider cannot answer; `.local` still works, Chromium sends mDNS
    names to the system resolver even in secure mode). A cached answer for the provider's name can hide a fresh
    outage for its TTL: then the page keeps the plain "can't be found" wording (never a false claim).
  - **Captive portals.** Chromium's own captive-portal handling (`CaptivePortalTabReloader`: after a secure DNS
    network error it probes `http://connectivitycheck.gstatic.com/generate_204` with plain DNS and would open a login
    tab with secure DNS off) and its DNS probe after lookup errors (`NetErrorTabHelper`, resolves `google.com`) both
    run only while the profile pref `alternate_error_pages.enabled` is on. Measured on Windows (NetLog of the privacy
    e2e, 2026-12-13): with it on, one failed secure lookup made Chromium contact `connectivitycheck.gstatic.com`.
    Veyra now keeps it **off** in every profile (`kAlternateErrorPagesPref`, read back by the privacy e2e; PRIV-004),
    so no Google endpoint is contacted and Chromium's login tab is not used (not tested in Veyra's tab model). The
    error page tells the user to choose Automatic for a moment instead.
  - **VPN (VPN-003).** Chromium's DoH requests bypass proxies (`LOAD_BYPASS_PROXY` in `net/dns/dns_http_attempt.cc`),
    but nothing a VPN-covered tab loads is looked up locally: SOCKS5 gets host names and the engine resolves them
    inside the tunnel, and Chromium skips DNS pre-resolution under a fixed proxy. What still uses secure DNS while the
    VPN is on: the VPN's always-direct names (LAN, `*.ts.net`), uncovered windows, and Chromium's DoH probe (below),
    all directly to the provider, encrypted.
  - **Probes.** In secure mode Chromium sends a DoH probe query for `www.gstatic.com` to the provider about 5 s after
    start and after network changes or failures (`DohProbeRequest`, `net/dns/dns_transaction.cc`); only the
    provider sees it (no contact to gstatic).
  - **ECH.** Chromium's Encrypted Client Hello is on (`ssl.ech_enabled`, default true; not in Veyra's
    `--disable-features` list) and needs DNS HTTPS records, which Chromium asks for over secure DNS: with the default,
    sites that publish ECH keys (e.g. Cloudflare's) no longer show their name in the TLS handshake either.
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
| Secure DNS | `secure` with Quad9 (since 2026-12-13, P7; before: Chromium's `automatic`) | With `automatic` and an ISP resolver every site name went to the ISP in clear text. Quad9: non-profit, no IP logging, blocks known malware domains. Cost: one more party sees every name (Quad9 instead of the ISP), Wi-Fi sign-in pages and home-network / Tailscale names need `automatic` (the error page says so) | `off`, `automatic`, `secure` with Cloudflare / Mullvad / NextDNS / custom template |
| Pop-ups, mixed content, file://, permissions | Chromium's defaults (pop-ups blocked, active mixed content blocked, `file://` not reachable from web pages and unique-origin, permissions ask) | Verified by the e2e test or read back; Veyra adds per-site exceptions and defaults UI only | per-site and default values on `veyra://settings/site/` |
| External protocols | Internal/abused schemes blocked, others behind Chromium's dialog, mailto/news behind Veyra's confirmation | SEC-024: never launch silently | — |

Errors: 400 bad arguments, 403 not allowed for this page or private window, 404 unknown command / tab, 409 managed by
policy or not a web page, 500 a Chromium pref could not be written, 503 profile context not available.
