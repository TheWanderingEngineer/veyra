# Network Endpoint Register (PRIV-002)

Every outbound request **initiated by Veyra itself** (not by a web page the user opened, and not by an extension the user installed) must be listed here with purpose, frequency, data sent and the setting that disables it (PRIV-002). The automated privacy test (PRIV-003, TST-007) uses the runtime table as its allow-list: any request not listed fails the build. Success criterion SC-4: an idle fresh install contacts **only** explicitly configured endpoints.

All Veyra-originated runtime HTTP goes through Chromium's network stack (ARC-007). Settings paths in the "Disable via" column are proposed locations in `veyra://settings`, to be fixed when implemented.

**Status legend:** *Planned* = specified, not implemented · *Implemented* · *Disabled* = Chromium/Google service that must be verified off.

Last updated: 2026-11-25 (NetLog captures on the locally built CEF with proprietary codecs, below; B10 now in use). Implemented runtime endpoints: **R2** (update feed: only when installed and an update server is configured; off by default), **R3** (Shields filter-list updates) and **R4** (search suggestions while typing in the address field; never when idle). Nothing else is contacted by Veyra code. **R12** (secure DNS) is Chromium's own DoH, now configurable in Settings; it stays on Chromium's default "automatic" (no new party; the 120 s idle NetLog run of 2026-11-22 with the privacy defaults showed no DoH or other contact).

## 1. Runtime endpoints (Veyra client)

