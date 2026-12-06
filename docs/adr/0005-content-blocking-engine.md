# ADR-0005: Content-blocking engine & interception path

- **Status:** Accepted (2026-11-22, Shields v1; updated 2026-12-06 for Shields v2, see the end)
- **Date:** 2026-11-21 (created), 2026-11-22 (decided, validated on Windows)
- **Deciders:** developer (owner)
- **Related requirements:** SHLD-001..SHLD-011, PRIV-011, PRIV-012, PRIV-013, PRIV-017, PERF-022, PERF-011, SEC-008, LIC-005, BLD-005, SEC-040, INC-007, REL-004
- **Related ADRs:** ADR-0002 (Chrome style hooks), ADR-0009 (dependency management), ADR-0010 (feature plug-ins)

## Context

Shields must support EasyList / ABP / uBO filter syntax including cosmetic filtering and redirect resources (SHLD-001), default lists (SHLD-002) updated daily (SHLD-003), with **p99 ≤ 0.5 ms per request** and **≤ 40 MB engine memory** with default lists (SHLD-008, PERF-022). Lists are data parsed by a hardened parser — never code (SEC-008). Full uBlock Origin (MV2) is unavailable (EXT-008), so Shields replaces it.

Two sub-decisions: **which engine**, and **where to hook requests** in CEF Chrome style.

## Options

### Engine
| Option | Pros | Cons |
|---|---|---|
| **Brave `adblock-rust`** (chosen) | Mature, used in Brave at scale, uBO syntax, cosmetic + scriptlets, serialization for fast startup; MPL-2.0 | Adds a Rust toolchain to the build; FFI surface |
| Custom C++ engine | No new toolchain | Large effort, correctness risk, contradicts requirements 0.6 rule 3/4 |
| Chromium subresource_filter | In tree | Not exposed by CEF; limited syntax; no cosmetic filtering |
| MV3 extension (uBO Lite) | No code | declarativeNetRequest limits; not native; can't meet integrated UX |

### Interception path
| Option | Notes |
|---|---|
| `CefResourceRequestHandler::OnBeforeResourceLoad` (browser process, IO thread) | Chosen. Standard CEF hook, sees every request of a tab's browser |
| `CefRequestContextHandler::GetResourceRequestHandler` per context | Would also see requests without a browser (service workers); not needed for v1 |
| Cosmetic filtering via renderer-side injection (CefRenderProcessHandler) | No synchronous way to get per-URL selectors into the renderer at document start; injection from the browser process chosen instead (below) |

## Decision

**Brave's `adblock-rust` (crate `adblock` 0.13.6, MPL-2.0) behind a plain C ABI, network blocking in `OnBeforeResourceLoad` on the IO thread, cosmetic filtering injected by the browser process on each frame's load start.**

