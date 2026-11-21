# Veyra Architecture (living overview)

Short orientation for contributors. Requirements: [`requirements.md`](../requirements.md) (Sections 5–6). Decisions: [`docs/adr/`](adr/README.md). Status: [`docs/STATUS.md`](STATUS.md). Last updated 2026-11-21 (Phase 1 start — nothing below is implemented yet; it describes the target and the Phase 1 prototype).

## Process model

Veyra is a C++20 application embedding Chromium via **CEF** (pinned `158.0.3+g8c29be2+chromium-158.0.8127.18`, standard binary distributions `windows64` / `macosarm64`). Chromium's multi-process model is preserved unchanged (ARC-002, SEC-001, SEC-002):

| Process | Runs | Trust |
|---|---|---|
| **Browser process** | Veyra app core, services, CEF client handlers, CEF Views windows, platform layer | Trusted |
| **UI renderer** | `veyra://ui/…` internal WebUI (if ADR-0001 keeps WebUI); target one per profile | Semi-trusted: Veyra code, but its messages are validated like any renderer's (SEC-009) |
| **Web renderers** | Web pages, sandboxed, site-per-process | Untrusted |
| **GPU, network service, utility** (audio, storage, …) | Chromium services, sandboxed where Chromium sandboxes them | Chromium-managed |
| **Extension processes** | MV3 extensions (Chrome style, ADR-0002) | Untrusted |

On macOS the helper processes are the standard CEF helper app bundles inside `Veyra.app`. Veyra's own HTTP (sync, updates, AI, filter lists) runs in the browser process but goes through Chromium's network service (ARC-007).

## Window layout (ADR-0002, Windows implemented)

```
┌──────────────────────────────── Veyra window (CEF Views, Alloy) ─────────────────────────────┐
│ ┌── sidebar: Alloy BrowserView ───────┐ ┌── tab area: empty CefPanel (placeholder) ─────────┐ │
│ │ veyra://ui/index.html               │ │ ┌── native TabContainer (Win32 child HWND) ─────┐ │ │
│ │  [←] [→] [⟳]                        │ │ │ Chrome-style browser per tab, each a native   │ │ │
│ │  [ address field              ]     │ │ │ child window (CreateBrowser + SetAsChild);    │ │ │
│ │  ▸ Tab 1 (active)                   │ │ │ only the active tab's window is shown         │ │ │
│ │  ▸ Tab 2                            │ │ └────────────────────────────────────────────────┘ │ │
│ │  [+ new tab]                        │ │  container follows the panel's bounds (DIP→px)     │ │
│ └─────────────────────────────────────┘ └────────────────────────────────────────────────────┘ │
└───────────────────────────────────────────────────────────────────────────────────────────────┘
        ▲  window.cefQuery(JSON)                ▲ CefClient handlers (VeyraWindow)
        └──────── CefMessageRouter ─────────────┴──► browser process
```

- Why native child windows: CEF allows only one Chrome-style *BrowserView* per window, but Chrome style is what brings extensions, the Chrome PDF viewer, permission bubbles and print preview (ADR-0002).
- Code: `app/core/veyra_window.cc` (tab model, lifecycle, bridge), `app/platform/tab_host.h` + `app/platform/win/tab_host_win.cc` (container, show/hide, resize, destroy). macOS: `tab_host_mac.mm` is a stub — not implemented yet.
- Tab browsers are created one at a time (OnAfterCreated is matched to the requesting tab); closing one tab destroys its own native window (returning false from DoClose would close the whole window); a window close re-requests itself from OnBeforeClose because asynchronously closing tabs (e.g. PDF) don't re-trigger CanClose.
- **Extensions (EXT-003):** `app/core/extension_registry.cc` reads installed extensions from the profile (`Secure Preferences` + manifests, on a file thread); the sidebar shows them above the footer; `app/core/extension_popup.cc` shows an action popup in its own frameless Chrome-style window (one Chrome-style BrowserView per window is allowed). Browsers Chromium opens by itself (e.g. `chrome.tabs.create`) are adopted as Veyra tabs (`AdoptingClient` in `veyra_app.cc`).
- `--veyra-alloy-tabs` switches tabs to Alloy style (fallback; permission requests are then auto-denied).
- `--veyra-self-test` runs a scripted open/switch/close/resize/quit sequence and logs `SELFTEST … PASS|FAIL` lines.
- Vertical tabs on the **left** (VT-001); right-side tool panels (SB-010) come later.
- **Bridge:** CEF message router (`window.cefQuery` ↔ `CefMessageRouterBrowserSide`) carrying versioned JSON messages, e.g. `{"v":1,"type":"tab.activate","id":…}`. The browser process validates origin (`veyra://ui` main frame), type, size and profile before acting (ARC-005, SEC-009); results/events flow back to the UI.
- Web content can never reach the bridge or draw over the sidebar (ARC-003, SEC-006).
- Whether the WebUI sidebar survives depends on the **PERF-013** measurement (≤ 80 MB first window, ≤ 15 MB per extra window) — ADR-0001. Fallback: the same layout with native CEF Views controls.

