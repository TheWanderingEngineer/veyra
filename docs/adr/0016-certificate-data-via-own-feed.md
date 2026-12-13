# ADR-0016: Certificate safety data (CRLSet, CT log list) through Veyra's own feed

- **Status:** Proposed (implemented on branch `crlset37`, 2026-12-13; the mini PC job is not deployed yet)
- **Date:** 2026-12-13
- **Deciders:** developer (owner)
- **Related requirements:** PRIV-004 (component updater row), PRIV-002, SEC-043; security audit 2026-12-12 S8 (a)/(b)
- **Related ADRs:** ADR-0004 (update feed and signing), ADR-0006 (custom CEF build)
- **Contracts:** [`docs/bridge/certdata.md`](../bridge/certdata.md); feed side `server/veyra-feed/README.md`
  ("Certificate data job")

## Context

Since Phase 1 Veyra starts Chromium with `--disable-component-update`, so Chromium never contacts
`update.googleapis.com` or downloads from `edgedl.me.gvt1.com`. That also stops two security components:

- **CRLSet** (`hfnkpimlhhgieaddgfemjhofmfblmnib`, folder `CertificateRevocation`): Google's list of revoked
  certificates and blocked keys. Without it only the list compiled into the build is known.
- **PKI Metadata** (`efniojlnjndmcbiieegkicadnoecjjef`, folder `PKIMetadata`): the Certificate Transparency log
  list (`ct_config.pb`), key pins (`kp_pinslist.pb`) and Chrome Root Store updates (`crs.pb`, `mtc_config.pb`).
  Chromium enforces CT only while its log list is "timely" (about 10 weeks after the list's date); with the list
  frozen in the build, enforcement silently stops 10 weeks after the CEF build.

The goal (audit S8 a/b): fresh data for both, on Windows (custom CEF 158 build) and macOS (stock CEF 158), with the
browser making **no request to Google or anyone else** but the owner's own feed (mini PC, Tailscale only,
`http://100.74.232.97:8787/`).

## What Chromium 158 allows (read in the CEF 158 sources, `E:\cef\code\chromium\src`)

1. **The update server can be replaced**: `--component-updater=url-source=<url>`
   (`components/component_updater/component_updater_command_line_config_policy.cc`) makes
   `ConfiguratorImpl::UpdateUrl()` return only that URL; pings go to the same URL unless `disable-pings`;
   `disable-background-downloads` turns off BITS / NSURLSession. `ChromeConfigurator` sets
   `require_encryption=false`, so plain http would be accepted.
2. **But no server other than Google's can answer**: `ConfiguratorImpl::EnabledCupSigning()` returns `true`
   unconditionally, and `ChromeConfigurator` passes it through. `RequestSender` signs every request (`cup2key`) and
   `client_update_protocol::Cup::ValidateResponse` (`components/client_update_protocol/cup.cc`) accepts a response
   only with a valid ECDSA proof over hash(request) | hash(response) | cup2key, made with Google's key pinned in
   `update_client`. A static file, nginx rule or small service on the mini PC therefore cannot say "update" (or even
   "no update") to Chromium; every answer is `RESPONSE_NOT_TRUSTED`. A transparent relay to Google would pass CUP, but
   (a) Google's answer names Google's CDN as the download location, so Chromium would then fetch from Google, and
   (b) the relay could not filter the request (it is part of the signed hash): it carries all ~22 registered
   components, and Google would offer all of them (optimization models, subresource filter, Widevine, ...).
   **So "point Chromium's updater at our server" is not possible in CEF 158.**