- **Build.** `app/services/shields/rust/` is a tiny crate (`veyra_shields`, `staticlib`) exposing `extern "C"` functions (`shields_ffi.h`): engine from list texts, (de)serialize, check a request → `{block, exception, important, third_party, redirect}`, cosmetic resources for a URL. Every entry point catches panics (`catch_unwind`, `panic = "unwind"`), so an engine bug degrades to "no match" (REL-004). No `cxx`: a plain C ABI needs no code generator. The toolchain is pinned in `rust-toolchain.toml` (1.100.0), crates by the committed `Cargo.lock` (`cargo build --release --locked`); `cmake/Rust.cmake` finds cargo (`CARGO`, PATH, `~/.cargo/bin`), fails with a clear message if it is missing or the version differs, builds into `<build>/rust-target` and exposes the imported target `veyra_shields_rust`. The static MSVC CRT (`+crt-static`) matches CEF's `/MT`. adblock is built **without** its default `single-thread` feature, so its `Engine` is `Send + Sync` and the IO thread can match without a Veyra-side lock.
- **Service.** `app/services/shields/` (CEF-free, unit tested) holds one process-wide `ShieldsService` shared by all profiles (memory budget): a *standard* engine (every enabled Standard list) loaded at startup, an *aggressive* engine (annoyance list) loaded only when a page is first checked at the Aggressive level. Engines are cached serialized in `<user data>/Shields/engine-<kind>.dat` with a key (list files' size + mtime, engine version), so a normal start deserializes; compiling and loading always run on the service's worker thread. Lists: bundled snapshot in `resources/shields/lists/` + downloaded copies in `<user data>/Shields/lists/`; uBO's `!#if` preprocessor directives are applied in C++ (`PreprocessFilterList`).
- **Updates.** `app/features/shields/list_updater.cc`: every 24 h (first check ≥ 5 min after startup, retry after 1 h on failure) each enabled list is fetched with `CefURLRequest` on the global context, with `If-None-Match` / `If-Modified-Since`, no cookies or stored credentials, HTTP cache bypassed; a response that is not HTTP 200 with a plausible list (`LooksLikeFilterList`: not HTML, no NUL bytes, ≥ 20 rules, ≤ 16 MB) keeps the last good copy. Endpoints: `docs/NETWORK_ENDPOINTS.md` R3.
- **Per profile** (the `shields` feature, `app/features/shields/`): global level and toggles in `host.Prefs()` (`shields.level`, `shields.stripTrackingParams`, `shields.gpc`), allowlist / blocklist / per-site levels in `<profile>/Veyra/shields.db`, a memory-only overlay for per-site changes made in private windows, per-tab counters (never stored).
- **Levels (SHLD-005).**
  - *Off:* nothing (no blocking, no cosmetic filtering, no parameter stripping).
  - *Standard (default):* EasyList, EasyPrivacy, uBO filters / privacy / unbreak / quick fixes, Peter Lowe's list, EasyList Cookie. A blocking match cancels the request only if it is **third-party** (different eTLD+1 than the tab's page) or the rule is `$important`; the custom blocklist always applies. This keeps generic rules away from a site's own resources (the main source of breakage). Cosmetic filtering on (cookie banners included).
  - *Aggressive:* Standard plus Fanboy's Annoyance List (social widgets, newsletter pop-ups, notification prompts) and blocking of first-party requests too.
  - Private windows: at least Standard (INC-007); a per-site "off" still applies.
- **Network.** `Feature::GetResourceRequestHandler` returns the profile's `ShieldsRequestHandler`. The level comes from the tab's top-level page (`browser->GetMainFrame()->GetURL()`), the match uses that page as source URL. Blocked → `RV_CANCEL`; blocked with a redirect resource (bundled set: `noop.js`, `noop.txt`, `empty`, `noop.html`, `noop.css`, `noop.json`, `1x1.gif`, `2x2.png`, `3x2.png`, `32x32.png` and their uBO aliases) → served from memory by `GetResourceHandler` (with `Access-Control-Allow-Origin: *`). A tab's main-frame document is never blocked in v1. Main-frame navigations get tracking parameters removed with `request->SetURL` (PRIV-012); every request gets `Sec-GPC: 1` while GPC is on (PRIV-013).
- **Cosmetic filtering.** `Feature::OnFrameLoadStart` (new hook, from `CefLoadHandler::OnLoadStart`, every frame): the hostname-specific and generic non-class/id hide selectors for the frame's URL are injected with `frame->ExecuteJavaScript` as a constructed stylesheet (`document.adoptedStyleSheets`), one rule per selector so an invalid selector only drops its own rule. CEF has no isolated-world API, so the code runs in the page's **main world**: a page can see or remove the stylesheet; nothing of the internal bridge is exposed (the injected code is a self-contained literal). Generic class/id rules (`##.ad`, ~15k rules) need a DOM-observing script that queries the engine; without a private channel from web pages to the browser that would mean exposing a query function to every page, so they are not applied in v1.
- **GPC in JavaScript.** `navigator.globalPrivacyControl` is defined at document start in the renderer (`CefRenderProcessHandler::OnContextCreated`, before any page script) for http(s) frames, when the renderer was launched with `--veyra-gpc` (set by `OnBeforeChildProcessLaunch` from the setting). A change applies to renderer processes started afterwards; with several profiles the most recently applied profile's setting wins (the header is exact per profile). Workers do not get the property. Chromium 158 also ships `GlobalPrivacyControl*` features (`enable-global-privacy-control[-api]` flags), process-wide and not toggleable at runtime; revisit if per-profile control becomes possible.

