# Network Endpoint Register (PRIV-002)

Every outbound request **initiated by Veyra itself** (not by a web page the user opened, and not by an extension the user installed) must be listed here with purpose, frequency, data sent and the setting that disables it (PRIV-002). The automated privacy test (PRIV-003, TST-007) uses the runtime table as its allow-list: any request not listed fails the build. Success criterion SC-4: an idle fresh install contacts **only** explicitly configured endpoints.

All Veyra-originated runtime HTTP goes through Chromium's network stack (ARC-007). Settings paths in the "Disable via" column are proposed locations in `veyra://settings`, to be fixed when implemented.

**Status legend:** *Planned* = specified, not implemented · *Implemented* · *Disabled* = Chromium/Google service that must be verified off.

Last updated: 2026-11-21 (Phase 1 start). **Nothing is implemented yet** — no runtime endpoint is currently contacted by Veyra code.

## 1. Runtime endpoints (Veyra client)

| # | Endpoint | Purpose | Frequency | Data sent | Default | Disable via | Status | Related IDs |
|---|---|---|---|---|---|---|---|---|
| R1 | Veyra Sync Server, `https://<mini-pc>.<tailnet>.ts.net` (user-configured; exact host/port TBD Phase 3) | E2EE sync: `/v1` API + WebSocket notifications | Persistent connection while sync enabled; polling fallback ~60 s with backoff | Ciphertext records, keyed-hash record IDs, device ID, signed auth challenge, sequence numbers. No plaintext URLs/titles | Off until user sets up sync | Settings → Sync (off / per type) | Planned | SYNC-001..049, SRV-003, SRV-011 |
| R2 | Update feed on mini PC over Tailscale (appcast/manifest + packages; URL TBD Phase 2) | Check for and download signed updates | Every 6 h (UPD-001); quiet failure when off-tailnet | Current version, platform/arch, channel (in request path/query). No unique ID (PRIV-001) | On | Settings → System → Automatic updates | Planned | UPD-001, UPD-005, ADR-0004 |
| R3 | Filter-list sources: EasyList, EasyPrivacy, uBlock Origin filters, Peter Lowe's list, EasyList Cookie (exact URLs recorded when implemented) + user-added list URLs | Shields list updates | Every 24 h with ETag / If-Modified-Since | Standard HTTP GET; no identifiers | On (bundled snapshot used at first launch) | Settings → Shields → Automatic list updates | Planned | SHLD-002, SHLD-003, LIC-005 |
| R4 | Default search engine suggestion endpoint (Brave Search default; user-selectable) | Omnibox search suggestions | Per keystroke while typing in omnibox (normal windows only) | Typed query text | On in normal windows, **off in private** | Settings → Search → Show suggestions | Planned | OMN-003, OMN-005, OMN-007, PRIV-004 |
| R5 | AI providers chosen by the user: Anthropic, OpenAI, Google Gemini, DeepSeek, OpenRouter, local Ollama / LM Studio, custom OpenAI-compatible | AI chat, summaries, translation via LLM; model list fetch; Test button | Only on explicit user action (AI-040); model list on settings open / refresh | Prompt + user-approved page context (context chips), API key in header | Off (no provider configured) | Settings → AI (per-provider toggle) | Planned | AI-001..AI-009, AI-040, AI-047 |
| R6 | Optional cloud translation API (e.g., DeepL) with user's key | Page/selection translation | On user action or "always translate" rule | Text segments to translate, API key | Off | Settings → Translation → Engines | Planned | TRN-002 |
| R7 | Local translation model source (configured source, integrity hashes) | Download Bergamot language pairs on demand | Only on user request | Requested language pair file name | Off | Settings → Translation → Local models | Planned (P2) | TRN-009 |
| R8 | Google Safe Browsing (local-list mode, developer's own API key) | Hash-prefix list updates; prefix lookups on local match | Periodic list updates (interval dictated by the API's minimum-wait response); lookups only on prefix match | API key, hash prefixes only. Never full URLs (no Enhanced Protection) | Off unless API key configured; offered at first run | Settings → Privacy & Security → Safe Browsing | Planned (P1, ADR-0008) | SB-001, SB-002, DL-007 |
| R9 | Chromium CRLSet component (Google component updater) | Certificate revocation data (security) | Chromium default schedule | Component update request (Chromium-defined) | On (only component updater exception) | Settings → Privacy & Security → Advanced (toggle, to implement) | Planned — verify exact host in Phase 1 | PRIV-004 |
| R10 | Widevine CDM component (Google) | DRM module download | Only if user enables DRM | Component update request | Off | Settings → Advanced → DRM | Planned (P2, likely Blocked) | MED-004, PRIV-004 |
| R11 | Self-hosted crash collector (Crashpad upload) | Upload minidumps | Only manually or if user configures collector | Minidump (may contain memory) | Off | Settings → System → Crash reports | Planned (P2 server side) | SES-010, SRV-017 |
| R12 | DNS-over-HTTPS provider (Cloudflare, Quad9, NextDNS, custom) | Secure DNS | Per DNS resolution | DNS queries | Per setting (off / automatic / custom) | Settings → Privacy & Security → Secure DNS | Planned (Chromium feature) | SEC-022 |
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
| Google Translate (built-in) | Google translate hosts | Disabled | — |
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

