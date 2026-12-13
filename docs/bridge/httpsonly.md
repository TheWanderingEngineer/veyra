# httpsonly bridge

"Always use secure connections" (SEC-020 HTTPS-Only, security audit 2026-12-12 S8(c)), feature
`app/features/httpsonly/`; decisions in `core/https_only.h` (unit tested, `tests/unit/httpsonly_test.cc`); design and
why not Chromium's own HTTPS-First Mode: [`docs/design/https-only.md`](../design/https-only.md).

The setting is the profile pref `security.httpsOnly` (bool, default `false`), edited with `settings.set` like any
other (Settings > Privacy and security > Security > "Always use secure connections"). It is read on every
navigation: no event, nothing to apply.

The warning page `veyra://insecure-site/?url=<percent-encoded http:// URL>` (ui `insecure-site.html`,
`ui/src/pages/insecure-site/`) is loaded only by Veyra (SEC-006: web content cannot navigate to it). It listens to no
feature event (`PageEventDeliveryFor`: only `settings.changed`, like every page).

| Command | Args | Reply | Callers |
|---|---|---|---|
| `httpsonly.allow` | `{url: string}` (an `http://` URL, at most 4096 bytes) | `{ok: true}`; 400 for anything else | `veyra://insecure-site` |
| `httpsonly.leave` | `{}` | `{ok: true}`; 404 if the calling tab never showed the warning | `veyra://insecure-site` |

- `httpsonly.allow` ("Continue to site") remembers the URL's host, for normal and private windows apart, until Veyra
  quits (private windows: until the last private window closes), at most 24 hours. The page then runs
  `location.replace(url)`, so the warning's history entry becomes the site's.
- `httpsonly.leave` ("Go back" when the tab has no earlier page, e.g. a new tab opened with an http:// link) loads
  the new tab page in the calling tab. With history, the page just runs `history.back()`.

Test builds only: `--veyra-https-only-test=<http port>:<https port>` sends upgrades of URLs on `<http port>` to
`<https port>` (the e2e test's local server, `tests/security/https_only_e2e.ps1`).
