# ADR-0005: Content-blocking engine & interception path

- **Status:** Proposed (decide in Phase 2; interception overhead measured in Phase 1 — SHLD-009)
- **Date:** 2026-11-21 (created)
- **Deciders:** developer (owner)
- **Related requirements:** SHLD-001..SHLD-011, PRIV-011, PRIV-012, PRIV-017, PERF-022, PERF-011, SEC-008, LIC-005, BLD-005, SEC-040
- **Related ADRs:** ADR-0002 (Chrome style hooks), ADR-0009 (dependency management)

## Context

Shields must support EasyList / ABP / uBO filter syntax including cosmetic filtering and redirect resources (SHLD-001), default lists (SHLD-002) updated daily (SHLD-003), with **p99 ≤ 0.5 ms per request** and **≤ 40 MB engine memory** with default lists (SHLD-008, PERF-022). Lists are data parsed by a hardened parser — never code (SEC-008). Full uBlock Origin (MV2) is unavailable (EXT-008), so Shields replaces it.

Two sub-decisions: **which engine**, and **where to hook requests** in CEF Chrome style.

## Options

### Engine
| Option | Pros | Cons |
|---|---|---|
| **Brave `adblock-rust` via `cxx` FFI** (recommended) | Mature, used in Brave at scale, uBO syntax, cosmetic + scriptlets, serialization for fast startup; MPL-2.0 | Adds Rust toolchain + cxx bridge to the build; FFI surface |
| Custom C++ engine | No new toolchain | Large effort, correctness risk, contradicts requirements 0.6 rule 3/4 |
| Chromium subresource_filter | In tree | Not exposed by CEF; limited syntax; no cosmetic filtering |
| MV3 extension (uBO Lite) | No code | declarativeNetRequest limits; not native; can't meet integrated UX |

### Interception path
| Option | Notes |
|---|---|
| `CefResourceRequestHandler::OnBeforeResourceLoad` (browser process, IO thread) | Standard CEF hook; overhead per request to measure; does it see service-worker and extension requests? |
| `CefRequestContextHandler::GetResourceRequestHandler` per context | Same mechanism, per-profile engine instance |
| Cosmetic filtering via renderer-side injection (CefRenderProcessHandler / isolated world scripts) | Needed for element hiding & scriptlets; must not weaken isolation |

## Decision

**Not yet decided.** Recommendation: `adblock-rust` via `cxx`, network blocking in `OnBeforeResourceLoad` on the IO thread, cosmetic filters injected into isolated worlds; engine compiled off the UI thread and cached serialized (SHLD-008).

## Phase 1 validation checklist

| # | Measurement / verification | Method | Target | Result (Win) | Result (Mac) | Date / CEF |
|---|---|---|---|---|---|---|
| 1 | Baseline hook overhead: empty `OnBeforeResourceLoad` handler, page-load time on 20-tab corpus vs. no handler | PERF_REFERENCE | record (ms, %) | | | |
| 2 | Per-request decision latency with adblock-rust + default lists (p50/p95/p99) on recorded request log (≥ 50k requests) | microbenchmark | p99 ≤ 0.5 ms | | | |
| 3 | Engine memory with default lists (SHLD-002) loaded | process private bytes delta | ≤ 40 MB | | | |
| 4 | Cold engine load from serialized cache vs. compile from text | timer | load ≪ compile; record both | | | |
| 5 | Hook sees: subframes, XHR/fetch, WebSocket, service-worker fetches, extension-initiated requests, preload/prefetch | local fixture | list which are visible | | | |
| 6 | Redirect resources (e.g., noop.js) can be served from bundled data | prototype | works | | | |
| 7 | Cosmetic filter injection into isolated world without page breakage on fixture pages | prototype | elements hidden | | | |
| 8 | Rust toolchain + cxx builds in CMake/Ninja on Win (MSVC 14.51) and Mac (Apple Clang), static link | build | builds reproducibly | | | |
| 9 | Binary size added | build | record | | | |

## Consequences

- Adopting adblock-rust adds a **Rust toolchain** (pinned version) to both build machines and CI, plus `cxx`; documented in `THIRD_PARTY_NOTICES.md` (MPL-2.0).
- Filter-list downloads become runtime endpoints in `docs/NETWORK_ENDPOINTS.md`; bundled snapshots carry license attribution (LIC-005).
- Filter-list parsing is a fuzz target (SEC-040).
- If hook coverage (#5) is incomplete, document the gap and its privacy impact in `docs/KNOWN_GAPS.md`.
