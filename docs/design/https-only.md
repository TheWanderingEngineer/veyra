# "Always use secure connections" (HTTPS-Only, SEC-020)

Security audit 2026-12-12, S8(c). Built in round 0.3.7 by helper https37. Code: `app/features/httpsonly/`
(decisions CEF-free in `core/https_only.h`, unit tests `tests/unit/httpsonly_test.cc`), the warning page
`ui/insecure-site.html` + `ui/src/pages/insecure-site/`, bridge `docs/bridge/httpsonly.md`, end to end
`tests/security/https_only_e2e.ps1` / `https_only_e2e_mac.sh`.

## What it does

Before: typed public hosts default to `https://` (`app/core/url_input.h`), and Chromium's HTTPS-Upgrades (on by
default) try `https://` for `http://` navigations to default ports and fall back to `http://` silently. A site
without https loads in plain text: the internet provider, anyone on the Wi-Fi, can read and change it.

With the setting on (Settings > Privacy and security > Security > "Always use secure connections"; pref
`security.httpsOnly`, **off by default**):

1. Every plain `http://` main-frame navigation of a tab (typed, link, script, server redirect, restored tab, back /
   forward to an http entry) to a host that is not exempt and not allowed is cancelled in `OnBeforeBrowse`
   (`Feature::InterceptMainFrameNavigation`, called after Veyra's own rules: error pages, links in a new tab).
2. Veyra asks the same URL over `https://` once: a `HEAD` request in the tab's own request context (private windows
   use the private one; the VPN's proxy applies), no cookies, no cache, redirects not followed. Port: 80 → 443, any
   other port is kept (as Chromium's strict mode does).
3. Any HTTP answer (any status, a redirect too) → the tab loads the `https://` URL. No answer (connection refused,
   TLS failure, certificate error, DNS failure, 10 s timeout) → the tab loads `veyra://insecure-site/?url=<the http
   URL>`: "This site doesn't support a secure connection. Your internet provider or others on the network can see
   and change this page." with **Go back** (focused) and **Continue to site**.
4. A server or script redirect from the upgraded https page back to `http://` of the same host within 30 s is a
   downgrade: warning page right away (no loop). So is a fourth upgrade of one host within 3 s of each other.
5. A form posted to `http://` (not GET / HEAD) cannot be replayed over https: warning page right away (Continue then
   opens the address with GET; the form is not resent).

Nothing reaches the http:// address before the user chose: the e2e test checks the http server never saw the
request.

**Continue to site** remembers the host (exact host, not the whole site: `www.example.com` and `example.com` are
separate) until Veyra quits, at most 24 hours; in private windows separately, until the last private window
closes. In memory only: nothing about http sites is written to disk. The page then does `location.replace(url)`, so
the warning's history entry becomes the site's. **Go back** is `history.back()`, or the new tab page in a tab without
an earlier page.

Exempt (never upgraded or warned): `localhost` / `*.localhost`, loopback, private networks (10/8, 172.16/12,
192.168/16), link-local (169.254/16, fe80::/10), unique local IPv6 (fc00::/7), the carrier-grade NAT range
100.64.0.0/10 (Tailscale addresses) and `*.ts.net` (Tailscale names: the owner's sync and update servers), names that
exist only locally (`.local`, `.internal`, `.test`, `.lan`, `.home.arpa`, `.localdomain`) and single-label names
(`router`, `nas`). None of these can get a public certificate, and their traffic does not cross the internet
provider. Veyra's own update and sync requests are not navigations and are never affected.

Subframes and subresources: only main-frame navigations are held. On an https page, http iframes, scripts and
images are mixed content and Chromium blocks or upgrades them already (SEC-021). On an http page the user continued
to, its http iframes and subresources load as they are (as in Chrome's HTTPS-Only mode); the warning was about that
site.

## Why not Chromium's own HTTPS-First Mode

Checked on 2026-12-13 with the CEF 158 Windows build (`E:\veyra_wt\main_dev`, profile pref
`https_only_mode_enabled: true` written into a test profile's `Preferences`, http-only test host through
`--host-resolver-rules`):

- **It works on Windows (Chrome-style tabs)**, but Chromium 158 shows its warning as a **native tab-modal dialog**
  (feature `HttpsFirstDialogUi`, on by default) over a blank page: "This site doesn't support a secure connection",
  "Continue to site" / "Go back", "Learn more about this warning" (a Google help link). A dialog cannot be driven or
  read over CDP, so it could not be tested end to end. With `--disable-features=HttpsFirstDialogUi` the older full
  page interstitial appears ("Site is not secure", the same two buttons, Safe Browsing / enhanced-protection links).
- **macOS (Alloy-style tabs)**, same check with the Mac dev build: the tab shows a blank page with the default
  dialog UI (whether Chromium's native dialog appears over an Alloy tab could not be seen: SSH has no screen
  recording); with `--disable-features=HttpsFirstDialogUi` the full page interstitial shows there too.
- Strict mode (`https_only_mode_enabled`) warns on private IPs, CGNAT (Tailscale) addresses, single-label names and
  non-default ports too (it exempts only localhost); its allowlist (enterprise policy `HttpAllowlist`) takes host
  patterns, not address ranges. Balanced mode (`https_first_balanced_mode`) exempts those but also skips non-default
  ports entirely. Neither matches the exemptions asked for (Tailscale range and `*.ts.net` exempt, public hosts
  always guarded).
- The wording, the remembered-choice rule (Chromium: per host, kept in the profile for 15 days) and the
  look are Chromium's.

Veyra's own version decides exactly what is exempt, keeps the choice in memory only, looks like Veyra's other pages,
behaves the same on both platforms and is testable over CDP. Chromium's HTTPS-Upgrades stay on as they were (they
still upgrade `http://` silently when the setting is off).

## Mac

The same code runs on both platforms (the hold is in `OnBeforeBrowse`, which Alloy-style tabs get too);
`tests/security/https_only_e2e_mac.sh` checks it there. Found on the Mac first: cancelling the https check
(`CefURLRequest::Cancel`) from inside its own completion callback crashed CEF; the check now only cancels requests
still in flight.

## Limits and risks

- One extra request per upgraded navigation (the HEAD, then the real GET): about one round trip more on the first
  visit of an `http://` link; the TLS connection is reused. Sites that answer HEAD badly still count as https (any
  answer counts).
- A site whose https port is silently dropped (no reset) makes the tab wait up to 10 s before the warning; the page
  before stays visible meanwhile, without a loading indicator.
- HSTS-preloaded hosts are asked once more over https before Chromium upgrades them anyway (harmless).
- A link that would open in a new tab while its click report is still on the way (TAB-015 "hold" case) is held by
  this feature first and loads in the same tab (rare: the click report usually arrives first).
- "Continue" on a form posted over http opens the address without the form data.