## Module map (requirements 6.3)

| Path | Contents |
|---|---|
| `app/core/` | AppController, WindowManager, TabModel, ProfileManager, CommandRegistry (ARC-006), SessionService, SettingsService |
| `app/services/` | bookmarks, history, downloads, reading_list, shields, sync_client, ai, translate, updater, passwords, themes, permissions — behind interfaces, testable without CEF (ARC-011) |
| `app/ui_host/` | CEF Views windows, browser views, UI bridge (message router handlers) |
| `app/platform/win/`, `app/platform/mac/` | OS-specific code behind interfaces with stubs (PLT-008); Objective-C++ only in `mac/` (BLD-001). `platform/linux/` later (PLT-010) |
| `app/resources/` | Icons (generated from `branding/`, THM-012), packed UI bundle, default filter-list snapshot |
| `ui/` | Internal WebUI source (TypeScript + Vite; framework per ADR-0007) — only if ADR-0001 = WebUI |
| `sync-server/` | Go + SQLite sync server, Dockerfile, `docker-compose.yml` (ADR-0003) |
| `proto/` | Protobuf schemas shared by client and server |
| `tests/` | `unit/`, `integration/`, `e2e/` (Playwright), `privacy/`, `security/`, `perf/`, `sync-sim/` |
| `tools/` | Fetch CEF (pinned + SHA-256), package, sign, release scripts |
| `cmake/` | CMake modules, `cef_version.cmake` (BLD-004) |
| `docs/` | ADRs, STATUS, ARCHITECTURE, THREAT_MODEL, KNOWN_GAPS, NETWORK_ENDPOINTS, PERF_REFERENCE |

Build: CMake ≥ 3.28 + Ninja with presets `win-x64-{debug,release}`, `mac-arm64-{debug,release}` + `asan` variants (BLD-002). Windows dev toolchain: VS Build Tools 2026 (MSVC 14.51) with bundled CMake/Ninja; Node 20 (WebUI build only); Python 3.13 (tooling). C++ dependencies per ADR-0009 (vcpkg manifest mode recommended).

## Data locations (requirements 5.4)

| Data | Storage | Windows | macOS |
|---|---|---|---|
| Cookies, cache, IndexedDB, localStorage, service workers, permissions | Chromium-managed | `%LOCALAPPDATA%\Veyra\User Data\<Profile>` | `~/Library/Application Support/Veyra/<Profile>` (caches: `~/Library/Caches/Veyra/<Profile>`) |
| Bookmarks, history, downloads list, reading list, sessions, settings, sync metadata, AI chat history | Veyra SQLite, WAL, one DB per domain per profile (ARC-020) | profile directory | profile directory |
| Secrets (sync keys, AI API keys, vault key) | OS keystore (ARC-022) | DPAPI / Credential Manager | Keychain |
| Logs, crash dumps | Rotated local files (REL-007, SES-010) | `%LOCALAPPDATA%\Veyra\Logs`, `…\Veyra\Crashpad` | under `~/Library/…/Veyra/Logs`, `…/Veyra/Crashpad` (exact base dir TBD in Phase 1) |
| Private windows | In-memory request context, nothing on disk (ARC-008, INC-001) | — | — |
| App install | Per-user, no admin (PLT-006) | `%LOCALAPPDATA%\…\Veyra` (exact path per ADR-0004) | `/Applications/Veyra.app` or `~/Applications` |

Each profile has its own `CefRequestContext` (ARC-008). Sync server data lives on a named Docker volume on the mini PC (SRV-002), reachable only over Tailscale (SRV-003); the signed update feed is served from the same box (UPD-005).