Not idle, but seen while loading `https://www.google.com/` (`-StartUrl --veyra-start-url=…`, 60 s): a browser-initiated `GET https://content-autofill.googleapis.com/v1/pages/…` (Autofill server predictions, which PRIV-004 says must be disabled). Open item. No `/async/folae` request was seen in that run.

Also seen: the profile still gets `Variations`, `BrowserMetrics-spare.pma` and `segmentation_platform/ukm_db` files written locally (no upload observed). Feature `SegmentationPlatform` is now disabled; re-check.

## 2. Build-time downloads (developer machines and CI)

Not shipped to users, but recorded for supply-chain review (Section 15.4, SEC-041). Every download is pinned and hash-verified (BLD-004, BLD-005).

| # | Source | What | Pinned version | Verification | When | Related IDs | Status |
|---|---|---|---|---|---|---|---|
| B1 | `https://cef-builds.spotifycdn.com/` | CEF standard binary distribution, `windows64` | `158.0.3+g8c29be2+chromium-158.0.8127.18` | SHA-256 pinned in `cmake/cef_version.cmake` | Configure step / `tools/` fetch script | BLD-004, ARC-001 | Phase 1 |
| B2 | `https://cef-builds.spotifycdn.com/` | CEF standard binary distribution, `macosarm64` | `158.0.3+g8c29be2+chromium-158.0.8127.18` | SHA-256 pinned in `cmake/cef_version.cmake` | same | BLD-004, ARC-001 | Phase 1 |
| B3 | npm registry (`registry.npmjs.org`) | WebUI build tooling (Vite, TypeScript, framework) | lockfile | npm lockfile integrity hashes | `ui/` build — only if ADR-0001 = WebUI | BLD-011, ADR-0007 | Phase 1 (prototype) |
| B4 | vcpkg registry (GitHub `microsoft/vcpkg`) + upstream source archives | C++ dependencies (SQLite, libsodium, protobuf, spdlog/fmt, GoogleTest, …) | vcpkg baseline commit | vcpkg SHA-512 per port | Configure | BLD-005, ADR-0009 | Proposed |
| B5 | Rust toolchain (rustup / static.rust-lang.org) + crates.io | `adblock-rust`, `cxx` | pinned toolchain + `Cargo.lock` | Cargo checksums | Build | ADR-0005 | Proposed (Phase 2) |
| B6 | Filter-list snapshot sources (as R3) | Bundled first-launch snapshot | snapshot date | SHA-256 recorded at snapshot time | Release build | SHLD-003, LIC-005 | Planned |
| B7 | Go module proxy (`proxy.golang.org`) / sum DB | Sync server dependencies | `go.sum` | Go checksum DB | Sync server build | SRV-018, ADR-0003 | Planned (Phase 3) |
| B8 | Docker Hub / base image registry | Sync server and update-feed base images | digest-pinned | image digest | Server image build | SRV-001, UPD-005 | Planned (Phase 3) |
| B9 | GitHub Actions marketplace | CI actions | pinned by commit SHA | SHA pin | CI | TST-002 | Phase 1 |
| B10 | Chromium/CEF source (`chromium.googlesource.com`, CEF bitbucket/GitHub) | Custom source build for proprietary codecs | CEF branch matching pinned version | git commit hashes | Dedicated build machine | BLD-010, ADR-0006 | Phase 6 |
| B11 | Sparkle 2 / WinSparkle releases (or vcpkg) | Updater frameworks | pinned release | SHA-256 | Build | UPD-003, ADR-0004 | Phase 2 |

## Change procedure

1. Any PR adding a Veyra-initiated request adds/updates a row here **and** the privacy-test allow-list in the same PR (SEC-042 checklist).
2. Rows move from *Planned* to *Implemented* only when the code ships and the privacy test covers it.
3. Hostnames are recorded exactly (no wildcards unless unavoidable, with reason).