3. **Chromium loads installed versions from disk by itself**: when components are registered
   (`RegisterComponentsForUpdate`, `chrome/browser/component_updater/registration.cc`, called from
   `ChromeBrowserMainParts` unless `--disable-component-update`), `ComponentInstaller::StartRegistration`
   (`components/component_updater/component_installer.cc`) scans `<user data>/<relative dir>/<version>/`, picks the
   highest version whose `manifest.json` is valid and passes the policy's `VerifyInstallation`, deletes the others
   and calls `ComponentReady`: `CRLSetPolicy` pushes `crl-set` into the cert verifier
   (`UpdateCRLSet`), the PKI Metadata service pushes the CT log list, pins and root store. No signature is checked
   at this point: Chromium trusts its own user data folder. The `pv` (registered version) pref that could override
   the scan is written only after an update through the update service, which never succeeds here.
4. **Component files are signed by Google and cannot be forged**: CRX3 (`components/crx_file/crx_verifier.cc`); each
   installer policy pins the SHA-256 of its signing key (`kCrlSetPublicKeySHA256`, `kPKIMetadataPublicKeySHA256`),
   the signature covers `"CRX3 SignedData\0" | len | signed_header_data | ZIP`, and `signed_header_data` names the
   component ID. Checked on the real files (2026-12-13): both carry an RSA proof of the pinned key (CRLSet RSA-2048,
   PKI Metadata RSA-4096), Google's publisher RSA proof and an ECDSA proof; the ZIP entries are stored.
5. `chrome://components` on a test run (cefclient 158 from the custom build, temp profile, flags below, the two
   components unpacked into the profile by hand) listed 22 components; CRLSet showed **10990** and PKI Metadata
   **1863**, all others 0.0.0.0, and after Chromium's checks every one said "Update error". Its NetLog had exactly two
   component-updater requests, both `http://127.0.0.1:9/?cup2key=…` ending `ERR_UNSAFE_PORT` (-312): no socket.

## Decision

1. **Chromium's component updater stays registered but can reach nobody.** `app/core/veyra_app.cc` sets
   `--component-updater=url-source=http://127.0.0.1:9/,disable-pings,disable-background-downloads`
   (`certdata::kComponentUpdaterSwitchValue`) instead of `--disable-component-update`. Port 9 is on Chromium's
   restricted-port list, so every check (periodic: 1 min after start then every 5 h; on-demand: e.g. the
   optimization guide, SODA, Widevine) ends with `ERR_UNSAFE_PORT` before a socket is opened; no DNS lookup, no
   download, no ping. Any answer would need Google's CUP signature anyway. Passing `--disable-component-update`
   on the command line still turns every component off (as before).
2. **Veyra fetches the two components from the user's update feed** (`app/features/certdata/`): about 90 s after
   start and every 6 h (failures: 30 min, doubling to 6 h), only when an update server is set and "Check for updates
   automatically" is on, it GETs `<feed>/certdata/index.json` (format 1: id, version, file, size, sha256 per
   component; ≤ 64 KB) and, for a component whose offered version is newer than the newest valid one on disk, the
   named file from the same folder. The file must match the index's size and SHA-256, then **Google's CRX3
   signature of the component's pinned key** (same constants as Chromium) and the signed component ID
   (`core/crx3.cc`; RSA verification by the OS: CNG/BCrypt on Windows, Security.framework on macOS, no keychain).
   The ZIP is unpacked with miniz (safe names only, no links, ≤ 64 entries, size and CRC checked) into
   `<dir>/.veyra-staging` (not a version name, so Chromium ignores it), `manifest.json` must name the indexed version,
   and the folder is renamed to `<user data root>/<dir>/<version>`. Chromium loads it **at the next start**.
   Requests go through Chromium's network stack on the global context (no cookies, credentials or cache, redirects
   refused), like the update client (R2).
3. **The mini PC relays Google's genuine files, it cannot forge them** (`server/veyra-feed/certdata/`): a one-shot
   `node:22-alpine` container (read-only, no capabilities, user 65532) run every 6 h by a systemd timer downloads
   each component from `clients2.google.com/service/update2/crx?…&x=id%3D<id>%26uc` (redirected to `dl.google.com`),
   runs the same checks, refuses versions older than the published one, and writes `<id>_<version>.crx3` then
   `index.json` (by rename) into `/mnt/data/veyra/feed/certdata/`, served by the existing nginx. Google sees the
   mini PC's address and the Chromium version, not the browsers'. A compromised feed can only withhold updates or
   offer older genuine files, which clients refuse (version must be newer than installed).