## Validation (Windows 11, CEF 158.0.3, MSVC 14.51, rustc 1.100.0, 2026-11-22)

Benchmark: `out/<preset>/tests/unit/veyra_shields_bench.exe` (`tests/perf/shields_bench.cc`): the standard lists of the bundled snapshot (6.9 MB of text), 100,000 synthetic requests (hosts from the lists' own `||host^` rules ~30 %, first-party ~15 %, common CDN/site hosts ~55 %, ad/analytics/static paths, 60 source pages, 8 resource types; 39 % blocked), timed per call through `ShieldsService::Check` (the IO-thread path), after a 5,000-request warm-up. Three runs; ranges given. End-to-end: `tests/shields/shields_e2e.ps1` (`--veyra-shields-test`).

| # | Measurement / verification | Method | Target | Result (Win) | Result (Mac) | Date / CEF |
|---|---|---|---|---|---|---|
| 1 | Baseline hook overhead: empty `OnBeforeResourceLoad` handler, page-load time on 20-tab corpus vs. no handler | PERF_REFERENCE | record (ms, %) | **Not measured** in this round (needs the page-load corpus; follow-up) | — | — |
| 2 | Per-request decision latency with adblock-rust + default lists (p50/p95/p99) | microbenchmark, 100k synthetic requests | p99 ≤ 0.5 ms | **p50 7.8–8.3 µs, p95 12.9–15.0 µs, p99 16–26 µs** (0.016–0.026 ms), p99.9 65–173 µs, mean 8–10 µs; rare single outliers 0.4–17 ms (OS scheduling, seen once per run at most) | not built | 2026-11-22 / 158.0.3 |
| 3 | Engine memory with default lists (SHLD-002) loaded | process private bytes delta | ≤ 40 MB | **Standard engine 8.8–9.9 MB** after load (compile peak +11.6 MB, transient, worker thread). Aggressive engine, only when used: +4.6–5.6 MB. Total ≤ 16 MB | not built | 2026-11-22 / 158.0.3 |
| 4 | Cold engine load from serialized cache vs. compile from text | timer | load ≪ compile; record both | **Deserialize 3.8–4.6 ms; cached startup load (read 9.5 MB file + deserialize) 60–65 ms; compile 148–159 ms (bench), 234–283 ms in the app** (worker thread, concurrent with startup); serialize 5 ms. Serialized: standard 9.5 MB, aggressive 2.9 MB | not built | 2026-11-22 / 158.0.3 |
| 5 | Hook sees: subframes, XHR/fetch, WebSocket, service-worker fetches, extension-initiated requests, preload/prefetch | local fixture (`--veyra-shields-test`) | list which are visible | **Seen:** main frame, images, scripts, same-origin and cross-origin `fetch` (Sec-GPC added without a CORS preflight). **Not seen:** requests without a browser (service-worker fetches; `VeyraWindow::GetResourceRequestHandler` returns null without a browser). **Not tested yet:** subframes, WebSocket, extension-initiated, preload/prefetch (handled by type mapping; to verify) | — | 2026-11-22 / 158.0.3 |
| 6 | Redirect resources (e.g., noop.js) can be served from bundled data | e2e | works | **Works:** `$redirect=noop.js` served by `GetResourceHandler`, the page's `<script>` fires `onload` | — | 2026-11-22 |
| 7 | Cosmetic filter injection without page breakage on fixture pages | e2e | elements hidden | **Works** (main world, constructed stylesheet): the test element is `display: none`. No isolated world in CEF (see Decision). Generic selectors per page: ~970 (non class/id) | — | 2026-11-22 |
| 8 | Rust toolchain builds in CMake/Ninja on Win (MSVC 14.51) and Mac (Apple Clang), static link | build | builds reproducibly | **Win: yes** (`--locked`, static CRT, linked into `veyra.dll` and the unit tests). Mac: CMake written (`aarch64-apple-darwin`, `libveyra_shields.a`, CoreFoundation/Security), **not built** | not built | 2026-11-22 |
| 9 | Binary size added | build | record | **veyra.dll 3,173,376 → 6,439,424 bytes (+3.1 MiB)**, release, thin LTO. Bundled lists: 9.1 MB on disk (`resources/shields`). Per user data dir: 9.5 MB standard cache (+2.9 MB aggressive) | — | 2026-11-22 |

## Consequences

- Rust (pinned toolchain) is a build requirement on both machines and CI (`.github/workflows/windows.yml` installs it). Licenses in `THIRD_PARTY_NOTICES.md`.
- Filter-list downloads are runtime endpoints (`docs/NETWORK_ENDPOINTS.md` R3, `tests/privacy/allowed_hosts.txt`); bundled snapshots carry license attribution (LIC-005). Refreshing the snapshot is a manual step (update the files and `snapshot.json`).
- Filter-list parsing is a fuzz target (SEC-040) — not done yet; the parser is adblock-rust's, our preprocessor and sanity checks are unit tested.
- v1 gaps (`docs/KNOWN_GAPS.md` row 5): scriptlets (SHLD-006), procedural cosmetic filters, generic class/id hide rules, `$removeparam` / `$csp`, element picker / custom rules editor (SHLD-007), user-added list URLs, sync (SHLD-010), service-worker requests, main-world injection.
- Debug builds (`/MTd`) link a release-CRT Rust library; only the Release presets are verified.

## Update: Shields v2 (2026-12-06)

Same engine and interception path; most v1 gaps closed (`docs/bridge/shields.md`, STATUS SHLD-006/007/010):

- **Scriptlets.** Veyra's own scriptlet library (`app/services/shields/rust/js/`, 63 scriptlets with uBO names
  and aliases, no GPL code), registered as adblock-rust resources. The lists' `+js` rules are packed (zstd) into
  each tab's CEF `extra_info`; the renderer builds small engines from them and runs the matching scriptlets in
  `CefRenderProcessHandler::OnContextCreated` of every http(s) frame: the page's main world, before any page
  script (CEF has no isolated world). This is the earliest point CEF offers; `frame->ExecuteJavaScript` from the
  browser (v1 cosmetics) can run after the page's first scripts. Trusted scriptlets only from the uBO lists.
  Freshness: the content agent's first message carries the generations it ran with; stale renderers get process
  messages, and a frame that missed its scriptlets is loaded once more.
- **Cosmetics.** A content agent (`rust/js/agent.js`) replaces the v1 stylesheet injection: hide selectors,
  procedural filters and actions, and generic class/id rules (the agent reports the classes and ids it sees over
  CEF process messages, not a page-visible API; throttled mutation observer).
- **Network.** `$removeparam`; user `@@` exceptions in their own engine (adblock-rust reports an exception only
  together with a matching block rule). `$csp` / `$header` are not applied: CEF cannot rewrite response headers
  without proxying the response.
- **Crate feature.** adblock `css-validation` is on (procedural selectors are parsed, not passed through as CSS):
  adds cssparser, selectors, dtoa-short (MPL-2.0) and MIT/Apache crates (`THIRD_PARTY_NOTICES.md`).
- Still open: user-added list URLs (SHLD-002), service-worker requests without a tab, sync of `shields.db`.