| # | Endpoint | Purpose | Frequency | Data sent | Default | Disable via | Status | Related IDs |
|---|---|---|---|---|---|---|---|---|
| R1 | Veyra Sync Server, `https://<mini-pc>.<tailnet>.ts.net` (user-configured; exact host/port TBD Phase 3) | E2EE sync: `/v1` API + WebSocket notifications | Persistent connection while sync enabled; polling fallback ~60 s with backoff | Ciphertext records, keyed-hash record IDs, device ID, signed auth challenge, sequence numbers. No plaintext URLs/titles | Off until user sets up sync | Settings → Sync (off / per type) | Planned | SYNC-001..049, SRV-003, SRV-011 |
| R2 | Update feed (signed manifests + packages, ADR-0004, `docs/RELEASE.md`), exactly: `<feed>/windows-x64/<channel>.json` and the package it names in the same folder (`<feed>/windows-x64/veyra-<version>-windows-x64.zip`). `<feed>` is the user-configured update server, planned: the mini PC over Tailscale (UPD-005); no default host (build-time default `-DVEYRA_UPDATE_DEFAULT_FEED` is empty). Package names are plain file names, so no other host is ever contacted | Check for and download signed updates (`app/features/update/update_client.cc`) | First check 3 min after start, then every 6 h (UPD-001); after a failure 15 min, 30 min, 1 h, ... up to 6 h; "Check now" in settings. Package only when a newer, not rolled-back version is offered | Plain HTTP(S) GET via Chromium's network stack (`CefURLRequest`, global context); Chromium's default User-Agent; no cookies, no stored credentials, HTTP cache disabled, redirects refused. The path reveals platform and channel only; no version, no identifier (PRIV-001) | **Off**: no request at all until an update server is configured, and never from a build folder (development builds) or a build without a signing key | Settings → Updates ("Update server" empty = off; "Check for updates automatically"). Tests: `--veyra-update-feed=<url>` | Implemented (2026-11-22, Win; tested against a local feed, not yet against the mini PC) | UPD-001, UPD-002, UPD-005, UPD-006, ARC-007, ADR-0004 |
| R3 | Filter-list sources (Shields), exactly: `https://easylist.to/easylist/easylist.txt`, `https://easylist.to/easylist/easyprivacy.txt`, `https://secure.fanboy.co.nz/fanboy-cookiemonster.txt`, `https://secure.fanboy.co.nz/fanboy-annoyance.txt`, `https://ublockorigin.github.io/uAssets/filters/filters.min.txt`, `.../privacy.min.txt`, `.../unbreak.min.txt`, `.../quick-fixes.min.txt` (same folder), `https://pgl.yoyo.org/adservers/serverlist.php?hostformat=adblockplus&showintro=1&mimetype=plaintext`. Hosts: `easylist.to`, `secure.fanboy.co.nz`, `ublockorigin.github.io`, `pgl.yoyo.org`. User-added list URLs: not implemented yet | Shields list updates (`app/features/shields/list_updater.cc`) | Every 24 h per process (all profiles share the lists), first check no sooner than 5 min after startup; after a failed check retried after 1 h; "Update now" in settings. Only enabled lists are fetched, one after another | Plain HTTPS GET via Chromium's network stack (`CefURLRequest`, global context) with `If-None-Match` / `If-Modified-Since` for a previously downloaded copy; Chromium's default User-Agent; no cookies, no stored credentials (`UR_FLAG_ALLOW_STORED_CREDENTIALS` not set), HTTP cache bypassed; no identifiers | On (bundled snapshot used until the first successful update; a failed or implausible download keeps the last good copy) | Settings → Shields → "Update filter lists automatically" (per list: the list switch). Tests: `--veyra-shields-no-update`; test builds only: `--veyra-test-shields-list-url=fixtures` fetches every list from the loopback fixture server (404, REL-004 check) | Implemented (2026-11-22, Win) | SHLD-002, SHLD-003, LIC-005 |
| R4 | Search suggestion endpoint of the engine in use (OpenSearch suggestions JSON). Built-in, exactly: `https://search.brave.com/api/suggest?q=<q>` (Brave Search, the default), `https://duckduckgo.com/ac/?q=<q>&type=list`, `https://www.google.com/complete/search?client=firefox&q=<q>`, `https://www.bing.com/osjson.aspx?query=<q>`, `https://en.wikipedia.org/w/api.php?action=opensearch&format=json&search=<q>`. Startpage, Ecosia, Kagi, YouTube and GitHub have none (nothing is sent for them). Custom engines: the suggestion URL the user entered (optional). Only the endpoint of the engine being searched is contacted: the default engine, or the keyword's engine (`yt cats`, keyword mode) | Omnibox search suggestions (`app/features/search/suggest_fetcher.cc`, rules in `core/suggest.h`) | While typing in the address field: at most one request per window in flight, sent 150 ms after the last keystroke (each keystroke cancels the previous request); none while the field is idle | Plain HTTPS GET via Chromium's network stack (`CefURLRequest` on the profile's request context; a private window's own in-memory context): the typed query only (for `yt cats` only `cats`), URL-encoded, ≤ 256 bytes. Never: text that is a URL/host/localhost/IP/`.test`-style name or a `scheme:` word, calculations starting with `=`. No cookies, no stored credentials (`UR_FLAG_ALLOW_STORED_CREDENTIALS` not set), HTTP cache disabled, redirects refused, 3 s timeout; Chromium's default User-Agent; no identifiers | On in normal windows (requirements 16.1), **off in private windows** | Settings → Search → "Show search suggestions" / "Search suggestions in private windows" (`search.suggest`, `search.suggestPrivate`) | Implemented (2026-11-22, Win; tested against a local fixture engine only, the real endpoints were not contacted) | OMN-003, OMN-005, OMN-007, INC-005, PRIV-004 |
| R5 | AI providers chosen by the user: Anthropic, OpenAI, Google Gemini, DeepSeek, OpenRouter, local Ollama / LM Studio, custom OpenAI-compatible | AI chat, summaries, translation via LLM; model list fetch; Test button | Only on explicit user action (AI-040); model list on settings open / refresh | Prompt + user-approved page context (context chips), API key in header | Off (no provider configured) | Settings → AI (per-provider toggle) | Planned | AI-001..AI-009, AI-040, AI-047 |
| R6 | Optional cloud translation API (e.g., DeepL) with user's key | Page/selection translation | On user action or "always translate" rule | Text segments to translate, API key | Off | Settings → Translation → Engines | Planned | TRN-002 |
| R7 | Local translation model source (configured source, integrity hashes) | Download Bergamot language pairs on demand | Only on user request | Requested language pair file name | Off | Settings → Translation → Local models | Planned (P2) | TRN-009 |
| R8 | Google Safe Browsing (local-list mode, developer's own API key) | Hash-prefix list updates; prefix lookups on local match | Periodic list updates (interval dictated by the API's minimum-wait response); lookups only on prefix match | API key, hash prefixes only. Never full URLs (no Enhanced Protection) | Off unless API key configured; offered at first run | Settings → Privacy & Security → Safe Browsing | Planned (P1, ADR-0008) | SB-001, SB-002, DL-007 |
| R9 | Chromium CRLSet component (Google component updater) | Certificate revocation data (security) | Chromium default schedule | Component update request (Chromium-defined) | On (only component updater exception) | Settings → Privacy & Security → Advanced (toggle, to implement) | Planned — verify exact host in Phase 1 | PRIV-004 |
| R10 | Widevine CDM component (Google) | DRM module download | Only if user enables DRM | Component update request | Off | Settings → Advanced → DRM | Planned (P2, likely Blocked) | MED-004, PRIV-004 |
| R11 | Self-hosted crash collector (Crashpad upload) | Upload minidumps | Only manually or if user configures collector | Minidump (may contain memory) | Off | Settings → System → Crash reports | Planned (P2 server side) | SES-010, SRV-017 |
| R12 | DNS-over-HTTPS server. **Automatic** (default, Chromium's own default): only the DoH endpoint of the DNS provider the OS already uses, and only when Chromium's built-in provider list knows that provider (e.g. the OS resolver is 1.1.1.1 or 9.9.9.9); otherwise nothing changes. **Secure**: exactly the chosen template: `https://chrome.cloudflare-dns.com/dns-query` (Cloudflare), `https://dns.quad9.net/dns-query` (Quad9), `https://dns.mullvad.net/dns-query` (Mullvad), `https://dns.nextdns.io/<config id>` (NextDNS), or a user-entered https template | Secure DNS (`app/features/privacy/`, Chromium's `dns_over_https.*` Local State prefs) | Per DNS resolution a page or Veyra triggers; in automatic mode Chromium may also send a probe query to the upgraded server after startup / network changes (only when an upgrade applies) | DNS queries (host names) over HTTPS instead of plain UDP to the same or the chosen provider; Chromium's default User-Agent, no cookies | Automatic | Settings → Privacy and security → Secure DNS (off / automatic / secure with provider) | Implemented (2026-11-22, Win; idle capture with the default on this machine: no DoH contact, see below) | SEC-022 |
| R13 | Ambient sound downloads (on-demand extra sounds, integrity hashes) | Extra ambient library | Only on user request | Requested file name | Off | — (user action only) | Planned (P2) | AMB-003, AMB-012 |
| R14 | Internet radio / stream URLs entered by the user | Ambient player streams | While playing | HTTP GET of stream | Off | User action only | Planned (P2) | AMB-006 |
| R15 | OS location provider | Geolocation for sites with permission | On site request with permission | Handled by OS (Windows Location / CoreLocation) | Per-site permission | Site permissions | Planned (Chromium/OS) | PRIV-004, PERM-001 |
| R16 | Optional HIBP k-anonymity range API | Breached-password check | On demand | First 5 hex chars of SHA-1 hash | Off | Settings | Planned (P2) | PWD-006 |

### Explicitly not contacted (Chromium/Google services that must be verified **Disabled**)

To be confirmed by the Phase 1 traffic capture (ADR-0002 check #13) and then continuously by PRIV-003.

| Service | Typical host(s) | Policy | Verified |
|---|---|---|---|
| UMA / UKM metrics, crash upload to Google | Google metrics/crash hosts | Disabled | — |
| Variations / field trials | Google variations host | Disabled | — |
| Component updater (all except CRLSet / Widevine-if-enabled) | Google update hosts | Disabled | — |
| Google Translate (built-in) | Google translate hosts; `www.gstatic.com` (translate ranker model) | Disabled (`translate.enabled` false per profile; `TranslateRankerQuery`, `TranslateRankerEnforcement` off) | 2026-11-22: the ranker model fetch on the first page load in a new profile was found by `tests/privacy/selftest_offline.ps1` and is gone since |
| Spell-check dictionary download | Google | Replaced by OS spell checker | — |
| Push messaging / GCM / FCM | Google | Not available (KNOWN_GAPS #2) | — |
| Web Speech recognition | Google | Not available (KNOWN_GAPS #3) | — |
| Media Router / Cast discovery | Google / local network | Disabled | — |
| Autofill server predictions, password leak check | Google | Disabled | — |
| Privacy Sandbox (Topics, Protected Audience, Attribution Reporting, Shared Storage) | various | Disabled | — |
| Network prediction "Extended" preloading | Google | Disabled (Standard preloading toggleable; that traffic goes to visited sites) | — |
| Default-on Safe Browsing | Google | Off unless configured (R8) | — |

Exact hostnames are filled in from the Phase 1 capture rather than guessed.

### Phase 1 idle capture results (Windows, CEF 158.0.3, 120 s idle, fresh profile)

Measured with `tests/privacy/netlog_idle.ps1` (NetLog). "Before" = Phase 1 shell with only `--disable-background-networking`; "after" = with the switches/features now set in `app/core/veyra_app.cc`. Latest "after" run (2026-11-21): **PASS** with no unexpected hosts over 120 s and over 600 s idle, and a graceful shutdown in both.

| Host | What | Before | After | How it was disabled |
|---|---|---|---|---|
| `update.googleapis.com` | Component updater (`/service/update2/json`, 7 POSTs) | contacted | **gone** | `--disable-component-update` |
| `edgedl.me.gvt1.com` | Component download (diffgen-puffin) | contacted | **gone** | `--disable-component-update` |
| `clients2.google.com` | Network time (`/time/1/current`) | contacted | **gone** | feature `NetworkTimeServiceQuerying` disabled |
| `www.google.com` | `/async/folae?…udm=50…` — Google "AI Mode" (AIM) eligibility check, sent at startup | contacted | **gone** | Feature `AimServerRequestOnStartupEnabled` disabled; in an isolated run this one alone removed the request. `AimServerRequestOnIdentityChangeEnabled` and `AimUrlNavigationFetchEnabled` are disabled too: they re-send the check on cookie/account changes and on AIM URL navigations. What did not work: `AimEligibilityService` is the KeyedService name, not a feature, so disabling it did nothing. Disabling `AimServerEligibilityEnabled` alone did not stop the request. Setting pref `default_search_provider.enabled=false` made it worse and the browser exited during the run (reverted). |
| `www.google.com` | Preconnect to the default search engine: DNS + TCP/TLS (`is_preconnect`), no HTTP request, twice at startup | contacted (seen once the folae request was gone) | **gone** | Features `PreconnectToSearch` (SearchEnginePreconnector) and `SearchEnginePreconnect2` disabled. Revisit when Veyra has its own default search engine (OMN-003, R4). |
| `2001:4860:4860::8888` | IPv6 reachability probe (UDP connect, no data sent) | yes | yes | Not a contact; keep. |

Not idle, but seen while loading `https://www.google.com/` (`-StartUrl --veyra-start-url=…`, 60 s): a browser-initiated `GET https://content-autofill.googleapis.com/v1/pages/…` (Autofill server predictions, which PRIV-004 says must be disabled). Fixed since (feature `AutofillServerCommunication` disabled, `app/core/veyra_app.cc`; not seen in the 2026-11-25 site runs either). No `/async/folae` request was seen in that run.

Also seen: the profile still gets `Variations`, `BrowserMetrics-spare.pma` and `segmentation_platform/ukm_db` files written locally (no upload observed). Feature `SegmentationPlatform` is now disabled; re-check.

### 2026-11-25 captures: locally built CEF (proprietary codecs, ADR-0006), release preset

`win-x64-release` preset (test hooks off, crash reports off) on the local CEF build
(`is_official_build=true proprietary_codecs=true ffmpeg_branding=Chrome`, CEF's required `enable_widevine`,
`enable_rlz`, CDM host verification; `docs/audits/2026-11-25-security-privacy.md`), fresh profile each run,
`tests/privacy/netlog_idle.ps1 -ReportOnly`:

| Run | Contacted hosts (besides the page's own) | Result |
|---|---|---|
| New tab page, 180 s idle | none (only the IPv6 reachability probe `2001:4860:4860::8888`, UDP connect without data) | PASS |
| `https://en.wikipedia.org/wiki/Web_browser`, 150 s | only `en.wikipedia.org`, `thumb.wikimedia.org`, `upload.wikimedia.org`, `auth.wikimedia.org` (all requested by the page) | no Veyra/Chromium/Google host |
| `https://github.com/`, 150 s | only `github.com`, `github.githubassets.com`, `api.github.com`, `collector.github.com`, `images.ctfassets.net`, `videos.ctfassets.net` (all requested by the page; `collector.github.com` / `api.github.com/_private/browser/stats` are GitHub's own page telemetry, not in Shields' default lists) | no Veyra/Chromium/Google host |

Not seen in any run: RLZ (`clients1.google.com/tools/pso`), variations, component updater, Widevine CDM download,
network time, Safe Browsing, autofill predictions, translate, DoH, the Shields list hosts (first check only after
5 min). The two site runs ended with a forced close (the window did not close within the script's wait); their
NetLog files were nevertheless complete (no repair needed).

## 2. Build-time downloads (developer machines and CI)

Not shipped to users, but recorded for supply-chain review (Section 15.4, SEC-041). Every download is pinned and hash-verified (BLD-004, BLD-005).

| # | Source | What | Pinned version | Verification | When | Related IDs | Status |
|---|---|---|---|---|---|---|---|
| B1 | `https://cef-builds.spotifycdn.com/` | CEF standard binary distribution, `windows64` | `158.0.3+g8c29be2+chromium-158.0.8127.18` | SHA-256 pinned in `cmake/cef_version.cmake` | Configure step / `tools/` fetch script | BLD-004, ARC-001 | Phase 1 |
| B2 | `https://cef-builds.spotifycdn.com/` | CEF standard binary distribution, `macosarm64` | `158.0.3+g8c29be2+chromium-158.0.8127.18` | SHA-256 pinned in `cmake/cef_version.cmake` | same | BLD-004, ARC-001 | Phase 1 |
| B3 | npm registry (`registry.npmjs.org`) | WebUI build tooling (Vite, TypeScript, framework) | lockfile | npm lockfile integrity hashes | `ui/` build — only if ADR-0001 = WebUI | BLD-011, ADR-0007 | Phase 1 (prototype) |
| B4 | vcpkg registry (GitHub `microsoft/vcpkg`) + upstream source archives | C++ dependencies (SQLite, libsodium, protobuf, spdlog/fmt, GoogleTest, …) | vcpkg baseline commit | vcpkg SHA-512 per port | Configure | BLD-005, ADR-0009 | Proposed |
| B5 | Rust toolchain (rustup / static.rust-lang.org) + crates.io (`index.crates.io`, `static.crates.io`) | `adblock` (adblock-rust) and its dependencies, `app/services/shields/rust/` (plain C ABI, no `cxx`) | toolchain pinned in `rust-toolchain.toml` (1.100.0) + committed `Cargo.lock`, `cargo build --locked` | Cargo checksums (`Cargo.lock`) | Build (CMake `cmake/Rust.cmake`) | ADR-0005 | Implemented (2026-11-22) |
| B6 | Filter-list snapshot sources (as R3) | Bundled first-launch snapshot, committed in `resources/shields/lists/` (refreshed by hand, not at build time) | snapshot date in `resources/shields/snapshot.json` (2026-11-22) | SHA-256 per list in `snapshot.json` | When the snapshot is refreshed | SHLD-003, LIC-005 | Implemented (2026-11-22) |
| B7 | Go module proxy (`proxy.golang.org`) / sum DB | Sync server dependencies | `go.sum` | Go checksum DB | Sync server build | SRV-018, ADR-0003 | Planned (Phase 3) |
| B8 | Docker Hub / base image registry | Sync server and update-feed base images | digest-pinned | image digest | Server image build | SRV-001, UPD-005 | Planned (Phase 3) |
| B9 | GitHub Actions marketplace | CI actions | pinned by commit SHA | SHA pin | CI | TST-002 | Phase 1 |
| B10 | Chromium/CEF source (`chromium.googlesource.com`, CEF bitbucket/GitHub, via CEF's `automate-git.py`) | Custom source build for proprietary codecs, used with `-DVEYRA_CEF_ROOT` (ADR-0006) | CEF branch 8127 at commit `8c29be240971eebee960ac92114d3efccb5780ff` (= the pinned version) | git commit hashes of the checkout; the built distribution is checked only by its version string (`cmake/FetchCEF.cmake`), not by hash (THREAT_MODEL R15) | Development PC (`E:f`) | BLD-010, ADR-0006 | In use for Windows builds (2026-11-25) |
| B11 | Sparkle 2 releases | macOS updater framework (Windows uses Veyra's own updater, ADR-0004) | pinned release | SHA-256 | Build | UPD-003, ADR-0004 | Planned (macOS) |
| B12 | `https://monocypher.org/download/monocypher-4.0.2.tar.gz` | Monocypher (Ed25519 for update signatures) | 4.0.2 | SHA-256 pinned in `cmake/UpdateDeps.cmake` (published SHA-512 checked when pinning) | Configure (once, cached in `<CEF cache>/deps`) | UPD-002, ADR-0004 | Implemented (2026-11-22) |
| B13 | `https://github.com/richgel999/miniz/releases/download/3.0.2/miniz-3.0.2.zip` | miniz (zip packages for updates and the installer) | 3.0.2 | SHA-256 pinned in `cmake/UpdateDeps.cmake` | Configure (once, cached) | UPD-002, UPD-009, ADR-0004 | Implemented (2026-11-22) |

## Change procedure

1. Any PR adding a Veyra-initiated request adds/updates a row here **and** the privacy-test allow-list in the same PR (SEC-042 checklist).
2. Rows move from *Planned* to *Implemented* only when the code ships and the privacy test covers it.
3. Hostnames are recorded exactly (no wildcards unless unavoidable, with reason).