4. **Not fetched**: the "Certificate Error Assistant" (SSL error assistant: captive-portal / MITM-software hints
   on interstitials, not a security check), PKI Metadata Fastpush (only with the disabled `kVerifyMTCs` feature),
   Widevine and every other component: they stay at 0.0.0.0. Adding one later is a row in
   `certdata::Components()` plus the job's list.

## Consequences

- CT enforcement and revocation data stay current as long as the feed job runs; a new install gets them about
  90 s after its first start and uses them from its second start (Chromium reads components only at startup).
- 20 more components are registered with Chromium's component updater than before; none of them has data, none can
  download any. The NetLog shows Chromium's refused checks to `127.0.0.1:9` (no connection). Features that ask the
  component updater on demand fail exactly as with `--disable-component-update`.
- Residual risks: a future Chromium could drop `url-source` (it is a debugging switch) or start fetching some
  component outside the updater; `tests/update/certdata_e2e.ps1` / `_mac.sh` and the privacy NetLog checks would show
  any Google host. A user editing `chrome://flags` "component-updater" entries could override the switch (the flags
  page is not part of Veyra's UI).
- The release flow needs no change. When CEF is updated, update `--prodversion` of the job (README) and re-check the
  two installer policies (key hashes, folder names, required files) in the new Chromium.

## Evidence (2026-12-13, CEF 158.0.3 / Chromium 158.0.8127.18; dev builds with test hooks)

| Check | Windows 11 (custom CEF build) | macOS arm64 (stock CEF) |
|---|---|---|
| Unit tests `CertData.*` (CRX3 with Google's genuine files, RSA by the OS, index, versions, install, unpack safety) | 18/18; all 1416 pass | 18/18; all 1412 pass (1 skipped as before: Keychain) |
| `tests/update/certdata_e2e.ps1` / `_mac.sh`: off, unreachable, install (+75 s hold), current (restart), tampered | PASS (73 checks) | PASS (70 checks) |
| Chromium loaded the feed's versions at the next start (`CefComponentUpdater`, as `chrome://components`) | CRLSet 10990, PKI Metadata 1863 | same |
| Altered CRLSet byte / another component's file under the PKI ID | refused: "bad signature" / "signed for another component"; nothing on disk | same |
| NetLog of every run: hosts other than loopback | none (only the IPv6 reachability probe, a UDP connect without data, and Windows' `wpad` proxy auto-detection lookup) | none (only the IPv6 probe) |
| Chromium component-updater requests per run | 1-2, all `http://127.0.0.1:9/?cup2key=…`, all `ERR_UNSAFE_PORT` | same |
| Feed job `node --test server/veyra-feed/certdata/` (offline) | 7/7 | — |
| `tests/privacy/netlog_idle.ps1`, 150 s idle, fresh profile | PASS (only the IPv6 probe; the updater's loopback checks are not contacts) | — |
| `tests/update/update_e2e.ps1` (the "no feed: no http(s) request" check now ignores the refused `127.0.0.1:9` checks) | all checks passed | — |
| `tests/privacy/selftest_offline.ps1` (idle PC) | self, profile, palette PASS; private: disk-diff FAIL on `Default/Veyra/newtab.db-wal`, identical with `--disable-component-update` (not caused by this change); network PASS in all four | — |
| Browser-process CPU in the first 20 s after start, with vs. without registered components (3 runs each) | 1.7-2.4 s vs. 2.2-2.3 s (no measurable cost) | — |
| Feed job live against Google (PC, into a temp folder) | CRLSet 10990 + PKI Metadata 1863 downloaded, verified, index written | — |

Not tested: the job on the mini PC (not deployed), a real feed over Tailscale, a full 6 h cycle, a CRLSet that actually
revokes a certificate a page uses, release (test-hooks-off) builds.
