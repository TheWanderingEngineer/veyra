# Veyra — Feature Status

> Source of truth for requirements: [`requirements.md`](../requirements.md). This file tracks **implementation status only**.
> Status values follow requirements Section 0.4: Planned · In Progress · Implemented · Tested · Experimental · Blocked · Won't Do.
> Last updated: 2026-12-14 (0.3.7 round: secure DNS default, HTTPS-Only, local dangerous-site lists, site storage cleared with cookies, CRLSet/CT list from the own feed, hover submenus, new tab layouts/clocks/favorites). Before: 2026-11-29 (Mac GPU back on (WebGL scenes, smooth video), Alloy-tab context menu CTX-001, keystore refusals never sign out (SYNC), old copies of this device hidden, link-click setting TAB-015, stepped sidebar animations PERF-006, stable Mac release signature). Earlier: 2026-11-27 (Veyra Vault + Stash v1: server 0.3.0 (deployed 2026-11-28), client, `veyra://vault`, Stash popover, VLT-*/STH-*; Mac auto-updates UPD-003; background tab flash TAB-001; dark-theme canvas for pages without a background THM-001/EXT-003). Earlier: 2026-11-26 (evening: other devices' tabs in the sidebar (SYNC-011), collapsed rail menus at full width + Expand sidebar button (VT-002), crash on closing a tab with a page dropdown open fixed (KNOWN_GAPS #15)). Earlier the same day: (closing the last tab, or the last unpinned tab, closes the window (PIN-002 pins kept), the last window quits, macOS keep-running setting: TAB-001, WIN-001, TAB-003, STR-002; sync gaps: SYNC-002, 010, 013, 014, 027, 043, 046, 049, PWD-004: key rotation started here, zstd uploads, veyra://sync-internals, metered networks, store-unavailable retries, password first-sync dedupe, history rule IDs). Earlier the same day: (SYNC-011 tabs from other devices, SYNC-012 send tab to device; round 12, macOS: sync client and password manager built and checked on a Mac, Mac notes in ARC-022, PWD-002..004, SYNC-001..003, 006, 022, 025..027, 029, 030; statuses unchanged). Earlier the same day: (sync engine rows SYNC-001..010, 013, 020..030, 040, 044, PWD-004: Windows client of Veyra Sync with accounts, Settings -> Sync, libsodium, OS keystore). Earlier the same day: (sync server rows SRV-* and SYNC-022/025/026 after round 11: accounts with username and password, server 0.2.0 deployed). Before: 2026-11-25 (after Phase 2 round 10: Veyra name in Chromium's UI strings, Back/Forward history menus, sidebar menu dismissal, recently closed removal, shared form controls, six adjustable finishes, tab groups redesign, ambient sounds from YouTube links, security and privacy audit). Requirement IDs tracked: **570** active, 2 withdrawn/deferred.

**Where things stand (2026-12-15):** version **0.3.10** (Mac updater no longer blocked by the Claude connector; 0.3.9: Shields first-start wait, tab drag fix, Mac Chrome-style tabs opt-in) is shipped on **Windows 11 x64** and **macOS** (both auto-update from the mini PC; history in `docs/HANDBOOK.md` §5). Older note: Phase 1 and Phase 2 rounds 1–12 merged; version **0.2.1** shipped on **Windows 11 x64** and installed by hand on **macOS** (Apple Silicon; builds, unit and e2e tests pass there, real input fixed 2026-11-26; Alloy tabs, no updater, no H.264 yet). **CI has never run** (`.github/workflows/windows.yml` is written but has not run). So no cross-platform row can be *Implemented* and no row can be *Tested* yet. Rows marked "In Progress" that work on Windows say so in Notes ("Win: …"). Evidence: `Covers:` tags in `tests/` and `app/`, the integration switches `--veyra-self-test`, `--veyra-private-test` (run by `tests/privacy/private_disk_diff.ps1`), `--veyra-profile-test` and `--veyra-shields-test` (run by `tests/shields/shields_e2e.ps1`), `docs/PHASE1_SUMMARY.md`, ADR-0005/0010/0011, `docs/bridge/` and the security and privacy audit `docs/audits/2026-11-25-security-privacy.md`.

| Status | Rows |
|---|---|
| Planned | 184 |
| In Progress | 424 |
| Implemented · Done | 27 (Done: PRIV-021, PRIV-022, PRIV-023; PLT-001, Windows-only; SRV-001, 002, 005, 006, 007, 010–016, 018 and VLT-040, 042–046, 048–051, Server-only) |
| Tested | 0 |
| Experimental · Blocked · Won't Do | 3 (Blocked: UI-030, OSW-006; Won't Do: SAFE-002) |
| **Total active** | **638** |

**Rules**

- Never mark a row beyond its real status (requirements 0.4, 0.6 #9). *Implemented* means verified manually on Windows 11 x64 **and** macOS arm64 unless the Platforms column says otherwise; *Tested* means automated tests pass in CI on all listed platforms.
- **Tests** column: path or name of the test(s) carrying `// Covers: <ID>`; `manual` with a reason if manual-only (TST-001).
- Update a row in the same change that adds or changes the feature. Notes name the platform state (`Win: …`, `Mac: not compiled`) and what is still missing; keep them to one line. Notes starting with "Phase 1" are from the foundation spike and still accurate.
- Keep the summary table above in sync with the rows (count with a script, not by hand).
- Platforms: `Win` = Windows 11 x64, `Mac` = macOS Apple Silicon, `Server` = Go sync server (Docker on mini PC), `Linux` = post-1.0.
- When requirements.md adds an ID, add a row here in the same section. Regenerate-check: every `**AREA-NNN**` in requirements.md must appear exactly once in this file (bold `**ADR-NNN**` references are decisions, not requirement IDs; struck IDs go under Withdrawn / Deferred).

## Contents

- [4. Target Platforms](#4-target-platforms) (8)
- [5.2 Architecture Requirements](#52-architecture-requirements) (12)
- [5.4 Data Storage Layout](#54-data-storage-layout) (3)
- [6.1 Toolchain](#61-toolchain) (11)
- [7.1 Windows](#71-windows) (9)
- [7.2 Tabs](#72-tabs) (13)
- [7.3 Pinned Tabs](#73-pinned-tabs) (3)
- [7.4 Tab Groups](#74-tab-groups) (6)
- [7.5 Vertical Tabs](#75-vertical-tabs) (5)
- [7.6 Tab Memory Management (critical for RAM goals)](#76-tab-memory-management-critical-for-ram-goals) (7)
- [7.7 Workspaces & Split View](#77-workspaces--split-view) (3)
- [7.8 Page Features](#78-page-features) (12)
- [7.9 Context Menus](#79-context-menus) (4)
- [7.10 Drag & Drop](#710-drag--drop) (3)
- [8. Address Bar (Omnibox) & Search](#8-address-bar-omnibox--search) (15)
- [9. New Tab Page & Startup](#9-new-tab-page--startup) (7)
- [10.1 Bookmarks](#101-bookmarks) (8)
- [10.2 History](#102-history) (7)
- [10.3 Downloads](#103-downloads) (7)
- [10.4 Reading List](#104-reading-list) (3)
- [11.1 Profiles](#111-profiles) (9)
- [11.2 Private Browsing](#112-private-browsing) (8)
- [12. Session Restoration & Crash Recovery](#12-session-restoration--crash-recovery) (10)
- [13. PDF, Media, Codecs & DRM](#13-pdf-media-codecs--drm) (9)
- [13.1 Ambient Sounds & Music Player](#131-ambient-sounds--music-player) (13)
- [14. Extensions](#14-extensions) (9)
- [15.1 Security Invariants (non-negotiable, tested on every build)](#151-security-invariants-non-negotiable-tested-on-every-build) (9)
- [15.2 Secure Navigation & Web Security](#152-secure-navigation--web-security) (8)
- [15.3 Per-Site Permissions & Cookie Controls](#153-per-site-permissions--cookie-controls) (8)
- [15.5 Secure Development](#155-secure-development) (5)
- [16.1 No Telemetry & Minimal Outbound Traffic](#161-no-telemetry--minimal-outbound-traffic) (4)
- [16.2 Anti-Tracking](#162-anti-tracking) (11)
- [16.3 Ad & Tracker Blocking Engine (Shields)](#163-ad--tracker-blocking-engine-shields) (11)
- [16.4 Safe Browsing (malware/phishing protection)](#164-safe-browsing-malwarephishing-protection) (4)
- [17. Passwords, Passkeys & Autofill](#17-passwords-passkeys--autofill) (10)
- [18.3 Sync Requirements](#183-sync-requirements) (15)
- [18.4 End-to-End Encryption](#184-end-to-end-encryption) (11)
- [18.5 Offline Operation, Conflicts & Recovery](#185-offline-operation-conflicts--recovery) (10)
- [19.1 Deployment](#191-deployment) (7)
- [19.2 Server Behavior](#192-server-behavior) (9)
- [20.1 Providers & Models](#201-providers--models) (9)
- [20.2 AI Panel & Context](#202-ai-panel--context) (10)
- [20.3 AI Features](#203-ai-features) (10)
- [20.4 AI Safety, Privacy & Prompt-Injection Defense](#204-ai-safety-privacy--prompt-injection-defense) (9)
- [21. Translation](#21-translation) (11)
- [22.1 Design Language](#221-design-language) (9)
- [22.2 Themes](#222-themes) (13)
- [22.3 Layout, Toolbar & Sidebar](#223-layout-toolbar--sidebar) (7)
- [22.4 Keyboard Shortcuts & Command Palette](#224-keyboard-shortcuts--command-palette) (7)
- [22.5 Animations & Motion](#225-animations--motion) (4)
- [22.6 Accessibility](#226-accessibility) (6)
- [22.7 Internationalization](#227-internationalization) (4)
- [22.8 Internal Pages](#228-internal-pages) (3)
- [22.9 Notifications, Prompts & Dialogs](#229-notifications-prompts--dialogs) (4)
- [22.10 Error & Interstitial Pages](#2210-error--interstitial-pages) (3)
- [22.11 Main Menu](#2211-main-menu) (2)
- [22.12 Onboarding](#2212-onboarding) (3)
- [22.13 Import](#2213-import) (3)
- [23.1 Windows 11](#231-windows-11) (10)
- [23.2 macOS](#232-macos) (10)
- [24.2 Budgets](#242-budgets) (19)
- [24.3 Efficiency Requirements](#243-efficiency-requirements) (6)
- [25. Reliability, Data Integrity & Diagnostics](#25-reliability-data-integrity--diagnostics) (9)
- [26. Updates & Release Engineering](#26-updates--release-engineering) (11)
- [27.2 Test Requirements](#272-test-requirements) (10)
- [27.3 Sync Simulation Tests (detail)](#273-sync-simulation-tests-detail) (5)
- [31. Licensing & Legal](#31-licensing--legal) (8)
- [33.1 Vault — client and UI](#331-vault--client-and-ui) (25)
- [33.2 Vault — server](#332-vault--server) (12)
- [33.3 Stash](#333-stash) (11)
- [36. Built-in VPN (Veyra only)](#36-built-in-vpn-veyra-only) (12)
- [Withdrawn / Deferred](#withdrawn--deferred)

## 4. Target Platforms

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| PLT-001 | P0 | Run on Windows 11 x64 | Implemented | Win | tests/security/check_sandbox.ps1; --veyra-self-test | Win-only row: builds (tools/build.ps1) and runs on Windows 11 x64 build 26200; Phase 1 + Phase 2 rounds 1-3 merged. CI never run |
| PLT-002 | P0 | Run on macOS Apple Silicon | In Progress | Mac | tests/window/mac_input_e2e_mac.sh (--veyra-mac-input-test) | Mac: builds and runs on an M2 (docs/MAC_BUILD.md); 2026-11-26 real clicks into pages and typing into pages / the address field fixed (they did nothing; CDP-driven tests had hidden it), checked with posted NSEvents, not yet re-checked by hand; tabs still Alloy (KNOWN_GAPS #14) |
| PLT-004 | P0 | Minimum macOS version policy | In Progress | Mac | — | app/mac/Info.plist.in sets LSMinimumSystemVersion 13.0; never built |
| PLT-006 | P0 | Per-user Windows install, no admin | In Progress | Win | tests/unit/update_*_test.cc; tests/update/update_e2e.ps1 | Win: per-user install to %LOCALAPPDATA%\Programs\Veyra, asInvoker, no admin (ADR-0004); e2e installs into a temp root. Real install not tried yet |
| PLT-007 | P0 | Full HiDPI / per-monitor DPI support | In Progress | Win, Mac | tests/unit/window_layout_test.cc; tests/window/window_e2e.ps1 (--veyra-window-test) | Win: per-monitor-v2 confirmed; window e2e passes at forced 100/125/150 %; fixed caption-button offset at 125/150 % with two monitors. Real display scaling not tried |
| PLT-008 | P0 | Platform layer behind interfaces, stubs | In Progress | Win, Mac | — | Win: app/platform/{win,mac} for paths, tab_host, network_status; mac side never compiled |
| PLT-010 | P3 | Linux x64 post-1.0 target | Planned | Linux | — | Post-1.0; CI compile check after Phase 2 |
| PLT-009 | P0 | Sync server Docker images amd64/arm64 | Planned | Server | — |  |

## 5.2 Architecture Requirements

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| ARC-001 | P0 | Embed Chromium via CEF stable branch | In Progress | Win, Mac | — | Win: CEF 158.0.3 (Chromium 158.0.8127.18) pinned, runs. Mac: not compiled |
| ARC-002 | P0 | Preserve Chromium multi-process model | In Progress | Win, Mac | — | Win: 7 processes at idle (browser, GPU, network, storage, renderers). Mac: not compiled |
| ARC-003 | P0 | Browser UI separated from web content | In Progress | Win, Mac | — | Win: sidebar in an Alloy BrowserView, tabs are Chrome-style child windows (ADR-0002). Mac: tab_host stub, not compiled |
| ARC-004 | P0 | veyra:// scheme, bundled resources only | In Progress | Win, Mac | tests/unit/internal_pages_test.cc; tests/security/scheme_isolation_e2e.ps1 | Win: veyra://ui and internal pages served from bundled resources (path allow-list, CSP header); web pages cannot load them as subresources (audit 2026-11-25). Mac: not compiled |
| ARC-005 | P0 | Typed, validated UI message bridge | In Progress | Win, Mac | tests/unit/internal_pages_test.cc | Win: cefQuery JSON bridge, sender/origin/size checks, per-page command allow-lists (ADR-0010, docs/bridge/). Mac: not compiled |
| ARC-006 | P0 | Single command registry for all actions | In Progress | Win, Mac | tests/unit/commands_*_test.cc; --veyra-palette-test | Win: app/services/commands registry; shortcuts, palette and commands.run use it. Main-menu items still call old core commands. Mac: not compiled |
| ARC-007 | P0 | Veyra HTTP via Chromium network stack | In Progress | Win, Mac | — | Win: Shields list updates use CefURLRequest on the global context; no other Veyra-originated traffic yet |
| ARC-008 | P0 | Per-profile request context; in-memory private | In Progress | Win, Mac | --veyra-profile-test; --veyra-private-test | Win: own CefRequestContext per profile (ADR-0011); private windows share one in-memory context. Mac: not compiled |
| ARC-009 | P0 | No blocking work on UI thread | In Progress | Win, Mac | tests/unit/db_worker_test.cc | Win: SQLite on one DbWorker thread per database, Shields compile on a worker; 8 ms task target not measured |
| ARC-010 | P1 | Feature flags in veyra://experiments | Planned | Win, Mac | — |  |
| ARC-011 | P0 | Services behind interfaces, testable without CEF | In Progress | Win, Mac | tests/unit/*_test.cc | CEF-free cores (app/features/*/core, app/services/*) unit-tested; no network fakes yet |
| ARC-012 | P0 | Injectable monotonic and wall clocks | In Progress | Win, Mac | tests/unit/history_store_test.cc; tests/unit/bookmarks_store_test.cc | Injectable wall clock in history and bookmark stores only; no shared monotonic clock abstraction |

## 5.4 Data Storage Layout

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| ARC-020 | P0 | SQLite WAL, schema versions, migrations | In Progress | Win, Mac | tests/unit/database_test.cc; tests/unit/db_worker_test.cc; tests/unit/*_store_test.cc | Win: db::Database (WAL, foreign keys, forward-only migrations), one DB per feature (ADR-0010). Mac: not compiled |
| ARC-021 | P0 | Avoid duplicate Chromium history/bookmark storage | In Progress | Win, Mac | manual | Win: Chromium history, top sites, shortcuts and network predictor off, leftover files removed (verified after a visit). Mac: not compiled |
| ARC-022 | P0 | Secrets never stored in plaintext | In Progress | Win, Mac | tests/security/scan_forbidden_switches.ps1 (no --password-store / --use-mock-keychain); manual (round 8 audit) | Win: Veyra stores no secrets; Chromium cookies encrypted with the DPAPI-wrapped os_crypt key (checked); crash dumps may hold secrets (KNOWN_GAPS 13); no keystore API yet. Mac (2026-11-26, round 12): Veyra's keystore items (vault key, sync keys) are Keychain generic-password items (service "Veyra", this device only); test builds keep them in files under the test profile (`--veyra-test-file-keystore`, `docs/MAC_BUILD.md`), so the Keychain path ran only in its opt-in unit test |

## 6.1 Toolchain

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| BLD-001 | P0 | C++20; Objective-C++ only in mac | In Progress | Win, Mac | — | C++20 via CEF toolchain flags (Win verified); Objective-C++ only in app/mac and app/platform/mac (never compiled) |
| BLD-002 | P0 | CMake + Ninja with presets | In Progress | Win, Mac | — | CMakePresets.json (win-x64-*, mac-arm64-*), tools/build.ps1; only Windows presets used |
| BLD-003 | P0 | Compilers: MSVC/clang-cl, Apple Clang | In Progress | Win, Mac | — | Phase 1: Windows verified with MSVC 14.51 (VS Build Tools 2026) |
| BLD-004 | P0 | Pinned CEF with SHA-256 verification | In Progress | Win, Mac | — | cmake/cef_version.cmake + FetchCEF.cmake (SHA-256); Windows verified, macOS never fetched/built |
| BLD-005 | P0 | Pinned C++ dependency management | In Progress | Win, Mac | — | CEF SHA-256, SQLite amalgamation SHA3-256 (cmake/FetchSQLite.cmake), Rust Cargo.lock + rust-toolchain.toml; ADR-0009 still Proposed |
| BLD-006 | P0 | Warnings as errors; clang-format/tidy | In Progress | Win, Mac | cmake/VeyraHardening.cmake; tools/format_check.ps1 | Win: /W4 /WX + linker /WX on all Veyra targets, 0 warnings; .clang-format/.clang-tidy committed, changed-lines check in CI (not run yet; no LLVM on the dev PC). Mac: -Werror not compiled |
| BLD-007 | P0 | Release hardening (ASLR, CFG, Hardened Runtime) | In Progress | Win, Mac | tests/security/check_hardening.ps1 | Win: ASLR/HEVA/DEP/CFG/GS/CET verified on veyra.exe/.dll, launcher, release tool. Mac: Hardened Runtime documented in docs/RELEASE.md only |
| BLD-008 | P1 | ASan/UBSan test runs nightly | Planned | Win, Mac | — |  |
| BLD-009 | P1 | Incremental debug build under 60 s | Planned | Win, Mac | — |  |
| BLD-010 | P2 | Scripted CEF/Chromium source build | Planned | Win, Mac | — |  |
| BLD-011 | P0 | WebUI: TypeScript + Vite, bundled | In Progress | Win, Mac | — | Win: Svelte 5 + TypeScript + Vite multi-page build bundled into resources, per-page JS budgets; ADR-0007 not updated |

## 7.1 Windows

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| WIN-001 | P0 | Multiple windows per profile | In Progress | Win, Mac | --veyra-profile-test; --veyra-private-test; tests/window/lasttab_e2e.ps1; tests/window/lasttab_e2e_mac.sh | Win: Ctrl+N and the main menu open more windows, each with its own tab list. Win + Mac (2026-11-26): the last window closing quits Veyra (exit within 0.5 s in the e2e check), other windows (also private) close on their own; macOS option "Keep Veyra running when its last window closes" (off by default, Settings › On startup) |
| WIN-002 | P0 | Custom title bar, native caption controls | In Progress | Win, Mac | tests/unit/window_layout_test.cc; tests/window/window_e2e.ps1 (--veyra-window-test) | Win: no OS title bar; 32 DIP Views caption strip (title, drag area, min/max/close), sidebar drag region, system menu, native frame kept (ADR-0012). Mac: frameless + traffic lights stub, not compiled |
| WIN-003 | P0 | Snap Layouts and Aero Snap | In Progress | Win | tests/unit/window_layout_test.cc; tests/window/window_e2e.ps1 (--veyra-window-test) | Win: WM_NCHITTEST returns HTMAXBUTTON over maximize, resize borders kept. Flyout / Aero Snap not checked with a real mouse |
| WIN-004 | P0 | Remember and restore window placement | In Progress | Win, Mac | tests/unit/window_layout_test.cc; tests/window/window_e2e.ps1 (--veyra-window-test); tests/unit/session_placement_test.cc | Win: bounds + maximized/full-screen saved with the session (schema v3) and restored; cascade; off-screen correction (FitOnScreen). Mac: not compiled |
| WIN-005 | P0 | Full-screen mode with auto-hide toolbar | In Progress | Win, Mac | --veyra-palette-test; tests/window/fullscreen_e2e.ps1; tests/window/fullscreen_e2e_mac.sh | Win + Mac: F11 / Ctrl+Cmd+F full screen hides the sidebar, F11/Esc leave; a page's full screen (a video) inside a full screen window leaves the window in full screen when it ends (system full screen or Veyra's). No auto-hide toolbar on hover, no HTML5 "Press Esc" notice |
| WIN-006 | P1 | Native full screen per OS | Planned | Win, Mac | — |  |
| WIN-007 | P1 | Focus/Zen mode | In Progress | Win, Mac | tests/tabs/tabsplus_e2e.ps1; tests/tabs/tabsplus_e2e_mac.sh | Win + Mac (2026-12-06): Ctrl/Cmd+Shift+F, the palette (`window.focusMode`), the main menu and the macOS View menu; per window, not saved. The panel becomes a 6 DIP edge that opens over the page on hover, the bookmarks bar hides, the title strip stays; Esc (when the page does not use it), the shortcut again or "Show/Hide sidebar" leave. E2e: on/peek/off via the command; the keys only by code review (KNOWN_GAPS #18) |
| WIN-008 | P1 | Popup windows with read-only origin | Planned | Win, Mac | — |  |
| WIN-009 | P1 | Open site as app window | Planned | Win, Mac | — |  |

## 7.2 Tabs

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| TAB-001 | P0 | Basic tab operations | In Progress | Win, Mac | veyra --veyra-self-test; tests/unit/tab_strip_model_test.cc; tests/tabs/tabs_e2e.ps1; tests/tabs/tabs3_e2e.ps1; tests/tabs/tabs3_e2e_mac.sh; tests/window/lasttab_e2e.ps1; tests/window/lasttab_e2e_mac.sh | Win: open/close/switch, drag to reorder (FLIP preview), duplicate (no back/forward history). Win + Mac (2026-12-11, 0.3.2, replaces 2026-11-26): closing the last tab never closes the window or the app on any path (Ctrl/Cmd+W, X, middle click, menu, "Close other tabs", "Delete group", a page closing itself): a new tab page takes its place; pinned tabs count as tabs (closing the last unpinned tab leaves them); Ctrl/Cmd+W on the only fresh new tab page does nothing; closing the window itself still closes it and the last window quits. Win (2026-11-27): links opened in the background (middle click, Ctrl+click, context menu "Open link in new tab", a synced tab's Ctrl/middle click) no longer flash the new tab up over the current one or take the keyboard focus; the new page loads hidden (tabs_e2e.ps1 phase bgopen samples every ~5 ms; not yet checked by a person with a real mouse) |
| TAB-002 | P0 | Drag tabs between windows | In Progress | Win, Mac | tests/unit/tab_strip_model_test.cc; tests/tabs/tabs_e2e.ps1 | Win: "Move to new window" reparents the tab (no reload). Drag out of the strip / into another window not built. Mac: reopens by URL |
| TAB-003 | P0 | Reopen closed tabs and windows | In Progress | Win, Mac | tests/unit/session_model_test.cc; tests/window/lasttab_e2e.ps1 | Win: Ctrl+Shift+T and the NTP list reopen closed tabs and whole windows (25 entries); URL only, no back/forward history. Win + Mac: a window whose last tab (or all tabs at once) closed is listed as one window, tabs closed just before the last one as closed tabs (e2e) |
| TAB-004 | P0 | Tab state indicators | In Progress | Win, Mac | tests/unit/tab_strip_model_test.cc; tests/tabs/tabs_e2e.ps1 | Win: real favicons (DownloadImage, ≤5 KB PNG), title, loading, muted, sleeping (dimmed), crashed page. Audio-playing indicator not available for Chrome-style tabs in CEF 158; capture indicators not built |
| TAB-005 | P0 | Mute/unmute tab | In Progress | Win, Mac | tests/unit/tab_strip_model_test.cc; tests/unit/tab_audio_test.cc; tests/tabs/tabs_e2e.ps1; tests/memory/memory_e2e.ps1 | Win: speaker on the row/tile while media plays (renderer-side watch, all frames incl. cross-site and private windows; 2 s hold), click mutes/unmutes without switching tabs (a small ringed badge in a pinned tile's corner); muted speaker always; menu and command; not persisted. Not seen: Web Audio, never-attached Audio(), shadow DOM media (KNOWN_GAPS #9). Mac: not compiled |
| TAB-006 | P0 | Tab context menu | In Progress | Win, Mac | tests/unit/tab_strip_model_test.cc; tests/tabs/tabs_e2e.ps1; ui/tests/tabmenu.test.mjs | Win: themed, keyboard-navigable tab menu with every listed item, no-op entries disabled, own menu for pinned tabs, add/remove favorite with Undo, "Close tabs above" (2026-12-06); copy link not checked end to end. Mac: not compiled |
| TAB-007 | P0 | Tab overflow behavior | In Progress | Win, Mac | — | Win: the vertical list scrolls (100 tabs: ~8 ms per frame), the active tab is scrolled into view on activation and Ctrl+Tab (`ui/src/lib/sidebarBasics.ts`, lazy chunk); tab search only through Ctrl+Shift+A / the palette, no always-visible button yet (`--veyra-basics-test`) |
| TAB-008 | P1 | Tab hover cards | In Progress | Win, Mac | tests/unit/tabs_plus_test.cc; ui/tests/tabsplus.test.mjs; tests/tabs/tabsplus_e2e.ps1; tests/tabs/tabsplus_e2e_mac.sh | Win + Mac (2026-12-06): card after 450 ms, then at once between rows; title, site, state chips; never over the row; keyboard focus; reduced motion; settings `tabs.hoverCards` / `tabs.hoverThumbnails`. Win: page picture (PrintWindow + WIC JPEG ≤ 400×250, ~20 ms, ~4 KB per tab, memory only; a sleeping tab keeps it). Mac: text card, no picture (KNOWN_GAPS #18) |
| TAB-009 | P0 | Tab search across windows | In Progress | Win, Mac | tests/unit/commands_*_test.cc; --veyra-palette-test | Win: Ctrl+Shift+A opens the palette in @ mode: tabs of all windows of the profile (same private-ness) + recently closed. Mac: not compiled |
| TAB-010 | P1 | New tab position setting | In Progress | Win, Mac | tests/tabs/linkopen_e2e.ps1 (`*-tab-below-opener`) | Tabs opened from a page (link click, middle / Ctrl+click, target=_blank, "Open link in new tab") go right below that page's tab, in its group; more background tabs from the same page line up after the previous ones until another tab is activated (`OpenChildTab`, `app/core/veyra_window_links.cc`). Ctrl+T still opens at the end; no setting yet. Mac: not built |
| TAB-011 | P1 | Multi-select tabs | In Progress | Win, Mac | ui/tests/tabsplus.test.mjs; tests/unit/tab_strip_model_test.cc; tests/tabs/tabsplus_e2e.ps1; tests/tabs/tabsplus_e2e_mac.sh | Win + Mac (2026-12-06): Ctrl/Cmd-click, Shift-click, Shift+Up/Down, Ctrl/Cmd+Space, Esc clears; the menu adapts ("Close 3 tabs": reload, pin, mute, new group / add to group / remove, move to new window, sleep, bookmark, close); a drag moves them together. E2e with DevTools mouse input, not a real mouse |
| TAB-012 | P1 | Duplicate tab detection | In Progress | Win, Mac | tests/unit/tabs_plus_test.cc; ui/tests/tabsplus.test.mjs; tests/tabs/tabsplus_e2e.ps1; tests/tabs/tabsplus_e2e_mac.sh | Win + Mac (2026-12-06): a page opened from the address field, a new foreground tab or a link in a new foreground tab that is already open (same profile and kind; no fragment, case of scheme/host, default port, trailing slash) gets "Already open" with Switch to it / Keep both (the notice bar when the sidebar is hidden); setting `tabs.duplicateNotice`; "Close duplicate tabs" uses the same comparison |
| TAB-013 | P2 | Tab sorting and old-tab cleanup | In Progress | Win, Mac | tests/unit/spaces_test.cc (TabTidy); ui/tests/spaces.test.mjs; tests/spaces/spaces_e2e.ps1; tests/spaces/spaces_e2e_mac.sh | Win + Mac (2026-12-16): commands "Sort tabs by site / title / last used" (palette; pinned tabs stay first; one Undo step); "Clean up tabs…" (palette, lazy sheet): tabs not used for 1–30 days (default 7) and duplicates, with checkboxes and "Close N tabs" (through undo and recently closed); never pinned, playing, keep-awake ("Never sleep") or mirrored-group tabs, nor the active tab. Settings > Tabs "Unused tabs: close after" (`tabs.autoClose`, off by default; 1, 3, 7, 14, 30 days): moves them to recently closed with one quiet notice, one check per window an hour (no per-tab timers). Last used is kept per tab in the session (v12) |
| TAB-015 | P1 | Link click behavior setting | In Progress | Win, Mac | tests/unit/link_open_rules_test.cc; tests/tabs/linkopen_e2e.ps1 (+ `-AlloyTabs`); tests/tabs/linkopen_e2e_mac.sh | Win (2026-11-29): Settings -> Appearance -> Links "When you click a link" (`tabs.linkClick`, per profile, synced): Open in a new tab (default; right after the current tab, in its group, and active; closing it returns to the opener), Open in the same tab, New tab only for other sites. Only plain trusted left clicks / Enter on links in the top frame of http(s) pages (renderer watch reports the press; a late report holds the request up to 150 ms); modified/middle clicks, target=_blank, forms, script navigations, SPA links, fragments, javascript:, back/forward, Veyra pages unchanged; download and 204 links leave no empty tab. New tab without Referer/opener. e2e PASS with Chrome-style and Alloy tabs (DevTools input, not a real mouse). Mac (2026-11-29): builds; linkopen_e2e_mac.sh PASS (Alloy tabs, Cmd+click, and a plain click posted as an NSEvent opens a new tab); mac_input_e2e_mac.sh 16/16. Not yet tried by a person with a real mouse on live sites |
| TAB-016 | P1 | Undo tab actions | In Progress | Win, Mac | tests/unit/tab_undo_test.cc; tests/unit/session_model_test.cc; ui/tests/tabsplus2.test.mjs; ui/tests/tabmenu.test.mjs; tests/tabs/tabsplus2_e2e.ps1; tests/tabs/tabsplus2_e2e_mac.sh | Win + Mac (2026-12-07): per window, the last 30 tab changes of this run (close one / selection / others / above / below / duplicates / a group, move, move to a new window, pin/unpin, group, ungroup, add to / remove from / delete a group); a closed tab comes back in its place, group and pinned state, and leaves recently closed again; one undo toast (updated, never stacked) with "Undo"; "Undo <action>" first in the tab and selection menus; Ctrl/Cmd+Z (`tabs.undo` command) in Veyra's UI, in a page only for 8 s after the change and never in a text field. Not restored: the back/forward history (KNOWN_GAPS #20). Ctrl+Z on Windows and Cmd+Z on the Mac not verified end to end (DevTools keys skip the shortcut handler; the Mac posted-key check needs an unlocked screen) |
| TAB-017 | P1 | Ghost tabs | In Progress | Win, Mac | tests/unit/ghost_tabs_test.cc; tests/unit/session_model_test.cc; ui/tests/tabsplus2.test.mjs; tests/tabs/tabsplus2_e2e.ps1; tests/tabs/tabsplus2_e2e_mac.sh | Win + Mac (2026-12-07): tabs that close quietly after a time unused (Settings > Tabs `tabs.ghostDuration`, default 1 day: 30 min, 1 h, 6 h, 12 h, 1 day, 3 days, 1 week, 1 month; the tab menu's "Close after…" per tab); main menu "New ghost tab" and Ctrl/Cmd+Alt+N; "Make ghost tab" / "Keep this tab"; unused = not the active tab of a focused window and no sound; checked every minute and at startup (an expired restored ghost is dropped before it loads; session schema v7); never synced or sent (`synctabs.send` 403), refused by mirrored groups, not in history or recently closed, no undo entry when it expires; dashed icon outline + "Ghost tab" for screen readers; the hover card says when it closes |
| TAB-018 | P1 | Shorter tab titles | In Progress | Win, Mac | tests/unit/smart_title_test.cc (84 real titles, Arabic/RTL included); tests/tabs/tabsplus2_e2e.ps1; tests/tabs/tabsplus2_e2e_mac.sh | Win + Mac (2026-12-07): on-device rules only (unread counters, site / search-page names, separators, long titles cut at a word); the full title in the tooltip and hover card; a name the user gave wins; Settings > Tabs "Shorter tab titles" (`tabs.shortTitles`, on by default) |
| TAB-019 | P1 | Close goes to the last used tab | In Progress | Win, Mac | tests/tabs/tabs3_e2e.ps1; tests/tabs/tabs3_e2e_mac.sh; tests/window/lasttab_e2e.ps1 | Win + Mac (2026-12-11, 0.3.2): every close path picks the tab used before (per-window MRU, Ctrl/Cmd+W, X, middle click, menus, groups, sleep); closing another tab keeps the active one; Settings > Tabs "After closing a tab" (`tabs.afterClose`: recent / next) |

## 7.3 Pinned Tabs

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| PIN-001 | P0 | Pin/unpin tabs | In Progress | Win, Mac | tests/unit/tab_strip_model_test.cc; tests/tabs/tabs_e2e.ps1; ui/tests/tabmenu.test.mjs | Win: pin/unpin, icon grid at the top, close others/below never close pinned, own context menu (no list/group/bulk-close entries). Mac: not compiled |
| PIN-002 | P0 | Pinned tabs persist and sync | In Progress | Win, Mac | tests/unit/tab_strip_model_test.cc; tests/tabs/tabs_e2e.ps1; tests/unit/session_tabs_test.cc; tests/unit/session_model_test.cc; tests/window/lasttab_e2e.ps1 | Win: pinned tabs reopen on restart in every startup mode (lazily). Sync: Phase 3. Mac: not compiled; Win + Mac (2026-11-26): pinned tabs of a window that closes because its last unpinned tab closed stay in the session (carried to another window of the session if it was not the last), back at the next start also with "new tab page" startup |
| PIN-003 | P1 | Pinned tabs keep their origin | Planned | Win, Mac | — |  |

## 7.4 Tab Groups

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| GRP-001 | P0 | Create named, colored tab groups | In Progress | Win, Mac | tests/unit/tab_strip_model_test.cc; tests/tabs/tabs_e2e.ps1; ui/tests/groupcolor.test.mjs | Win: name + 9 token colors or a custom colour (picker: hue and intensity sliders or hex; lightness follows the theme); a group is a tinted block with a rail in its colour; the list is an ARIA tree; created from one tab in the UI (no multi-select). Mac: not compiled |
| GRP-002 | P0 | Collapse/expand groups | In Progress | Win, Mac | tests/unit/tab_strip_model_test.cc; tests/tabs/tabs_e2e.ps1 | Win: collapse/expand (header click, Right/Left keys), persisted; a collapsed group shows its tab count and a speaker while it plays sound; collapsed tabs are not discarded from memory. Mac: not compiled |
| GRP-003 | P0 | Drag tabs and groups | In Progress | Win, Mac | tests/unit/tab_strip_model_test.cc; tests/tabs/tabs_e2e.ps1 | Win: drag tabs in/out of groups and whole groups within a window; the group a dragged tab would join lights up; not between windows. Mac: not compiled |
| GRP-004 | P1 | Saved groups, synced | Planned | Win, Mac | — |  |
| GRP-005 | P1 | Group context menu | In Progress | Win, Mac | tests/unit/tab_strip_model_test.cc; tests/tabs/tabs_e2e.ps1 | Win: rename (also F2 in place), recolor (palette or custom colour, previewed on the group), new tab in group (also on the header), collapse, ungroup, close, move group to new window; no "save group" (GRP-004). Mac: not compiled |
| GRP-006 | P2 | Auto-grouping suggestions | Planned | Win, Mac | — |  |

## 7.5 Vertical Tabs

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| VT-001 | P0 | Vertical tabs on left by default | In Progress | Win, Mac | --veyra-self-test | Win: vertical tab list in the left sidebar. Mac: not compiled |
| VT-002 | P0 | Resizable, collapsible vertical tab panel | In Progress | Win, Mac | tests/unit/window_layout_test.cc; tests/window/window_e2e.ps1 (--veyra-window-test: rail-menu-*); ui/tests/rail.test.mjs | Win: drag-resize 200-480 DIP, collapse to a 52 DIP icon rail, peek over the page (hover optional), per-profile prefs. Rail (2026-11-26): an "Expand sidebar" button at the top (double-click on empty rail space too), one 40 px column of controls; every menu opened from the rail (main, tab, group, profile, ambient, history) opens the panel over the page while open and shows at full width, rail again ~150 ms after it closes (checked live over CDP on Windows, dark and light). Mac: not compiled; rail on macOS not checked in a real window. 0.2.9: a hover, focus or address peek moves the page next to the open panel (it used to stay at the rail position inside the moved content area, so its left edge was cut: YouTube's menu under the sidebar); only rail menus still open over the page (Windows; on macOS the page moves beside them too, as a page view reaching under the panel rendered only its visible width); `tests/window/layout_e2e.ps1` / `layout_e2e_mac.sh` (`sidebar.layoutTest`: collapsed, expanded, peeks, rail menu, resize, fullscreen, focus mode, SPA navigation) |
| VT-003 | P0 | Pinned grid and group sections | In Progress | Win, Mac | tests/unit/tab_strip_model_test.cc; tests/tabs/tabs_e2e.ps1 | Win: pinned icon grid at the top, groups as collapsible sections. Mac: not compiled |
| VT-004 | P1 | Reclaim title bar with vertical tabs | In Progress | Win, Mac | tests/unit/window_layout_test.cc; tests/window/window_e2e.ps1 (--veyra-window-test) | Win: toolbar lives in the sidebar; the 32 DIP caption strip costs about what the OS caption did, so little height is gained |
| VT-005 | P3 | Tree-style tabs | Planned | Win, Mac | — |  |
| VT-006 | P1 | Auto-hiding sidebar | In Progress | Win, Mac | tests/tabs/tabs3_e2e.ps1; tests/tabs/tabs3_e2e_mac.sh | Win + Mac (2026-12-11, 0.3.2): Settings > Appearance > Sidebar (off by default; reveal delay, edge size, hide delay), Ctrl+Shift+H / Ctrl+Cmd+S (`sidebar.autoHide`). The pointer is polled natively (works over the page); native ease-out slide (~200 ms, 16 ms frames), the page keeps its place and size (no reflow) on both; macOS on-screen look not seen by a person (KNOWN_GAPS). No real shadow over the page (native page windows). Pointer simulated in e2e; not yet tried by a person with a real mouse |

## 7.6 Tab Memory Management (critical for RAM goals)

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| MEM-001 | P0 | Tab discarding with RAM-adaptive timeout | In Progress | Win, Mac | tests/unit/tab_sleep_test.cc; tests/memory/memory_e2e.ps1 (--veyra-memory-test) | Win: background tabs sleep after auto (15/30/60 min by RAM) or 5 min..2 h / off (per profile); browser closed, placeholder keeps title, favicon, URL; scroll restored for http(s). Back/forward history NOT kept (CEF 158 cannot restore entries; KNOWN_GAPS #9). Measured: 10 tabs -94 % renderer memory (PERF_REFERENCE). Mac: not compiled |
| MEM-002 | P0 | Never-discard exemptions | In Progress | Win, Mac | tests/unit/tab_sleep_test.cc; tests/memory/memory_e2e.ps1 | Win: active, pinned (configurable), never-sleep sites, audible media/PiP, live MediaStream in a media element (camera/mic/screen/call), edited form fields, beforeunload after typing; isolated-world DevTools page check (skipped for tabs the tab audio watch already reports as playing), plus audible media in cross-origin frames from the tab audio watch (TAB-005); scroll restore uses no DevTools. A tab the page check keeps awake gets no hung-page notice (CEF cannot detach DevTools; docs/bridge/memory.md). Not seen: Web Audio, never-attached Audio(), capture without a preview element (KNOWN_GAPS #9). Mac: not compiled |
| MEM-003 | P0 | Respond to OS memory pressure | In Progress | Win, Mac | tests/unit/tab_sleep_test.cc; tests/memory/memory_e2e.ps1 (simulated) | Win: low-memory resource notification (event-driven, re-armed after 30 s) sleeps the LRU eligible tabs (1..4 per signal); tested with a simulated signal only; Windows signals late (~64 MB free). Mac: dispatch source written, not compiled. PERF-015 not measured |
| MEM-004 | P1 | Sleeping tab visuals and commands | In Progress | Win, Mac | tests/memory/memory_e2e.ps1 | Win: dimmed placeholders; Sleep tab / Sleep other tabs in the tab menu, palette (tab.sleep, tab.sleepOthers) and bridge (tabs.sleep, tabs.sleepOthers). No sleeping-tab count shown. Mac: not compiled |
| MEM-005 | P1 | Background throttling and EcoQoS | Planned | Win, Mac | — |  |
| MEM-006 | P0 | Lazy tab loading on session restore | In Progress | Win, Mac | tests/unit/tab_strip_model_test.cc; tests/tabs/tabs_e2e.ps1; tests/memory/memory_e2e.ps1 | Win: restore creates only each window's active tab; others are dimmed placeholders that load on activation. Mac: not compiled |
| MEM-007 | P1 | veyra://task-manager | In Progress | Win, Mac | tests/unit/taskmanager_test.cc; ui/tests/taskmanager.test.mjs; tests/taskmanager/taskmanager_e2e.ps1; tests/taskmanager/taskmanager_e2e_mac.sh | 0.4.0: lazy page from the palette, Shift+Esc (Win), Window › Task Manager (Mac); one row per process (browser, GPU, utilities, each renderer with its tabs and subframes, extensions, Veyra's own UI) with memory (Win private commit, Mac phys footprint), CPU (Win share of the machine, Mac of one core) and pid; sortable, keyboard; End process for pages / utilities (never the browser or Veyra's UI; pid + start time checked). Refreshes every 2 s only while visible. docs/bridge/taskmanager.md |
| MEM-008 | P1 | Live usage meters | In Progress | Win, Mac | tests/unit/meters_test.cc, ui/tests/meters.test.mjs, tests/newtab/widgets_e2e.ps1, tests/newtab/widgets_e2e_mac.sh | 2026-12-07: Settings → Memory "Veyra's usage right now" and the new tab widget "Usage meters" (Customize, off by default): CPU % of the machine, memory (Windows private commit, Mac phys footprint) of all Veyra processes, network down / up of completed requests and downloads; sampled once a second only while visible. Network counting limits in docs/KNOWN_GAPS.md |
| MEM-009 | P1 | Never sleep this tab | In Progress | Win, Mac | tests/unit/tab_sleep_test.cc; tests/unit/session_tabs_test.cc; tests/tabs/tabs3_e2e.ps1; tests/tabs/tabs3_e2e_mac.sh | Win + Mac (2026-12-11, 0.3.2): tab menu toggle (pinned tabs too), accent dot on the row icon, `tabs.keepAwake`; automatic sleeping and "Sleep other tabs" skip it, an explicit "Sleep tab" still works; session schema v11 (`snapshot_tabs.keep_awake`), Undo keeps it |

## 7.7 Workspaces & Split View

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| WS-001 | P2 | Split view | Planned | Win, Mac | — |  |
| WS-002 | P2 | Workspaces (Spaces) | In Progress | Win, Mac | tests/unit/spaces_test.cc; tests/unit/session_spaces_test.cc; tests/unit/sync_spaces_test.cc; ui/tests/spaces.test.mjs; tests/spaces/spaces_e2e.ps1; tests/spaces/spaces_e2e_mac.sh; tests/spaces/spaces_sync_e2e.ps1 | Win + Mac (2026-12-16): spaces per profile (name, emoji, colour of 8, own tabs, pinned tabs and groups); one space until the user adds a second (nothing changes before). The switcher at the bottom of the sidebar (dots with tooltips; arrows / Home / End; right-click or double-click edits: name, emoji, colour, order, delete asking where the tabs go); Ctrl+Alt+Left/Right (⌃⌥←/→) and the palette; a two-finger sideways swipe over the sidebar (the page keeps its own back/forward swipe); "Move to space" in the tab, selection and group menus and dragging tabs onto a space dot; new tabs open in the shown space; restored after a restart (session v12); private windows have no spaces. The list syncs (`spaces`, PlainRecord field 22); which tab is where stays on each device. `docs/bridge/spaces.md`; limits in KNOWN_GAPS #27 |
| WS-003 | P3 | Web panels in sidebar | Planned | Win, Mac | — |  |

## 7.8 Page Features

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| PG-001 | P0 | Back/forward/reload/stop/home | In Progress | Win, Mac | tests/unit/nav_history_test.cc; tests/window/sidebarnav_e2e.ps1 | Win: back/forward/reload/stop in the sidebar, Alt+Left/Right, Ctrl+R / Ctrl+Shift+R; Back/Forward history menu (right-click, press and hold, keyboard): one step uses GoBack/GoForward, several steps history.go(N), DevTools only as fallback; no home button. Mac: not compiled |
| PG-002 | P0 | Find in page | In Progress | Win, Mac | --veyra-self-test (logs IDC_FIND availability only); Mac: `MODE=find tests/window/mac_input_e2e_mac.sh` (26 checks, real NSEvents); tests/unit/find_in_page_test.cc; ui/tests/findbar.test.mjs | Win: main menu Find opens Chromium's find bar (IDC_FIND); acceptance criteria not verified. Mac (2026-12-01): Veyra's own find bar for Alloy tabs (app/core/find_bar.h): Cmd+F (selection or the tab's last text), match count, next/previous (Enter, Shift+Enter, Cmd+G, Cmd+Shift+G, buttons), per-tab state, moves off the active match; no case-sensitivity toggle or highlight-all switch (Chrome has neither) |
| PG-003 | P0 | Per-site zoom | In Progress | Win, Mac | --veyra-self-test (zoom) | Win: main menu zoom in/out/reset on the active tab; no omnibox zoom indicator or default-zoom setting |
| PG-004 | P0 | Print preview and Save as PDF | In Progress | Win, Mac | manual | Win: main menu Print opens Chromium print preview in the Chrome-style tab. Mac: not compiled. Mac (2026-12-14, Chrome-style tabs with `--veyra-chrome-tabs`): window.print() opens Chrome's print preview (`tests/window/mac_chrome_tabs_e2e_mac.sh`) |
| PG-005 | P0 | Save page, view source, DevTools | In Progress | Win, Mac | veyra --veyra-self-test | Win: DevTools opens for the active tab (F12 / Ctrl+Shift+I; self-test PASS). Save page / view source not built |
| PG-006 | P1 | Reader mode | In Progress | Win, Mac | ui/tests/readinglist.test.mjs; tests/unit/readinglist_test.cc; tests/readinglist/readinglist_e2e.ps1; tests/readinglist/readinglist_e2e_mac.sh | Win+Mac: veyra://reader (Readability 0.6.0 on an inert copy, allowlist, strict CSP, no page scripts): chip in the address field, F9 / Cmd+Alt+R, page menu; Light/Sepia/Dark/System, serif/sans, size, width, spacing, alignment; Arabic RTL typography; progress + read state saved and synced; print CSS. Not checked by a person; live sites not tried |
| PG-007 | P1 | Screenshot tool | Planned | Win, Mac | — |  |
| PG-008 | P1 | Picture-in-Picture button | Planned | Win, Mac | — |  |
| PG-009 | P1 | Copy link to highlight / clean link | Planned | Win, Mac | — |  |
| PG-010 | P1 | Page info / site panel | Planned | Win, Mac | — |  |
| PG-011 | P2 | Caret browsing and read aloud | Planned | Win, Mac | — |  |
| PG-012 | P2 | QR code for page URL | Planned | Win, Mac | — |  |

## 7.9 Context Menus

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| CTX-001 | P0 | Standard context menus | In Progress | Win, Mac | — | Win: Chromium's native menu; Veyra routes open link in new tab / new window / private window / another profile, searches the selection with the profile's engine, opens view-source as a Veyra tab, removes Google / Chrome-UI items (`app/core/page_basics.h`, `tests/basics/basics_e2e.ps1`); 2026-11-29 e2e also covers a thumbnail (link around an image), a `<video controls>` and a link around a video: open link / image / video in new tab (background tab, like a middle click), copy link / video address (clipboard checked), loop, show controls, picture in picture, save video. On MediaSource videos (YouTube) Chromium keeps open / save / copy video address disabled (no address). Mac (2026-11-29): tabs are Alloy style and CEF's default menu had only Back / Forward / Print / View Page Source everywhere; Veyra now builds the menu (`app/core/alloy_menu.h`, `tests/unit/alloy_menu_test.cc`): links (open in new tab / window / private window / profile, save, copy address), images and videos with an http(s) source, selection (copy, search), page (back, forward, reload, print, view source), Inspect; checked with posted right clicks (`MODE=menu tests/window/mac_input_e2e_mac.sh`), not yet by hand. Mac 2026-12-01: videos get Loop / Show Controls / Picture in Picture (shown and ticked from CEF's media flags, also for blob: videos such as YouTube's, which get no address items), audio Loop, images Copy Image (`app/core/media_commands.h`); unit tests + the menu e2e picks each from the real NSMenu on a MediaSource video (loop, controls, PiP in and out checked in the page) and Copy Image (PNG + TIFF read back from NSPasteboard): 17/17, unit AlloyMenu 23/23; Windows Chrome-style menus unchanged (basics e2e 70/70); not yet by hand |
| CTX-002 | P0 | OS-native spell-check suggestions | In Progress | Win, Mac | — | Win: Windows Spell Checking API suggestions and Add to dictionary in the menu; Google's spelling service forced off, no dictionary download (NetLog check in `tests/basics/basics_e2e.ps1`) |
| CTX-003 | P1 | AI and translate selection actions | Planned | Win, Mac | — |  |
| CTX-004 | P1 | Themed, keyboard-navigable context menus | In Progress | Win, Mac | — | Win: Chromium's native menu follows the light/dark theme and is keyboard navigable; not checked by hand with a keyboard |

## 7.10 Drag & Drop

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| DND-001 | P0 | Drag links, files and images | In Progress | Win, Mac | — | Win: links, files and text dropped on the sidebar open tabs, files dropped on a page open in a tab (OLE drop target test); dragging out of pages is Chromium's, not verified by hand |
| DND-002 | P0 | File drop uploads into pages | In Progress | Win, Mac | — | Win: Chromium default, verified with an OLE drop onto a fixture drop zone (`--veyra-basics-test`) |
| DND-003 | P1 | Drag URLs to bookmark | Planned | Win, Mac | — |  |

## 8. Address Bar (Omnibox) & Search

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| OMN-001 | P0 | Unified address/search field | In Progress | Win, Mac | tests/unit/url_input_test.cc | Win: address field navigates or searches, with history suggestions (OMN-003). Mac: not compiled |
| OMN-002 | P0 | Inline URL autocomplete | In Progress | Win, Mac | tests/unit/history_store_test.cc; tests/unit/history_url_test.cc | Win: inline completion from history (not bookmarks). Mac: not compiled |
| OMN-003 | P0 | Grouped suggestion dropdown | In Progress | Win, Mac | tests/unit/history_store_test.cc; tests/unit/search_suggest_test.cc; tests/omnibox/omnibox_e2e.ps1 | Win: switch-to-tab, history, remote search suggestion (appended, never reordering), keyword ("Search YouTube", Tab) and quick-answer rows; no bookmark or command rows |
| OMN-004 | P0 | Local suggestions within 30 ms | In Progress | Win, Mac | tests/unit/history_store_test.cc (50k-URL timing); tests/omnibox/omnibox_e2e.ps1 (latency) | Win: keystroke to rows in the DOM median 2.0 ms / p95 3.7 ms on a small profile (docs/PERF_REFERENCE.md); 200k-history run not done. Remote rows are appended after the local ones |
| OMN-005 | P0 | Search engines; Brave default | In Progress | Win, Mac | tests/unit/search_engines_test.cc; tests/unit/url_input_test.cc | Win: Brave default; DuckDuckGo, Startpage, Ecosia, Kagi, Google, Bing, plus site search (YouTube, Wikipedia, GitHub) and custom engines (%s URL, optional suggestion URL) in settings, per profile (app/features/search) |
| OMN-006 | P0 | Keyword search shortcuts | In Progress | Win, Mac | tests/unit/omnibox_keywords_test.cc; tests/unit/search_engines_test.cc; tests/unit/bookmarks_store_test.cc; ui/tests/omnibox.test.mjs; tests/omnibox/omnibox_e2e.ps1 | Win: editable keyword per engine (defaults b, d, g, yt, w, gh, ...), custom engines, bookmark keywords (plain and %s); "yt cats" + Enter; Tab or Space enters the keyword chip, Backspace leaves it. Mac: not compiled |
| OMN-007 | P0 | Disable suggestions; off in private | In Progress | Win, Mac | tests/unit/search_suggest_test.cc; tests/omnibox/omnibox_e2e.ps1 | Win: remote suggestions from the engine via the browser process (NETWORK_ENDPOINTS R4), switches for normal (default on) and private windows (default off); no request when off, for URL-like text or "=" calculations. Real endpoints not exercised by tests |
| OMN-008 | P0 | URL security display, IDN protection | In Progress | Win, Mac | — | Win: lock icon for https URLs, host emphasized when unfocused; lock is URL-based (also on the cert interstitial); IDN not checked |
| OMN-009 | P0 | Delete history suggestions | In Progress | Win, Mac | tests/unit/history_store_test.cc; tests/omnibox/omnibox_e2e.ps1 | Win: Shift+Delete removes a history suggestion (end-to-end checked). Mac: not compiled |
| OMN-010 | P1 | Local quick answers | In Progress | Win, Mac | ui/tests/omnibox.test.mjs | Win: calculator ("=2^10", "12*7") and unit conversions (length, mass, volume, temperature) as a dropdown row, computed in the sidebar; no timezones or currencies |
| OMN-011 | P1 | Commands from the omnibox | Planned | Win, Mac | — |  |
| OMN-012 | P1 | Explicit Ask AI entry | Planned | Win, Mac | — |  |
| OMN-013 | P1 | Omnibox status chips | Planned | Win, Mac | — |  |
| OMN-014 | P2 | Intranet/localhost typo correction | Planned | Win, Mac | — |  |
| OMN-015 | P0 | Local hosts always navigate | In Progress | Win, Mac | tests/unit/url_input_test.cc; tests/unit/omnibox_keywords_test.cc | app/core/url_input.cc; keywords can never shadow localhost/IP/.local/.test/.internal or a typed URL with a scheme. Mac: not compiled |

## 9. New Tab Page & Startup

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| NTP-001 | P0 | Fast local New Tab Page | In Progress | Win, Mac | tests/unit/newtab_config_test.cc; tests/unit/newtab_store_test.cc; tests/unit/internal_pages_test.cc; tests/tabs/tabs_e2e.ps1 (bgopen) | Win: local veyra://newtab/, no remote content; 150 ms render not measured. Win (2026-12-01): a new tab page opened in the background waits for its first activation (no hidden load: a hidden page's renderer runs at idle priority and a busy machine kept it "loading" up to a minute; docs/PERF_REFERENCE.md). Mac: not compiled |
| NTP-002 | P0 | Omnibox focused on new tab | In Progress | Win, Mac | — | Win: Ctrl+T / new tab focuses the sidebar address field; the page never autofocuses. Mac: not compiled |
| NTP-003 | P1 | Three selectable NTP styles | In Progress | Win, Mac | tests/unit/newtab_config_test.cc; tests/unit/newtab_store_test.cc; tests/unit/newtab_shortcut_url_test.cc; tests/unit/newtab_wallpaper_test.cc; tests/unit/newtab_live_test.cc; tests/unit/newtab_background_sync_test.cc; ui/tests/newtab-config.test.mjs; ui/tests/newtab-live.test.mjs; tests/newtab/livebg_e2e.ps1 | Win: search + tiles (default), minimal, clock styles; 10 animated WebGL scenes (lazy, paused when hidden, still on reduced motion), 9 static gradients/patterns, own local image; dim/blur/brightness, text contrast, layout, search box, tile shape/labels, clock weight/size; sectioned customize panel with live thumbnails. Win (2026-12-05): live (video) backgrounds: a catalog compiled into the browser (30 still-camera clips from Pixabay and Pexels since 0.2.7, re-encoded to VP9 loops, credits in Settings → About), files from `<feed>/backgrounds/` pinned by size and SHA-256, resumable download, served only to new tab pages at veyra://livebg/, muted loop paused while hidden, poster only for "Still"/reduced motion; the background and its dim/blur/brightness/text sync across devices (settings sync, "Sync background across devices", default on; the own image stays on the device). Tested end to end against a loopback server and with two simulated devices; the 14 real clips downloaded from the mini PC feed and verified in a test build (4 played at 2560x1440); not yet with two real machines. Mac: not compiled |
| NTP-004 | P1 | Optional local NTP widgets | In Progress | Win, Mac | tests/unit/newtab_config_test.cc; tests/unit/newtab_wallpaper_test.cc; ui/tests/newtab-config.test.mjs; tests/window/sidebarnav_e2e.ps1 (recently closed); tests/newtab/widgets_e2e.ps1, widgets_e2e_mac.sh (reading list, usage meters) | Win, Mac: recently closed (an entry's X removes it, Undo in the toast, stays removed after a restart), today's focus note, quote of the day (local list), reading list (0.2.9, on by default: the newest unread items with site, reading time and progress; a click opens the reader, "Show all" the sidebar sheet; hidden when empty), usage meters (MEM-008, off by default); still to do: tabs from other devices, Shields stats |
| NTP-005 | P2 | Custom URL as NTP | Planned | Win, Mac | — |  |
| NTP-006 | P1 | Live background library | In Progress | Win, Mac | tests/unit/newtab_live_test.cc; ui/tests/newtab-library.test.mjs; ui/tests/newtab-live.test.mjs; tests/newtab/livebg_e2e.ps1; tests/newtab/livebg_e2e_mac.sh; tests/newtab/livebg_fixture.mjs | (2026-12-12) Catalog lines carry a mood collection (8: live_collections.inc), search tags, a small hover preview and the loop length. Customize shows the current clip and "Open library"; the library (lazy chunk) has search (typo-tolerant), collection chips with counts, a Downloaded filter, a 16:9 poster grid with posters fetched per card in view, muted hover previews, a progress ring while a chosen clip downloads, keyboard, RTL, light/dark. Checked end to end with a 70-clip fixture catalog; the real catalog (previews, collections, tags of the shipped clips) comes with the new clips. Not yet looked at by the owner. |
| NTP-007 | P1 | Only the live backgrounds in use on disk | In Progress | Win, Mac | tests/unit/newtab_live_test.cc (OnlyTheClipsInUseStay, PreviewCacheIsLru); tests/newtab/livebg_e2e.ps1; tests/newtab/livebg_e2e_mac.sh | (2026-12-12) Once a chosen clip is shown, every other downloaded video no profile uses is deleted (all profiles' newtab.db read-only; an unreadable profile cancels the cleanup), also once after start; posters stay; previews are a 32 MB LRU cache; "On this device" footer. A video open in another window when it is deleted on Windows is removed at the next start. |
| NTP-008 | P2 | Six more new tab layouts | In Progress | Win, Mac | ui/tests/newtab-layouts.test.mjs; tests/unit/newtab_config_test.cc; tests/newtab/layouts_e2e.ps1; tests/newtab/layouts_e2e_mac.sh | 2026-12-14 (0.3.7): Focus, Dashboard, Zen, Split, Agenda, Cinema; e2e 81/0 Win + Mac |
| NTP-009 | P2 | Clock styles | In Progress | Win, Mac | same as NTP-008 | 2026-12-14 (0.3.7): 6 digital + 5 analog faces; pause when hidden |
| NTP-010 | P2 | Favorite live backgrounds | In Progress | Win, Mac | tests/unit/newtab_live_favorites_test.cc; tests/newtab/livebg_e2e.ps1; tests/newtab/livebg_e2e_mac.sh | 2026-12-14 (0.3.7): heart + Favorites section (downloaded or not), synced with settings; e2e 74/0 Win + Mac; sync between two devices not tested |
| STR-001 | P0 | Startup options; continue by default | In Progress | Win, Mac | tests/unit/session_model_test.cc; tests/unit/session_store_test.cc; tests/defaultbrowser/defaultbrowser_e2e.ps1 | Win + Mac: continue (default since the 2026-12-08 decision; profiles that never chose switch to it) / clean NTP / specific pages; NTP "Restore previous session" (prominent after a crash). Command-line URLs replace the NTP / startup pages, or join a restored session. No pinned tabs yet |
| STR-002 | P0 | Continue where you left off | In Progress | Win, Mac | tests/unit/session_store_test.cc; tests/window/lasttab_e2e.ps1 | Win: restores windows, tabs, active tab per window, every profile open at exit; no groups/pinned/bounds yet; after the app quit by closing its last tab, that window comes back with the tab it had (Win + Mac e2e) |

## 10.1 Bookmarks

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| BMK-001 | P0 | Add/edit/remove bookmarks | In Progress | Win, Mac | tests/unit/bookmarks_store_test.cc; tests/unit/bookmarks_url_test.cc; tests/window/bookmarksbar_e2e.ps1 | Win: sidebar star + editor (Ctrl+D; "Favorites" in the sidebar), add/edit/remove in the manager. Mac: not compiled |
| BMK-002 | P0 | Folders and bookmarks bar | In Progress | Win, Mac | tests/unit/bookmarks_store_test.cc | Win: nested folders, drag-and-drop in the manager, Bookmarks bar / Other roots; visible bookmarks bar (TB-004, tests/window/bookmarksbar_e2e.ps1) |
| BMK-003 | P0 | Bookmark manager page | In Progress | Win, Mac | tests/unit/bookmarks_store_test.cc | Win: veyra://bookmarks/ (tree, search, multi-select, move, sort, undo, Recently deleted). Mac: not compiled |
| BMK-004 | P0 | Bookmark import/export | In Progress | Win, Mac | tests/unit/bookmarks_netscape_test.cc | Netscape HTML import/export in core only; no UI, no browser importers |
| BMK-005 | P0 | Stable GUIDs; recently deleted area | In Progress | Win, Mac | tests/unit/bookmarks_store_test.cc | Win: stable GUIDs, Recently deleted (30 days) with restore/purge, sync tombstones. Mac: not compiled |
| BMK-006 | P1 | Bookmark all tabs / open folder | Planned | Win, Mac | — |  |
| BMK-007 | P1 | Bookmarks sidebar panel | In Progress | Win, Mac | tests/window/bookmarksbar_e2e.ps1 | Win: the star's Favorites popover (right-click the star, the editor's list button, or a click where the page cannot be a favorite): sections, folders, search, open in tab/background/window, remove with Undo, favorites bar switch, manager link; no drag reorder. Mac: not compiled |
| BMK-008 | P2 | Tags, notes, dead-link finder | Planned | Win, Mac | — |  |

## 10.2 History

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| HIS-001 | P0 | Record visits in SQLite | In Progress | Win, Mac | tests/unit/history_store_test.cc; tests/unit/history_url_test.cc | Win: visits recorded to history.db on a DbWorker. Mac: not compiled |
| HIS-002 | P0 | History page with search/delete | In Progress | Win, Mac | tests/unit/history_store_test.cc | Win: veyra://history/ grouped by day, search, delete entry/day/range/site. Mac: not compiled |
| HIS-003 | P0 | Clear browsing data dialog | In Progress | Win, Mac | — | Win: settings dialog clears history (time range), cookies, cache and saved passwords (unchecked by default; tombstones, so the deletion syncs); no downloads/autofill/site-settings categories 2026-12-13 (0.3.7): "Cookies" also clears site storage (local storage, IndexedDB, cache storage, service workers) live and, for what the running browser holds, at the next start; per-site Chromium lists cleared with History / Cookies; tests/privacy/clear_data_e2e.ps1 77 Win, clear_data_e2e_mac.sh 76 Mac |
| HIS-004 | P0 | History retention and pruning | In Progress | Win, Mac | tests/unit/history_store_test.cc | Win: retention setting, pruning every 6 h. Mac: not compiled |
| HIS-005 | P1 | Instant FTS5 history search | In Progress | Win, Mac | tests/unit/history_store_test.cc | Win: FTS5 search; 200k entries < 50 ms (PERF-021) not measured |
| HIS-006 | P2 | Opt-in local page-content index | Planned | Win, Mac | — |  |
| HIS-007 | P0 | No history in private; exclusions | In Progress | Win, Mac | tests/unit/history_store_test.cc; tests/unit/history_url_test.cc; --veyra-private-test | Win: private tabs never recorded; never-record sites. Mac: not compiled |

## 10.3 Downloads

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| DL-001 | P0 | Download manager | In Progress | Win, Mac | tests/unit/downloads_model_test.cc; tests/unit/downloads_store_test.cc; tests/unit/downloads_file_names_test.cc | Win: veyra://downloads/ with progress, speed, pause/resume/cancel/retry/open/show/remove. Mac: not compiled |
| DL-002 | P0 | Download settings | In Progress | Win, Mac | tests/unit/settings_schema_test.cc, tests/unit/downloads_save_as_test.cc, tests/basics/basics_e2e.ps1 | Win: default folder and ask-where prefs in settings; no per-type "always open". 2026-12-01: "Save link / image / video as" always shows the save dialog like Chrome (the menu command is remembered per tab and URL, `app/features/downloads/core/save_as.h`); the dialog proposes the folder last saved to; a cancelled dialog leaves no download; ordinary downloads still follow ask-where (e2e answers the dialog through a test hook; not yet tried by hand; Mac path written, untested) |
| DL-003 | P0 | Mark-of-the-Web / quarantine on downloads | In Progress | Win, Mac | tests/unit/downloads_file_names_test.cc | Win: Zone.Identifier checked after each download, written if missing; macOS quarantine not checked |
| DL-004 | P0 | Dangerous download warnings | In Progress | Win, Mac | tests/unit/downloads_danger_test.cc | Win: risky file types need confirmation before opening; HTTP-on-HTTPS downloads not verified |
| DL-005 | P1 | Download bubble and panel | In Progress | Win, Mac | tests/unit/downloads_model_test.cc | Win: sidebar downloads button (progress ring, popover); no sidebar downloads panel |
| DL-006 | P1 | Taskbar/Dock download progress | In Progress | Win, Mac | — | Win: taskbar progress per window; macOS Dock not built |
| DL-007 | P1 | Optional Safe Browsing download checks | Planned | Win, Mac | — |  |
| DL-008 | P1 | Smart Downloads: categories | In Progress | Win, Mac | tests/unit/downloads_file_kind_test.cc; ui/tests/downloads-organize.test.mjs; `tests/tools/tools_e2e.ps1`, `tools_e2e_mac.sh` | Win, Mac (0.2.9): every item carries `kind` (name + MIME) and, in downloads.list, `fileKind` from the finished file's first 64 bytes (PDF, OLE/ZIP-based Office files, PNG/JPEG/GIF/WebP/TIFF, MP3/FLAC/Ogg/WAV, MP4/WebM/FLV, PE/ELF/Mach-O/pkg/deb/rpm, ZIP/RAR/7z/gzip/xz/zstd/cab, ...; read once per item, cached); veyra://downloads/ chips with counts (All, Documents, Images, Video, Audio, Archives, Apps & installers, Code & data, Other). Files are never moved or renamed. No thumbnails (each would mean reading the image file into the page) |
| DL-009 | P1 | Downloads: date/site sections, search, keyboard | In Progress | Win, Mac | ui/tests/downloads-organize.test.mjs; `tests/tools/tools_e2e.ps1`, `tools_e2e_mac.sh` | Win, Mac (0.2.9): Today / Yesterday / This week / Earlier or "Group by site" (remembered), search as you type over name, site, address, MIME type, extension and category words (English and Arabic, folded), arrows/Home/End between rows, Enter opens, Delete removes from the list; the list is a lazy chunk of the page |
| DL-010 | P0 | Risky downloads wait for the user | In Progress | Win, Mac | tests/unit/downloads_risk_test.cc; tests/downloads/dlrisk_e2e.ps1 (35 checks + EICAR phase); tests/downloads/dlrisk_e2e_mac.sh (32 checks) | 0.3.6 (security audit S7): Chromium's own dangerous-download hold does not run under CEF once OnBeforeDownload picks the path, so Veyra holds (Keep / Discard) only: Explorer-read types (.library-ms, .searchConnector-ms, .scf, .url, .lnk ...) always; programs only for decoy names, plain HTTP from the internet, data:/foreign blob: URLs or no user action. Multiple automatic downloads ask per site (session only). Mark-of-the-Web / quarantine were already set by Chromium. Antivirus-removed downloads show "Removed". Setting "Warn about risky downloads" (default on) |

## 10.4 Reading List

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| RL-001 | P1 | Reading list | In Progress | Win, Mac | ui/tests/readinglist.test.mjs; tests/unit/readinglist_test.cc; tests/readinglist/readinglist_e2e.ps1; tests/readinglist/readinglist_e2e_mac.sh | Win+Mac: add from the address field, page/link and tab menus, Ctrl/Cmd+Shift+D, palette; sidebar sheet (Ctrl/Cmd+Shift+L, main menu): unread/read, search, read toggle, remove with Undo, open / open in reader. Not in private windows. Not checked by a person |
| RL-002 | P1 | Reading list sync | In Progress | Win, Mac | tests/unit/readinglist_test.cc (merge laws, convergence simulation); tests/sync/sync_readinglist_e2e.ps1 | Win: `readinglist_<sync id>` (PlainRecord 19, SYNC_PROTOCOL 13 / 13.1), per-unit LWW, Settings -> Sync "Reading list" switch; e2e against a throwaway server. Offline copies are not synced |
| RL-003 | P2 | Offline reading list copies | In Progress | Win, Mac | tests/unit/readinglist_test.cc; tests/readinglist/readinglist_e2e.ps1; tests/readinglist/readinglist_e2e_mac.sh | Win+Mac: pages saved from a tab keep a stripped copy (2 MB each, 200 MB per profile, least recently opened evicted); opens with the network blocked; images need the network |

## 11.1 Profiles

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| PRF-001 | P0 | Fully isolated multiple profiles | In Progress | Win, Mac | tests/unit/profiles_store_test.cc; tests/unit/profiles_names_test.cc; --veyra-profile-test | Win: own context, prefs and feature DBs per profile (cookie/history isolation checked). Mac: not compiled. Sync: a profile links to an account profile (profiles.db sync_id, round 11; tests/unit/sync_collections_test.cc) |
| PRF-002 | P0 | Profile picker and switcher | In Progress | Win, Mac | tests/unit/profiles_store_test.cc | Win: optional startup picker (veyra://profiles/), sidebar switcher, windows of several profiles at once. Mac: not compiled |
| PRF-003 | P0 | Profile name, avatar, accent | In Progress | Win, Mac | tests/unit/profiles_names_test.cc; tests/unit/profiles_store_test.cc; tests/unit/profiles_picture_test.cc; ui/tests/picture.test.mjs | Win: name, color, avatar, profile picture (cropped in Settings > Profiles, synced with the profile, 2026-12-05); sidebar profile button and tint. Mac: not compiled |
| PRF-004 | P1 | Per-profile taskbar/Dock identity | In Progress | Win, Mac | — | Win: own AppUserModelID per non-Default profile; no icon badge. macOS Dock not built |
| PRF-005 | P1 | Open link in another profile | Planned | Win, Mac | — |  |
| PRF-006 | P1 | Guest window | Planned | Win, Mac | — |  |
| PRF-007 | P1 | Delete profile with full removal | In Progress | Win, Mac | tests/unit/profiles_store_test.cc; --veyra-profile-test | Win: delete closes the windows and removes the directory (retried at next start); its OS keystore item (password vault key `passwords.vault.<dir>`) is deleted once the directory is gone (no test yet) |
| PRF-008 | P2 | Per-site profile routing rules | Planned | Win, Mac | — |  |
| PRF-009 | P3 | Container tabs | Planned | Win, Mac | — |  |

## 11.2 Private Browsing

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| INC-001 | P0 | Private windows: in-memory, no disk writes | In Progress | Win, Mac | tests/privacy/private_disk_diff.ps1 (--veyra-private-test); tests/unit/private_browsing_test.cc | Win: shared in-memory context; disk diff + token scan PASS. The installation-wide GPU shader cache (GrShaderCache) may be written while a private window draws; excused on purpose (docs/KNOWN_GAPS.md). Mac: not compiled |
| INC-002 | P0 | Destroy private data on last close | In Progress | Win, Mac | tests/privacy/private_disk_diff.ps1 | Win: context released with the last private window, next one starts fresh (checked). Mac: not compiled |
| INC-003 | P0 | Distinct, non-overridable private styling | In Progress | Win, Mac | tests/privacy/private_disk_diff.ps1; tests/unit/private_browsing_test.cc | Win: private tint on the sidebar and every internal page, "(Private)" title; no distinct icon |
| INC-004 | P0 | Extensions off in private by default | In Progress | Win, Mac | — | Win: extension buttons hidden and extensions.open refused in private; per-extension allow not built |
| INC-005 | P0 | Private: no suggestions, AI, sync | In Progress | Win, Mac | tests/unit/search_suggest_test.cc; tests/omnibox/omnibox_e2e.ps1 | Win: no remote suggestions in private windows unless "Search suggestions in private windows" is on (requests then use the private in-memory context); history is read, never written; AI and sync do not exist yet |
| INC-006 | P1 | Private downloads removed from list | In Progress | Win, Mac | tests/unit/downloads_store_test.cc | Win: private downloads kept in memory only, dropped when the last private window closes |
| INC-007 | P1 | Third-party cookies blocked in private | In Progress | Win, Mac | tests/privacy/private_disk_diff.ps1; tests/unit/shields_site_policy_test.cc; tests/privacy/privacy_e2e.ps1 -Private | Win: third-party cookies blocked in the private context (tested with a cross-site fixture); Shields at least Standard; a user's per-site "allow third-party cookies" rule also applies there (Chromium inherits cookie exceptions) |
| INC-008 | P2 | OS-auth lock for private windows | Planned | Win, Mac | — |  |

## 12. Session Restoration & Crash Recovery

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| SES-001 | P0 | Continuous debounced session saving | In Progress | Win, Mac | tests/unit/session_model_test.cc; tests/unit/session_store_test.cc; tests/unit/session_placement_test.cc; tests/session/session_e2e.ps1; tests/session/session_e2e_mac.sh | Win + Mac: saved 1 s after a change, at least every 5 s, and on every way out (Quit / Cmd+Q, last window, update restart, OS session end: WM_ENDSESSION on Windows, NSWorkspaceWillPowerOffNotification on macOS, the latter not tested by a real power off). Windows (bounds, maximized / full screen, system full screen, tab panel hidden), tabs (order, active, pinned, groups, names, muted, ghost). Restore is the default startup mode (schema v8). No back/forward history or scroll position (KNOWN_GAPS #24) |
| SES-002 | P0 | Atomic session writes, 3 snapshots | In Progress | Win, Mac | tests/unit/session_store_test.cc | Win: one SQLite transaction per save, last 3 snapshots kept. Mac: not compiled |
| SES-003 | P0 | Restore after unclean exit | In Progress | Win, Mac | tests/unit/session_store_test.cc; tests/session/session_e2e.ps1; tests/session/session_e2e_mac.sh | Win + Mac: unclean-exit marker; with the default (continue) the windows come back silently after a browser-process crash (a real crash through a test hook), else the NTP offers restore |
| SES-004 | P0 | Renderer crash page | In Progress | Win, Mac | --veyra-self-test (crashed-page, crashed-retry); tests/unit/error_pages_test.cc | Win: crashed-tab page with Reload, other tabs unaffected. Mac: not compiled |
| SES-005 | P0 | GPU process crash handling | In Progress | Win, Mac | tests/unit/gpu_crashes_test.cc; tests/reliability/reliability_e2e.ps1 (--veyra-reliability-test: gpu-crash-counted, gpu-offer-notice, gpu-off-after-restart) | Win: GPU restarts counted (OnBeforeChildProcessLaunch); 3rd crash offers Turn off hardware acceleration (--disable-gpu at next start, Settings > System switch); real crashes via chrome://gpucrash. Mac: not compiled |
| SES-006 | P0 | Hung page dialog | In Progress | Win, Mac | tests/reliability/reliability_e2e.ps1 (--veyra-reliability-test) | Win: tab-scoped notice bar (Wait / Close page) instead of a modal dialog, from OnRenderProcessUnresponsive; Wait asks again later. Mac: not compiled |
| SES-007 | P1 | Crash-loop Safe Mode | In Progress | Win, Mac | tests/unit (startup crashes; session_keeptabs_test.cc); tests/reliability/reliability_e2e.ps1 (--veyra-reliability-test); tests/session/keeptabs_e2e.ps1 + keeptabs_e2e_mac.sh, 2026-12-10 | Win + Mac: runs not "settled" 60 s after start count as startup crashes (a kill counts too). After 3 in a row the next start no longer drops the session (SES-012, 2026-12-10): every tab comes back asleep, a new tab page in front, and a notice names the page that was open ("Load it anyway"); startup pages are skipped. No full Safe Mode UI (extensions stay on) |
| SES-008 | P1 | Form data restoration | Planned | Win, Mac | — |  |
| SES-009 | P1 | Named saved sessions | Planned | Win, Mac | — |  |
| SES-012 | P0 | Tabs are only removed by the user | In Progress | Win, Mac | tests/unit/session_keeptabs_test.cc; tests/session/keeptabs_e2e.ps1 and keeptabs_e2e_mac.sh (pinned Kanban board, 2 kills within a second, 3 quick quits, 3 startup crashes, Load it anyway), 2026-12-10 | Win + Mac: runs.wrote (schema v10): a run that never saved does not replace the restore source; the auto restore uses the newest snapshot as long as no later run wrote one (before: only when it was the previous run's, so a run killed in its first second lost the session). Crash loop: asleep restore + notice (session.crashLoop). Pinned tabs come back in every startup mode. Not covered: the macOS "keep running without a window" setting was not re-tested |
| SES-010 | P0 | Local crash dumps, opt-in upload | In Progress | Win, Mac | tests/reliability/reliability_e2e.ps1 (--veyra-reliability-test) -CrashReports; tests/session/session_e2e.ps1 | Win + Mac: local Crashpad reports only (resources/crash_reporter.cfg, no upload URL; VEYRA_CRASH_REPORTS on in release); listed in Settings → System with Save report (REL-011); the installed launcher removes the Crashpad upload-URL environment variables (not run end to end). No opt-in upload, no veyra://crashes page |

## 13. PDF, Media, Codecs & DRM

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| MED-001 | P0 | Built-in PDF viewer | In Progress | Win, Mac | manual | Win: Chromium PDF viewer in Chrome-style tabs (toolbar, zoom, print, download). Mac: not compiled |
| MED-002 | P0 | Open codecs, hardware decode | Planned | Win, Mac | — |  |
| MED-003 | P1 | Proprietary codecs via custom CEF build | In Progress | Win, Mac | manual (H.264/AAC/HEVC MSE support, H.264 MP4 playback, AAC decode) | Win: local CEF build used with `-DVEYRA_CEF_ROOT` (ADR-0006); prebuilt CEF stays the default; the local build is checked by its version string only (THREAT_MODEL R15). Mac: not built |
| MED-004 | P2 | Widevine DRM (likely Blocked) | Planned | Win, Mac | — | Expected Blocked (VMP); see KNOWN_GAPS |
| MED-005 | P0 | Autoplay policy | In Progress | Win, Mac | tests/privacy/autoplay_e2e.ps1 [-Private]; tests/unit/privacy_policy_test.cc | Win: sound waits for an interaction with the page (MEI bypass off), muted autoplay plays, per-site allow / block and default on veyra://settings/site (block = Chromium's default rule, not "no autoplay"; cannot override a global allow); persists, private windows inherit (tested). Mac: not compiled |
| MED-006 | P1 | Global media controls and OS integration | Planned | Win, Mac | — |  |
| MED-007 | P1 | WebRTC, camera, mic, screen share | Planned | Win, Mac | — |  |
| MED-008 | P1 | Picture-in-Picture incl. Document PiP | Planned | Win, Mac | — |  |
| MED-009 | P2 | Open PDFs externally option | Planned | Win, Mac | — |  |

## 13.1 Ambient Sounds & Music Player

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| AMB-001 | P1 | Page-independent ambient/music player | In Progress | Win, Mac | tests/unit/ambient_*_test.cc, tests/ambient/ambient_e2e.ps1 | Win: native per-profile player in the browser process, keeps playing across tabs/windows; Mac: not compiled |
| AMB-002 | P1 | Sidebar footer button and mini-player | In Progress | Win, Mac | ui/tests/ambient.test.mjs, manual (screenshots) | Win: footer button (click toggles; chevron/right-click opens the lazy mini-player), palette command; no toolbar placement or side panel yet; Mac: not compiled |
| AMB-003 | P1 | Bundled offline CC0 ambient library | In Progress | Win, Mac | tests/unit/ambient_dsp_test.cc | Win: 11 seamless sounds synthesized live (no files); birds and café murmur need CC0 recordings; Mac: not compiled |
| AMB-004 | P1 | Multi-sound mixer and presets | In Progress | Win, Mac | tests/unit/ambient_*_test.cc, tests/ambient/ambient_e2e.ps1 | Win: per-sound and master volume, 7 presets, named mixes in ambient.db; Mac: not compiled |
| AMB-005 | P1 | Local music playback | Planned | Win, Mac | — |  |
| AMB-006 | P2 | Internet radio streams | In Progress | Win, Mac | tests/ambient/ambient_youtube_e2e.ps1 (needs the network, skips offline); ui/tests/ambient-youtube.test.mjs | Win: custom sources from a YouTube link, played by YouTube's embed player (youtube-nocookie.com) in one hidden browser with its own in-memory context (loop whole or A-B, fades, speed, mixer, sleep timer, ducking); starts only on a user action. Radio / stream URLs not done. Mac: not compiled |
| AMB-007 | P1 | Sleep/focus timer with fades | In Progress | Win, Mac | tests/unit/ambient_*_test.cc, tests/ambient/ambient_e2e.ps1 | Win: S-curve fade in/out, sleep timer with configurable fade-out; focus cycles (P2) not done; Mac: not compiled |
| AMB-008 | P1 | Auto-ducking for web audio | In Progress | Win, Mac | tests/unit/ambient_*_test.cc, tests/ambient/ambient_e2e.ps1 | Win: duck (default 20 %) / pause / ignore from the tab speaker state (TAB-005); calls without audible media not detected; Mac: not compiled |
| AMB-009 | P1 | OS media controls integration | Planned | Win, Mac | — |  |
| AMB-010 | P1 | Native low-memory playback budget | In Progress | Win, Mac | tests/unit/ambient_mixer_test.cc, tests/ambient/ambient_e2e.ps1 -Measure | Win: WASAPI on a dedicated audio thread, nothing while stopped; 3-sound mix 0.3-0.9 % of one i5-8600K core, +0.5 MB private; M2 not measured; Mac: CoreAudio sink is a stub, not compiled |
| AMB-011 | P1 | Player settings and mixes sync | In Progress | Win, Mac | tests/unit/sync_ambient_test.cc, tests/unit/ambient_model_test.cc, tests/sync/syncpin_e2e.ps1, tests/sync/sync_pair_e2e_mac.sh | 2026-12-08: per-profile `ambient_<sync id>` collection (`PlainRecord.ambient = 21`, SYNC_PROTOCOL 13.1): saved mixes, YouTube sources and the default mix, whole-item LWW, deletes win over older edits, no duplicates on the first sync, a different mix with the same name arrives as "(2)"; Settings → Sync "Ambient mixes"; player prefs travel with "settings"; playback never synced. Win: two-browser e2e on the live test server (mix ~0.5 s) |
| AMB-012 | P1 | Player makes no network requests | In Progress | Win, Mac | tests/unit/ambient_model_test.cc, tests/ambient/ambient_e2e.ps1, tests/ambient/ambient_youtube_e2e.ps1 | Win: bundled sounds make no network requests, no listening log; only named mixes, settings and YouTube sources stored; YouTube sources are the one network use, only after a user action (NETWORK_ENDPOINTS R17); Mac: not compiled |
| AMB-013 | P2 | Animated level indicator | In Progress | Win, Mac | manual (screenshots) | Win: animated level bars on the footer button while playing, still with reduced motion; Mac: not compiled |

## 14. Extensions

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| EXT-001 | P1 | Chrome MV3 extension support | In Progress | Win, Mac | manual (UI Automation); tests/extensions/extension_popup_e2e.ps1 (unpacked fixture via --load-extension) | Win: Bitwarden installed from the Chrome Web Store and persists; an unpacked MV3 test extension (tests/fixtures/extensions/popup_size) loads and its popup works; see docs/EXTENSIONS_COMPAT.md. Mac (2026-12-14, `--veyra-chrome-tabs` only; the default Alloy tabs have none): an unpacked MV3 fixture loads and its popup runs (`mac_chrome_tabs_e2e_mac.sh`, `tools_e2e_mac.sh`); Web Store install not checked on the Mac |
| EXT-002 | P1 | veyra://extensions management page | In Progress | Win, Mac | — | Win: installed list read from the profile (Secure Preferences + manifests); management = chrome://extensions via the puzzle button |
| EXT-003 | P1 | Extension actions in Veyra toolbar | In Progress | Win, Mac | manual (UI Automation); tests/extensions/extension_popup_e2e.ps1 (--veyra-extpopup-test) | Win: sidebar row under the address field opens action popups sized to the popup page (Chromium auto-resize, 25x25..800x600, follows content changes), with rounded corners, theme border, shadow and a short fade-in; the button shows pressed while open; Esc, a click outside or the button again closes it, one at a time. Light-only popups without a page background render on white in the dark theme, as in Chrome (KNOWN_GAPS #17; checked with the popup_plain fixture in light + dark and all six finishes, 2026-11-27). Limitation: popups can't fully act on the active tab (background-service queries, no activeTab grant) — see docs/EXTENSIONS_COMPAT.md |
| EXT-004 | P1 | Extension permission warnings | In Progress | Win, Mac | — | Win: Chrome install prompt lists permissions (shown as its own dialog window) |
| EXT-005 | P1 | Compat list; must-have set tested | In Progress | Win, Mac | manual (UI Automation) | Bitwarden, Dark Reader, Google Translate install and open their popups; popups can't see the active tab (open issue) — docs/EXTENSIONS_COMPAT.md |
| EXT-009 | P1 | Extension pop-ups positioned correctly | In Progress | Win, Mac | tests/extensions/extension_popup_e2e.ps1 (--veyra-extpopup-test) | Win: action popups float right of the sidebar, top-aligned with the clicked button, kept on screen (flip left / clamp to the work area); checked light and dark. In-page pop-ups (selection bubble, autofill menu) not checked. Mac: not compiled |
| EXT-010 | P0 | Never load other browsers' external extensions | In Progress | Win, Mac | manual | Phase 1 (Win): `--disable-default-apps` skips the external providers (registry + external JSON). The `external_registry_loader_win.cc` "Missing value path" log line is gone and the PDF viewer still works. Mac not checked; no automated test yet. Mac (2026-12-14, source check): `--disable-default-apps` returns before any external provider is made (`external_provider_impl.cc`), so neither `/Library/Application Support/Google/Chrome/External Extensions` nor `<user data>/External Extensions` is read |
| EXT-011 | P1 | Extension button menu | In Progress | Win | `tests/tools/tools_e2e.ps1`, `tools_e2e_mac.sh` (fixture tests/fixtures/extensions/menu_options) | Win (0.2.9): right-click, the context-menu key or Shift+F10 on an extension button: name, Options (if any), site access (on click / on this site / on all sites, http(s) pages, through Chromium's developerPrivate API in a hidden chrome://extensions page), Manage extension (chrome://extensions/?id=), Remove from Veyra... (Chromium's own confirmation, chrome.management.uninstall). No Pin/Unpin (no pinning in Veyra). Mac: no extensions (KNOWN_GAPS 14, 21) |
| EXT-006 | P1 | Extension auto-updates | Planned | Win, Mac | — |  |
| EXT-007 | P1 | No extra extension privileges | Planned | Win, Mac | — |  |
| EXT-008 | — | Note: MV2 unavailable upstream | Planned | Win, Mac | — | Informational note, not a deliverable |

## 15.1 Security Invariants (non-negotiable, tested on every build)

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| SEC-001 | P0 | Sandbox always enabled | In Progress | Win, Mac | tests/security/check_sandbox.ps1 | Phase 1 (Win): automated token check passes (renderers Untrusted, GPU Low); network service Medium = WARN; CI step non-blocking |
| SEC-002 | P0 | Site isolation always enabled | In Progress | Win, Mac | tests/security/check_sandbox.ps1; tests/security/scan_forbidden_switches.ps1 | Win: Site Per Process verified manually; scans reject site-isolation-disabling switches/features. Mac: not compiled |
| SEC-003 | P0 | No dangerous switches in release | In Progress | Win, Mac | tests/security/scan_forbidden_switches.ps1 + check_sandbox.ps1 + check_remote_debugging.ps1 | Win: static scan + runtime checks pass; --remote-debugging-* stripped from the command line in every build; scan runs in CI |
| SEC-004 | P0 | Chromium certificate verification only | In Progress | Win, Mac | tests/unit/error_pages_test.cc | Win: OnCertificateError not overridden; Chromium verifier and interstitial used. Mac: not compiled |
| SEC-005 | P0 | Chromium-style certificate interstitials | In Progress | Win, Mac | tests/unit/error_pages_test.cc; manual | Win: OnCertificateError is not overridden; Veyra's error pages skip every certificate/pinning error, so Chromium's interstitial stays (verified with self-signed.badssl.com). HSTS no-bypass not yet verified |
| SEC-006 | P0 | Web/extensions cannot reach Veyra internals | In Progress | Win, Mac | tests/unit/internal_pages_test.cc; tests/unit/error_pages_test.cc; tests/security/scheme_isolation_e2e.ps1 | Win: web content cannot navigate to veyra:// (links, redirects, popups, subframes) or load veyra:// subresources (audit 2026-11-25 F2); extension popups refuse every veyra:// URL; bridge only for UI/internal pages. 2026-12-12 (audit S1/S4): each internal page gets only its own features' events (the sync recovery key no longer reaches other pages); tab pages cannot open devtools:, the Vault file viewer or sidebar/overlay hosts |
| SEC-007 | P0 | Strict CSP on internal pages | In Progress | Win, Mac | — | Win: CSP header on veyra:// responses (app/core/ui_scheme.cc); no automated check |
| SEC-008 | P0 | No remote code execution paths | In Progress | Win, Mac | tests/unit/shields_filter_lists_test.cc | Filter lists are data (adblock-rust, sanity checks); no update/code-download path exists yet |
| SEC-009 | P0 | Untrusted handling of all IPC messages | In Progress | Win, Mac | tests/unit/internal_pages_test.cc; tests/unit/parser_robustness_test.cc | Win: bridge checks sender, origin, size and per-command argument types/ranges, fails closed; randomized robustness test of the parsers behind it (SEC-040, 2026-12-12) |

## 15.2 Secure Navigation & Web Security

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| SEC-020 | P0 | HTTPS-First, optional HTTPS-Only | In Progress | Win, Mac | unit (url_input_test, https_only tests); tests/security/https_only_e2e.ps1; tests/security/https_only_e2e_mac.sh | Typed public hosts default to https://. 2026-12-13 (0.3.7): optional HTTPS-Only (`security.httpsOnly`, off by default): an http:// page is upgraded when its https:// answers, else the warning page `veyra://insecure-site/` (continue once / go back); LAN, CGNAT, *.ts.net, .local exempt. e2e 26/26 Win + Mac. Automatic HTTPS-First fallback when off: not built |
| SEC-021 | P0 | Mixed content blocking | In Progress | Win, Mac | tests/privacy/privacy_e2e.ps1 (default read back) | Win: Chromium default (active mixed content blocked) read back in the e2e test; behaviour not tested (needs an HTTPS fixture) |
| SEC-022 | P0 | Configurable DNS-over-HTTPS | In Progress | Win, Mac | tests/privacy/privacy_e2e.ps1; tests/privacy/privacy_e2e_mac.sh; tests/unit/privacy_secure_dns_test.cc | Settings → Privacy and security → Secure DNS (off / automatic / secure: Cloudflare, Quad9, Mullvad, NextDNS, custom). 2026-12-13 (0.3.7): **on by default with Quad9** for fresh installs and installs whose user never chose (a user choice or policy is kept); error pages hint when the DNS server fails; Google error-page probes off |
| SEC-023 | P0 | Pop-up blocking with exceptions | In Progress | Win, Mac | tests/privacy/privacy_e2e.ps1; tests/unit/shields_popup_guard_test.cc; tests/shields/shields_v3_e2e.ps1 (+ _mac.sh) | Win: Chromium blocks pop-ups without a gesture (tested); per-site exceptions and default on veyra://settings/site. Shields v3 pop-up guard (Win + Mac e2e, local fixtures): click-anywhere window.open, invisible full-page link / iframe overlays (defused, the click reaches the page), link swapped on mousedown (the real link opens), tab-under, several tabs per click, about:blank pop-ups, unclicked ad iframes and `$popup` rules blocked; target=_blank, middle / Ctrl / Cmd clicks and a site button sign-in pop-up still open. Indicator: Shields counter + panel "Pop-ups blocked: N · Allow on this site" (pref `shields.popupAllow`, synced). No address-bar icon; not yet tried by a human or on real ad-heavy sites |
| SEC-024 | P0 | External protocol handler prompts | In Progress | Win, Mac | tests/privacy/privacy_e2e.ps1; tests/unit/privacy_policy_test.cc | Win: abused/internal schemes blocked, others via Chromium's dialog, mailto/news via Veyra confirmation; decisions tested, dialogs not (test never launches) |
| SEC-025 | P0 | file:// access restrictions | In Progress | Win, Mac | tests/privacy/privacy_e2e.ps1 | Win: Chromium defaults verified: web pages cannot fetch/frame file://, a file:// page cannot read its neighbour |
| SEC-026 | P1 | Address bar anti-spoofing | Planned | Win, Mac | — |  |
| SEC-027 | P1 | Private Network Access protections | Planned | Win, Mac | — |  |

## 15.3 Per-Site Permissions & Cookie Controls

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| PERM-001 | P0 | Permission prompts for all capabilities | In Progress | Win, Mac | — | Win: Chrome-style tabs show Chrome permission bubbles (separate top-level popup window); Alloy fallback auto-denies. Mac (2026-12-14, `--veyra-chrome-tabs`; the default Alloy tabs deny): Chrome-style tabs show Chrome's bubble (a child window of the tab's window) after Veyra's own policy (DL-010); a background tab's request waits until the tab is shown (`mac_chrome_tabs_e2e_mac.sh`) |
| PERM-002 | P0 | Omnibox-anchored, origin-showing prompts | In Progress | Win, Mac | — | Win: Chrome bubble shows origin; anchored at tab area top-left, not at Veyra address field yet |
| PERM-003 | P0 | Per-site settings page | In Progress | Win, Mac | tests/privacy/privacy_e2e.ps1; tests/unit/privacy_site_keys_test.cc; tests/unit/internal_pages_test.cc | Win: veyra://settings/site/<origin> (permissions, cookie rule, data, reset) and /site/ (all sites, defaults); persists across restart (tested) |
| PERM-004 | P1 | Quiet notification prompts | Planned | Win, Mac | — |  |
| PERM-005 | P1 | Auto-revoke unused permissions | Planned | Win, Mac | — |  |
| PERM-006 | P0 | Third-party cookie blocking and controls | In Progress | Win, Mac | tests/privacy/privacy_e2e.ps1; tests/unit/privacy_site_keys_test.cc | Win: third-party cookies blocked by default, per-site allow / clear on exit / block (allow tested; clear-on-exit not tested); no global "clear on close" option yet |
| PERM-007 | P0 | Cookie and site data viewer | In Progress | Win, Mac | tests/privacy/privacy_e2e.ps1 | Win: cookies per site (metadata only), storage usage, delete per site / all (tested); storage-only sites not listed; no localStorage/IndexedDB breakdown |
| PERM-008 | P1 | OS privacy permission guidance (TCC) | Planned | Win, Mac | — |  |

## 15.5 Secure Development

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| SEC-040 | P1 | libFuzzer fuzz targets | In Progress | Win, Mac | tests/unit/parser_robustness_test.cc | 2026-12-12 (audit S5): randomized mutation tests (fixed seeds, VEYRA_FUZZ_ITERATIONS) of the parsers of untrusted input (agent HTTP/JSON-RPC/schemas, update manifests and archive paths, sync/Vault protobufs and SSE, search suggestions, Range headers, translation markup, dashboard URLs, bookmark HTML, password CSV, minidumps), run in every unit test run and once under AddressSanitizer; no coverage-guided libFuzzer targets yet |
| SEC-041 | P1 | SBOM per release | Planned | Win, Mac | — |  |
| SEC-042 | P0 | Security checklist on sensitive PRs | Planned | Win, Mac | — |  |
| SEC-043 | P0 | Chromium security update SLA | Planned | Win, Mac | — |  |
| SEC-044 | P1 | Dependency vulnerability monitoring | Planned | Win, Mac | — |  |

## 16.1 No Telemetry & Minimal Outbound Traffic

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| PRIV-001 | P0 | No analytics or telemetry | In Progress | Win, Mac | tests/privacy/netlog_idle.ps1 | Win: no Veyra telemetry; Chromium sync, component updater, segmentation platform, domain reliability off; idle NetLog clean. Mac: not compiled |
| PRIV-002 | P0 | Outbound endpoint register maintained | In Progress | Win, Mac | tests/privacy/netlog_idle.ps1 (allowed_hosts.txt) | docs/NETWORK_ENDPOINTS.md lists R3 (filter lists) and R17 (YouTube embed for ambient sources, 2026-11-25; not on the idle allow-list); idle allow-list check is local only |
| PRIV-003 | P0 | Automated idle-traffic privacy test | In Progress | Win, Mac | tests/privacy/netlog_idle.ps1 | Phase 1 (Win): NetLog idle capture works. Idle phase PASSES at 120 s and 600 s. Local CEF build (2026-11-25): new tab page 180 s idle PASS, two site runs contacted only the sites' own hosts. Settings step not done; not in CI yet |
| PRIV-004 | P0 | Disable/replace Google background services | In Progress | Win, Mac | tests/privacy/netlog_idle.ps1; tests/update/certdata_e2e.ps1; tests/update/certdata_e2e_mac.sh | Phase 1 (Win): component updater, component downloads, network time, AI-Mode eligibility (folae) and search-engine preconnect disabled; no idle Google contacts left. 2026-12-12: a google.com search (90 s NetLog) sent no Google background traffic. 2026-12-13 (0.3.7, ADR-0017): CRLSet and PKI Metadata (CT log list) come from the owner's feed (`<feed>/certdata/`, Google's signed files, checked in Veyra); the mini PC job runs since 2026-12-14; Chromium's component updater is pointed at a refused loopback port. e2e 73 Win / 70 Mac |

## 16.2 Anti-Tracking

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| PRIV-010 | P0 | Block third-party cookies; partitioning | In Progress | Win, Mac | tests/privacy/privacy_e2e.ps1; tests/unit/privacy_policy_test.cc | Win: cookie_controls_mode=1 per profile, tested with a cross-site fixture. Storage partitioning checked on Win and Mac by tests/privacy/fingerprint_e2e (2026-12-12: an embedded third-party localStorage write is invisible to that site at top level); CHIPS as Chromium ships it |
| PRIV-011 | P0 | Network-level tracker blocking | In Progress | Win, Mac | tests/shields/shields_e2e.ps1; tests/unit/shields_engine_test.cc | Win: EasyPrivacy, uBO privacy and Peter Lowe lists in Shields. Mac: not built |
| PRIV-012 | P0 | Strip tracking URL parameters | In Progress | Win, Mac | tests/unit/shields_tracking_params_test.cc; tests/shields/shields_e2e.ps1 | Win: tracking parameters stripped on navigation (setting). Mac: not built |
| PRIV-013 | P0 | Send Global Privacy Control | In Progress | Win, Mac | tests/shields/shields_e2e.ps1; tests/privacy/fingerprint_e2e.ps1; tests/privacy/fingerprint_e2e_mac.sh | Win + Mac: Sec-GPC + navigator.globalPrivacyControl, on by default, setting (both checked 2026-12-12) |
| PRIV-014 | P0 | Strict referrer policy default | In Progress | Win, Mac | tests/privacy/privacy_e2e.ps1; tests/unit/privacy_policy_test.cc | Win: cross-origin referrer capped to the origin even when the page asks for unsafe-url (default "trim"; "strict", "chromium" settings) |
| PRIV-015 | P0 | WebRTC local IP protection | In Progress | Win, Mac | tests/privacy/privacy_e2e.ps1; tests/unit/privacy_policy_test.cc | Win: webrtc.ip_handling_policy=default_public_interface_only by default (setting); no address in ICE candidates (tested) |
| PRIV-016 | P1 | Bounce-tracking mitigation | Planned | Win, Mac | — |  |
| PRIV-017 | P1 | Cookie-banner auto-reject/hide | In Progress | Win, Mac | — | Win: EasyList Cookie list in Standard hides consent banners; no auto-reject |
| PRIV-018 | P2 | Non-breaking fingerprinting mitigations | In Progress | Win, Mac | tests/unit/shields_fingerprint_test.cc; tests/privacy/fingerprint_e2e.ps1; tests/privacy/fingerprint_e2e_mac.sh (74/74 Win and Mac, 2026-12-13) | 0.3.6: "Standard" (default) or Off in Settings, Shields, Protections, plus a per-site switch in the Shields panel: per-site, per-launch noise on canvas / WebGL / audio readouts, WebGL renderer reduced to the GPU maker, hardwareConcurrency 2-8 and deviceMemory 4/8 (never above the real values), Battery API answers like a desktop on mains; every frame incl. about:blank/srcdoc/data:/blob:. Not covered: fonts, workers / service workers / worklets, WebGPU, VideoFrame, captureStream (KNOWN_GAPS). One switch plus per-site exceptions, not one per mitigation |
| PRIV-019 | P1 | Local privacy report | Planned | Win, Mac | — |  |
| PRIV-020 | P1 | Forget this site | Planned | Win, Mac | — |  |
| PRIV-021 | P1 | No hyperlink-auditing pings | Done | Win, Mac | tests/privacy/fingerprint_e2e.ps1; tests/privacy/fingerprint_e2e_mac.sh; tests/privacy/privacy_e2e.ps1 | 2026-12-12: enable_a_ping=false in the global, profile and private contexts (ApplyPageDefaults); `<a ping>` click sends no ping on Win and Mac; pref read back in the privacy self-test |
| PRIV-022 | P1 | Chromium copies of browsing records removed | Done | Win, Mac | tests/unit/profile_files_test.cc; tests/privacy/clear_data_e2e.ps1; tests/privacy/clear_data_e2e_mac.sh | 2026-12-12: Favicons (kept full page URLs incl. search queries) and Sessions_Encrypted added to the startup clean-up (app/core/profile_files.cc); the files exist again during a session and go at the next start. 0.3.6 (privacy audit P4): "Clear data" (cookies or cache) and the history time-range deletes also remove Chromium's hidden lists of visited sites (Network Persistent State, Reporting and NEL, TransportSecurity, DIPS, Shared Dictionary, Trust Tokens, ...) in full at the next start (marker Veyra/clear-host-lists.pending); cookies also clear HTTP auth logins, history clears certificate exceptions. Left: Local Storage / IndexedDB are not cleared by "Cookies", site engagement in Preferences |
| PRIV-023 | P1 | No camera/mic/speaker names for pages | Done | Win, Mac | tests/privacy/fingerprint_e2e.ps1; tests/privacy/fingerprint_e2e_mac.sh | Win: Chromium hides them (Chrome-style tabs). Mac (Alloy tabs, CEF answered "allowed" for every site): a main-world guard installed at commit gives one entry per kind, no names or ids (app/core/media_devices_renderer.cc). Checked in the page, a same-origin frame and a new iframe's empty document; the function keeps Chromium's name, length and errors (it has a prototype property: detectable) |

## 16.3 Ad & Tracker Blocking Engine (Shields)

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| SHLD-001 | P0 | Built-in EasyList/uBO-syntax blocker | In Progress | Win, Mac | tests/unit/shields_engine_test.cc; tests/shields/shields_e2e.ps1 (--veyra-shields-test) | Win: adblock-rust 0.13.6 network, redirect and cosmetic rules (ADR-0005); v1 gaps in KNOWN_GAPS #5. Mac: not built. v2 (2026-12-06, Win + Mac): procedural cosmetics, generic class/id hiding, `$removeparam`, user `@@` exceptions beat list rules; tests/shields/shields_v2_e2e.ps1 |
| SHLD-002 | P0 | Default filter lists | In Progress | Win, Mac | tests/unit/shields_filter_lists_test.cc; tests/unit/shields_engine_test.cc | Win: EasyList, EasyPrivacy, uBO subset, Peter Lowe, EasyList Cookie bundled; Shields v3: lists added by https address in Settings > Shields (title, rule count, last update, errors; on/off, update, remove; ≤ 20 lists, ≤ 10 MB, ≤ 300,000 rules; redirects not followed; five well-known lists suggested by official address, nothing bundled), daily refresh with ETag / If-Modified-Since, last good copy kept; addresses sync via `shields.userLists` (tests/shields/shields_v3_e2e.ps1, ui/tests/shields-v3.test.mjs) |
| SHLD-003 | P0 | Automatic list updates, bundled snapshot | In Progress | Win, Mac | tests/unit/shields_list_update_test.cc; tests/unit/shields_filter_lists_test.cc | Win: 24 h updates with ETag/If-Modified-Since, last good copy kept, bundled snapshot. Mac: not built |
| SHLD-004 | P0 | Per-site Shields toggle | In Progress | Win, Mac | tests/unit/shields_site_policy_test.cc; tests/shields/shields_e2e.ps1 | Win: per-site toggle and counters in a sidebar Shields popover (not in the omnibox). Mac: not built |
| SHLD-005 | P0 | Blocking levels; Standard default | In Progress | Win, Mac | tests/unit/shields_site_policy_test.cc; tests/unit/shields_filter_lists_test.cc | Win: Off / Standard (default) / Aggressive, global and per site. Mac: not built |
| SHLD-011 | P0 | Custom allowlist and blocklist | In Progress | Win, Mac | tests/unit/shields_site_policy_test.cc; tests/shields/shields_e2e.ps1 | Win: allowlist/blocklist in settings with import/export; sync not built |
| SHLD-006 | P1 | Scriptlet injection | In Progress | Win, Mac | tests/unit/shields_v2_test.cc; app/services/shields/rust (cargo test); tests/shields/shields_v2_e2e.ps1; tests/shields/live_smoke.ps1 (manual, live sites) | Shields v2 (2026-12-06): `##+js` with Veyra's own library (63 scriptlets, no GPL code), run in the page's main world before any page script, every frame (CEF `extra_info` + `OnContextCreated`); trusted scriptlets only from uBO lists. Also procedural cosmetics, generic class/id hiding, `$removeparam`. Not implemented: edit-object-on-setter, json-edit-fetch-request, mpegdash-prune, multiup, prevent-navigation, proxy-apply-config, trusted-json-edit-fetch-request; `$csp`/`$header` parsed but not applied. YouTube: see `docs/KNOWN_GAPS.md` #5 |
| SHLD-007 | P1 | Custom rules editor, element picker | In Progress | Win, Mac | tests/shields/shields_v2_e2e.ps1; ui/tests/shields-rules.test.mjs | Shields v2: element picker from the page menu and the Shields panel (hover, Wider/Narrower, editable selector, Preview, Hide, Esc, keyboard, events kept from the page), Settings > Shields custom rules editor with per-line errors, hidden elements per site with Undo. Shields v3: after Hide a striped placeholder with a "Hidden · Undo" chip shows where the element was for ~4.5 s (keyboard, Esc, reduced motion, RTL); Undo shows it at once and removes the rule (tests/shields/shields_v3_e2e.ps1). Picker and placeholder not yet tried by a human |
| SHLD-008 | P0 | Shields latency and memory budget | In Progress | Win, Mac | tests/perf/shields_bench.cc; tests/unit/shields_engine_test.cc | Win: p99 16-26 µs, engine 9-10 MB, serialized cache, compile on a worker (ADR-0005). Mac: not measured. v2 content agent (Win, fixture with 6,100 elements): 14 mutation batches, max 1.0-1.4 ms, p50 0.5 ms; renderer scriptlet engine: 14.6 ms to compile, 1 ms to load |
| SHLD-009 | P1 | Measure request interception overhead | In Progress | Win, Mac | — | Resource request handler path chosen (ADR-0005); page-load interception overhead not measured |
| SHLD-010 | P1 | Shields exceptions and rules sync | In Progress | Win, Mac | app/features/sync/collections/core/settings_sync.cc (`shields.` prefix) | Custom rules (`shields.customRules`), picked elements (`shields.pickerRules`), added list addresses (`shields.userLists`), pop-up sites (`shields.popupAllow`) and the level prefs sync with the settings; the per-site lists in `shields.db` (allowlist, blocklist, site levels) do not sync yet. Not checked across two devices |

## 16.4 Safe Browsing (malware/phishing protection)

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| SAFE-001 | P1 | Local-list phishing / malware protection | In Progress | Win, Mac | tests/safebrowsing/safebrowsing_e2e.ps1; tests/safebrowsing/safebrowsing_e2e_mac.sh; unit (safebrowsing) | 2026-12-13 (0.3.7, ADR-0016): public phishing + malware lists (malware-filter project) downloaded and matched on the computer, no URL leaves it; Settings → Privacy and security → Dangerous sites (on by default). e2e 55/55 Win + Mac |
| SAFE-002 | P1 | Safe Browsing first-run choice | Won't Do | Win, Mac | — | 2026-12-13: replaced by local lists on by default (SAFE-001), a setting, no first-run question |
| SAFE-003 | P1 | Malware/phishing interstitials | In Progress | Win, Mac | tests/safebrowsing/safebrowsing_e2e.ps1; tests/safebrowsing/safebrowsing_e2e_mac.sh | 2026-12-13 (0.3.7): `veyra://dangerous/` full-page warning (go back / continue once); subframes blocked |
| SAFE-004 | P1 | Clipboard command warning (ClickFix) | In Progress | Win, Mac | tests/unit/clipguard_test.cc; tests/clipguard/clipguard_e2e.ps1; tests/clipguard/clipguard_e2e_mac.sh; ui/tests/clipguard.test.mjs | 2026-12-14 (ADR-0018): a page's copy is checked on the computer; hidden commands removed (red notice, Put it back), install commands warned (amber); Settings → Privacy and security → Clipboard commands. 0.3.8: e2e 50/50 Win + Mac (dev builds); unit 11 ClipGuard + 13 ClipShare; not yet seen by a person on a real fake-verification page |

## 17. Passwords, Passkeys & Autofill

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| PWD-001 | P1 | Password manager extensions work | Planned | Win, Mac | — |  |
| PWD-002 | P2 | Built-in password manager | In Progress | Win, Mac | tests/unit/passwords_{origin,psl,form,vault,reauth}_test.cc; tests/passwords/passwords_e2e.ps1 (--veyra-passwords-test, 73 checks + screenshots); ui/tests/passwords.test.mjs | Win (2026-11-26): `app/features/passwords/`, `docs/bridge/passwords.md`. Renderer watch captures submitted logins (submit, click, Enter / Space, password field gone after XHR; trusted events only), also in open shadow roots (web components; fill only into the focused frame) and script sign-ins with a `<div>` as button (a click once a login field was focused; cancel / show / forgot / sign-up-link controls ignored); address-bar and back / forward navigations drop a pending capture; save / update / never prompt in the notice bar after a successful sign-in (not when the next page is the login form again, also looked for in shadow roots after a shadow-root sign-in); fill only after a pick in the sidebar's key-button chooser, origin re-checked in the browser (exact, same-site by the pinned Public Suffix List with ICANN and private sections, never https into http, never cross-site frames); generator on new-password fields (e2e: fill and save); Chromium's own manager switched off. Account chooser and Settings › Passwords looked at in light and dark (e2e screenshots). Mac (2026-11-26, round 12): builds; `tests/passwords/passwords_e2e_mac.sh` PASS (17 checks, no plaintext in passwords.db, vault key in the test keystore, Chromium "Login Data" empty); Settings -> Passwords and the sidebar key button render. Identifier-first sign-ins (2026-11-26, Google / Microsoft / Apple / Amazon style: email page, then password page; fixes a Google login saved without its username): the email typed on the first step is kept per tab and site (5 min) and attached to the password captured next (save prompt "Save password for you@gmail.com on accounts.google.com?"), hidden / read-only `autocomplete=username` copies are read, password inputs the user cannot see (aria-hidden, opacity 0) no longer make the email page a password form; the chooser on the email field fills the email only and the password step that follows (same origin, 3 min) gets the picked login (chooser preselected on a same-site page of another origin); a login saved without a username is offered its username ("Update ... with username ...?", delete + new entry, history kept); e2e: SPA and navigation variants, hidden username or none, another site's identifier never attached, cross-site frame refused after a pick (Win and Mac) |
| PWD-003 | P2 | Keystore vault, OS re-auth | In Progress | Win, Mac | tests/unit/passwords_vault_test.cc; tests/unit/passwords_reauth_test.cc (which prompt); passwords_e2e.ps1 (no plaintext in passwords.db, keystore item, copied password cleared); tests/privacy/selftest_offline.ps1 -Tests profile (vault key removed with the profile) | Win: per-profile vault key in the OS keystore, fields sealed with XChaCha20-Poly1305 (AAD = id, field, origin, username), key check ("locked" for a copied profile); reveal / copy / edit / export behind Windows Hello (PIN, fingerprint, face; UserConsentVerifier) when available for the user, else the Windows credential prompt verified with LogonUser (60 s grace; skipped under the test switch: **neither prompt has been shown to a human yet**); copied passwords kept out of clipboard history and cleared after 30 s (the clear logic is e2e-tested with an in-process clipboard stand-in and a short delay; the OS clipboard calls themselves are not run by automation, so the desktop's clipboard is never touched); deleting a profile removes its vault key (profile self-test). Mac (2026-11-26, round 12): built; vault key checked with the test file keystore only; the LocalAuthentication prompt not tried (test runs refuse re-auth without a prompt) |
| PWD-004 | P2 | Separate password sync keys | In Progress | Win, Mac | tests/unit/passwords_vault_test.cc (store semantics); tests/unit/sync_protocol_crypto_test.cc; tests/sync/sync_e2e.ps1 | Password manager side: `PasswordSyncSource` implemented and registered per profile (GetAll with tombstones, ApplyFromSync without echo, local-change observer, opaque sync_meta, 32-hex entry IDs). Sync adapter and key hierarchy: app/features/sync. Sync side: passwords_<sync id> collections use keys from the vault key (wrapped by an ARK-derived key in the key bundle, delivered by pairing); the password manager owns the vault. Mac (2026-11-26, round 12): a saved password syncs Mac <-> Windows in both directions (vault key through the account). 2026-11-26: the vault key rotates with the ARK (key rotation); first-sync dedupe of the same origin + username saved on two devices before sync (newest password wins, the other goes to history) |
| PWD-005 | P2 | CSV password import/export | In Progress | Win, Mac | tests/unit/passwords_csv_test.cc; passwords_e2e.ps1 (export and import through the bridge commands) | Win: import through the OS file dialog (Chrome/Edge, Firefox, Bitwarden, 1Password, Safari, generic headers; a known login with another password is updated, the old one kept in its history); export (Chrome format) after re-auth and a warning, written by the browser to the chosen file; "Import from another browser" guide in Settings › Passwords (how to export the CSV from Chrome, Edge or Firefox; Veyra never reads other browsers' stores). The e2e runs both commands with the file dialog replaced by a test path (VEYRA_TEST_HOOKS); the OS dialogs themselves not tried by hand yet |
| PWD-006 | P2 | Password health checks | In Progress | Win, Mac | tests/unit/passwords_generator_test.cc | Weak (length, common passwords, estimated strength) and reused passwords in Settings → Passwords; no breach check (HIBP opt-in) yet |
| PWD-007 | P1 | WebAuthn / passkeys | Planned | Win, Mac | — | macOS platform passkeys Experimental; see KNOWN_GAPS |
| PWD-008 | P2 | Address autofill | Planned | Win, Mac | — |  |
| PWD-009 | P3 | Payment card autofill | Planned | Win, Mac | — |  |
| PWD-010 | P1 | External TOTP/passkeys unaffected | Planned | Win, Mac | — |  |

## 18.3 Sync Requirements

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| SYNC-001 | P0 | Optional per-profile, per-type sync | In Progress | Win, Mac | tests/unit/sync_engine_test.cc; tests/sync/sync_e2e.ps1 | Win: one account per install; per profile "Sync this profile" (links it to an account profile) and per-type switches (bookmarks, history, open tabs, settings, passwords) in Settings -> Sync; per-profile wire collections <type>_<sync id>. Mac (2026-11-26, round 12): builds; per-profile sync with a second profile passes Mac <-> Windows (`tests/sync/sync_data_cdp.mjs`, both directions) |
| SYNC-002 | P0 | Local-first outbox, async upload | In Progress | Win, Mac | tests/unit/sync_engine_test.cc (OutboxSurvivesRestart) | Win: every change handed over by an adapter goes into the outbox in sync.db at once (op ID + envelope + plain record), uploads after a 300 ms debounce, survives restarts and offline periods. Mac (2026-11-26, round 12): unit tests pass on macOS; Mac <-> Windows data phase PASS. 2026-11-26: an adapter whose store is unavailable says so (ApplyRemoteResult): last_seq and server versions do not advance and the download is retried after a backoff |
| SYNC-003 | P0 | Push notifications, polling fallback | In Progress | Win, Mac | tests/unit/sync_engine_test.cc; tests/sync/sync_e2e.ps1 | Win: SSE /v1/events over CefURLRequest (hello/change/keys/devices/pairing/revoked), reconnect with backoff + jitter, 75 s watchdog, polling GET /v1/collections every 60 s (to 5 min) while the stream is down. Mac (2026-11-26, round 12): Mac <-> Windows edits arrive (data phase PASS); push vs. polling not told apart |
| SYNC-004 | P0 | Sync latency targets | In Progress | Win, Mac | — | Win: 300 ms debounce, upload right after; event-driven download. Not measured |
| SYNC-005 | P0 | Initial sync within 60 s | In Progress | Win, Mac | tests/sync/sync_e2e.ps1 (data phase) | Win: first sync = full read (1000 per page) + merge + upload; not measured at scale |
| SYNC-006 | P0 | Incremental sync by sequence number | In Progress | Win, Mac | tests/unit/sync_engine_test.cc | Win: changes?since=last_seq paging, next_since; 410 -> full resync; full reads send the purge horizon (server 0.2.1). Mac (2026-11-26, round 12): unit tests pass on macOS (a test-only dangling pointer fixed) |
| SYNC-007 | P0 | Idempotent uploads | In Progress | Win, Mac | tests/unit/sync_engine_test.cc | Win: 16-byte op ID stored with the envelope before the first attempt; replaced on merge |
| SYNC-008 | P0 | Hybrid Logical Clock timestamps | In Progress | Win, Mac | tests/unit/sync_plain_record_test.cc; tests/unit/sync_collections_test.cc; tests/unit/sync_protocol_crypto_test.cc (SyncHlc) | Engine clock (app/features/sync/core/hlc.h, persisted in sync.db) is the adapters' SyncClock; observes every downloaded HLC; per-field LWW ordered by (hlc, device ID) |
| SYNC-009 | P0 | Sync status UI | In Progress | Win, Mac | tests/sync/sync_e2e.ps1 | Win: Settings -> Sync: account card, "Synced 2 min ago" / offline / errors / key mismatch / removed device, pending changes, Sync now, rollback warning |
| SYNC-010 | P0 | veyra://sync-internals diagnostics | In Progress | Win, Mac | tests/sync/sync_rotation_e2e.ps1; tests/unit/sync_engine_test.cc (InternalsAndResetCollection); ui/tests/sync.test.mjs | Win (2026-11-26, sync gaps): veyra://sync-internals (own page, opened by "Show sync details"): account and server, key epoch, event stream, metered network, devices, per collection last_seq / max_seen_seq / records / outbox / stuck / last error / deferred, the log with a Conflicts filter, Sync now, Reset this collection, Export diagnostics (redacted JSON: no server URL, username or device names, IDs shortened). E2E: page renders, export redacted. Mac: not run |
| SYNC-011 | P1 | Tabs from other devices | In Progress | Win, Mac | tests/unit/sync_collections_test.cc, tests/unit/sync_send_tab_test.cc (debounce), tests/unit/synctabs_sidebar_test.cc, ui/tests/synctabs.test.mjs, tests/sync/sync_tabs_e2e.ps1 | Win, in the sidebar (2026-11-26): this device's normal-window http(s) tabs, pinned state, custom names and groups go up 3 s after a change (at most 15 s; a pending change goes into the outbox when sync stops); "Tabs from other devices" sheet over the sidebar (main menu, command palette, command `synctabs.show`): devices with platform icon and "3 min ago", windows, groups, tabs, search, click / Ctrl or middle click (background) / Shift (new window), Open all per device and group, devices inactive for 30 days folded, removed devices hidden, signed-out / not synced / "Open tabs" off states pointing to Settings → Sync (`docs/bridge/synctabs.md`). Checked end to end between two installs. Sidebar section (2026-11-26, Win: checked end to end by sync_tabs_e2e.ps1 on a throwaway server; not yet checked by a person or on the Mac): other devices' tabs under this window's tabs, "On other devices", foldable per device (remembered per device, `synctabs.setSidebar`), at most 8 tabs each until "Show N more", groups as colored labels, same click / Ctrl / Shift behavior, device menu (Open all, the sheet, Hide from sidebar), switch "Show other devices' open tabs in the sidebar" in Settings → Sync (pref `synctabs.sidebar`, default on, device-local), hidden in private windows and the collapsed rail. Not built: new tab page widget and history page section; favicons only for sites open locally. 2026-11-29: old copies of a device (same name + platform, unused since a newer copy was added and idle for over a day, e.g. a Mac that lost its keys and signed in again) are left out of the section, the sheet and send-tab targets, and labelled "old copy" in Settings → Sync → Devices (tests/unit/sync_engine_test.cc SyncEngineKeystore.OldCopiesOfTheSameDevice) |
| SYNC-012 | P1 | Send tab to device | In Progress | Win, Mac | tests/unit/sync_send_tab_test.cc, tests/unit/sync_engine_test.cc, tests/unit/page_basics_test.cc, ui/tests/synctabs.test.mjs, tests/sync/sync_tabs_e2e.ps1 | Win: account-wide `send_tab` collection (second account-wide adapter in the engine, `Engine::AddAccountAdapter`); sent from the tab menu ("Send to device…"), the page and link context menus ("Send page / link to device ›") and the command palette ("Send tab to <device>"); only http(s), never from private windows; the target shows a card in its active window's sidebar ("Tab from <device>", Open / Dismiss, queue, Open all), opening or dismissing deletes the message on the server, 30-day TTL, shown at the next start if it came while closed; delivered to the profile linked to the sender's profile, else Default. Checked end to end between two installs (2026-11-26) |
| SYNC-013 | P1 | Batched, compressed, padded payloads | In Progress | Win, Mac | tests/unit/sync_protocol_crypto_test.cc (UploadsCompressLargeBodiesOnly); tests/unit/sync_engine_test.cc (LargeBodiesAreCompressedAndReadBack) | Win: envelopes padded to buckets (ISO 7816-4), batches ≤ 500 ops / 4 MiB; uploads zstd-compressed (level 3, pinned zstd 1.5.7 compressor and decompressor) when the body is ≥ 512 bytes and the result is smaller (2026-11-26); zstd bodies of other clients decompressed (32 MiB bound). Mac: the compressor is not built on a Mac yet |
| SYNC-014 | P1 | Respect metered / Low Data Mode | In Progress | Win, Mac | tests/unit/sync_engine_test.cc (MeteredNetwork*) | Win (2026-11-26): the connectivity hint's cost (fixed or variable, roaming, over the data limit) marks the network metered; then history waits, as do first uploads over 1 MiB; tabs, bookmarks, settings, passwords and history deletes keep syncing. Setting "Sync on metered connections": Everything / Everything except history (default) / Nothing. macOS: NWPathMonitor isExpensive/isConstrained, written, not compiled. Not checked on a real metered network |
| SYNC-015 | P1 | Separate synced history retention | Planned | Win, Mac | — |  |
| SYNC-018 | P1 | Mirrored tab groups | In Progress | Win, Mac | tests/unit/sync_shared_groups_test.cc (incl. random interleavings on 3 devices), tests/unit/session_tabs_test.cc, ui/tests/sharedgroups.test.mjs, tests/sync/sharedgroups_e2e.ps1 | 2026-12-06: per-profile `sharedgroups_<sync id>` collection (`PlainRecord.shared_group = 18`, SYNC_PROTOCOL 13.1); group menu "Mirror on all devices" / "Stop mirroring…" (keep or close on other devices), tab menu "Add to new mirrored group", a mirror mark on the group header; remote tabs open as sleeping placeholders, the active tab is never navigated or closed remotely; mirror IDs persist in the session (schema 6); Settings → Sync "Mirrored tab groups". Limits: 10 groups, 100 tabs per group (docs/KNOWN_GAPS.md) |
| SYNC-019 | P1 | Universal clipboard | In Progress | Win, Mac | tests/unit/clipshare_test.cc, tests/unit/sync_engine_test.cc, tests/sync/clipboard_e2e.ps1, tests/sync/clipboard_cross_e2e.ps1 | 2026-12-07: per-profile `clipboard_<sync id>` collection (`PlainRecord.clipboard = 20`, SYNC_PROTOCOL 13.1), one live item per device with a 1-hour TTL, images re-encoded (≤ 2 MiB, chunked records); Settings → Sync "Universal clipboard" + "Also share copies from other apps"; never from password fields / the password manager / private windows; first-time hint "Copied on your Mac". Mac: which copies are Veyra's is a heuristic (docs/KNOWN_GAPS.md). Real PC <-> Mac run on both system clipboards: text median 389 ms PC to Mac, 554 ms Mac to PC |
| SYNC-050 | P1 | Pinned tabs on every device | In Progress | Win, Mac | tests/unit/sync_pinned_tabs_test.cc, tests/unit/sync_shared_groups_test.cc, tests/sync/syncpin_e2e.ps1, tests/sync/sync_pair_e2e_mac.sh | 2026-12-08: per-profile `pinnedtabs_<sync id>` collection (the mirrored-groups model with `MirrorModelOptions::pinned`, `PlainRecord.shared_group = 18`, SYNC_PROTOCOL 13.1, docs/bridge/pinnedtabs.md): pin / unpin / close / reorder / navigate follow, remote tabs open asleep without focus, first sync merges by URL, session restore keeps the id; Settings → Sync "Pinned tabs"; only http(s) pages (veyra:// incl. workspace pages and file:// stay local). Order across several windows approximate (KNOWN_GAPS). Win: two-browser e2e on the live test server (pin ~0.5 s) |

## 18.4 End-to-End Encryption

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| SYNC-020 | P0 | XChaCha20-Poly1305 client encryption | In Progress | Win, Mac | tests/unit/sync_protocol_crypto_test.cc | Win: XChaCha20-Poly1305 record envelopes and key wraps (libsodium 1.0.22, cmake/FetchSodium.cmake); byte-identical to the Go reference vectors |
| SYNC-021 | P0 | Account Root Key hierarchy | In Progress | Win, Mac | tests/unit/sync_protocol_crypto_test.cc | Win: HKDF-SHA256 collection keys per wire name and epoch from the ARK (vault key for passwords_*); ARK, vault key and device keys only in the OS keystore (DPAPI files / Keychain) |
| SYNC-022 | P0 | ARK protection and recovery passphrase | In Progress | Win, Mac | server/veyra-sync `go test ./...`; tests/unit/sync_protocol_crypto_test.cc; tests/unit/sync_engine_test.cc; tests/sync/sync_e2e.ps1 | Server + Win client: ARK wrapped by the recovery key and the account password (Argon2id 256 MiB off the UI thread, client refuses unsafe limits), recovery by username or account ID, password reset with the recovery key, change password. Mac (2026-11-26, round 12): register, change password and recovery-key reset pass between Mac and Windows (`tests/sync/sync_cdp.mjs`) |
| SYNC-023 | P0 | AAD binds ciphertext to record | In Progress | Win, Mac | tests/unit/sync_protocol_crypto_test.cc | Win: AAD = label, format, epoch, collection, record ID, version; epoch and deleted flag checked after decryption (integrity errors logged, record ignored) |
| SYNC-024 | P0 | Keyed-hash record IDs | In Progress | Win, Mac | tests/unit/sync_protocol_crypto_test.cc | Win: record_id = b64u(BLAKE2b-128(collection ID key, natural ID)) |
| SYNC-025 | P0 | Device enrollment by pairing | In Progress | Win, Mac | server/veyra-sync `go test ./...`; tests/unit/sync_protocol_crypto_test.cc; tests/sync/sync_e2e.ps1 | Server + Win client: sign-in with username + password, pairing both sides (code, commit-then-reveal, 6-digit comparison, sealed ARK + vault key), recovery key. Mac (2026-11-26, round 12): pairing Windows -> Mac with the same 6 digits on both PASS (`tests/sync/sync_cdp.mjs`) |
| SYNC-026 | P0 | Ed25519 device auth, short-lived tokens | In Progress | Win, Mac | server/veyra-sync `go test ./...`; tests/unit/sync_engine_test.cc | Server + Win client: Ed25519 challenge -> 1-hour bearer token kept in memory, refreshed a minute before expiry and after 401 token_expired. Mac (2026-11-26, round 12): sign-in and device certificates verified Mac <-> Windows |
| SYNC-027 | P0 | Device revocation and key rotation | In Progress | Win, Mac | tests/unit/sync_engine_test.cc (SyncRotation.*); tests/sync/sync_e2e.ps1; tests/sync/sync_rotation_e2e.ps1 | Win: devices list (certificates verified, unverified ones flagged), remove device, sign out, removed device detected and signed out. Key rotation (2026-11-26): "Also lock the removed device out of future data" when removing a device, and "Rotate encryption keys": new ARK and vault key, epoch + 1, new recovery kit, login slot re-wrapped (password asked), sealed to every other verified device, collections reset and uploaded again; other devices follow on the keys event and re-certify themselves; an interrupted rotation finishes on its own or is offered again (SYNC_PROTOCOL 3.6). E2E with three devices against a throwaway 0.2.1 server: PASS. Mac (round 12): device list, sign out, removed device PASS; rotation not run on a Mac |
| SYNC-028 | P1 | Rollback/withholding detection | In Progress | Win, Mac | tests/unit/sync_engine_test.cc | Win: max seen seq per collection and version per record; a lower head or version shows "server presented older data" and is logged |
| SYNC-029 | P0 | Recovery kit at setup | In Progress | Win, Mac | tests/sync/sync_e2e.ps1 | Win: recovery kit (server, server ID, account ID, username, key, date, warning) shown after registration, copy / save as text file, must be confirmed (kept in the keystore until then, shown again after a restart). Mac (2026-11-26, round 12): kit shown and confirmed on the Mac (data phase, Mac registering) and on Windows |
| SYNC-030 | P1 | Isolated crypto module with vectors | In Progress | Win, Mac | tests/unit/crypto_test.cc; tests/unit/sync_protocol_crypto_test.cc | Win: app/services/crypto (libsodium, OS keystore) + app/features/sync/core/protocol_crypto, checked against every Go reference vector (incl. round-11 account vectors); keystore round trip on Windows. Mac (2026-11-26, round 12): vectors pass on macOS; Keychain keystore built, its round-trip test opt-in (`VEYRA_TEST_KEYCHAIN=1`) and not run on the owner's Mac. 2026-11-29: keystore reads tell "missing" from "refused" (`KeystoreRead`, KNOWN_GAPS #16): sync keeps its enrollment and offers Try again, the passwords vault never makes a new key over a refused one, the Vault never wipes; lost keys remove the old enrollment after the next sign-in (unit tests + tests/sync/sync_keystore_e2e.ps1 28/28 on Windows against the live server; Mac: builds and unit tests pass, the real Keychain refusal not reproduced by a person) |

## 18.5 Offline Operation, Conflicts & Recovery

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| SYNC-040 | P0 | Full offline operation with outbox | In Progress | Win, Mac | tests/unit/sync_engine_test.cc | Win: local edits never wait for the network; the outbox is kept and sent after reconnecting (status "offline") |
| SYNC-041 | P0 | Automatic deterministic conflict resolution | In Progress | Win, Mac | tests/unit/sync_plain_record_test.cc; tests/unit/sync_collections_test.cc | Merge rules of SYNC_PROTOCOL 13/13.1 for every collection, checked commutative/associative/idempotent; convergence checked by the simulation (SYNC-049). End to end with the real engine: not yet |
| SYNC-042 | P0 | Bookmark conflict rules | In Progress | Win, Mac | tests/unit/sync_collections_test.cc | Per-field LWW, final deletes (edited copy in Recently deleted), cycles/orphans to Recovered items, fractional positions (only moved nodes change), first-sync dedupe by URL + parent path; fixed root GUIDs |
| SYNC-043 | P0 | History merge and tombstone rules | In Progress | Win, Mac | tests/unit/sync_collections_test.cc; tests/unit/sync_store_hooks_test.cc | Visit union by ID, 200 visits / 90 days, title LWW; user deletes become history_deletes rules applied to existing and later visits (history.db records them while tracking is on); delete rules carry rule_id (records.proto field 7, 2026-11-26) as their natural ID, older rules without it are still read by content |
| SYNC-044 | P0 | Conflict log | In Progress | Win, Mac | tests/unit/sync_engine_test.cc | Win: conflicts, integrity errors, rollbacks and failures logged in sync.db (last 300), shown in "Show sync details" |
| SYNC-045 | P1 | Bookmark snapshot restore | Planned | Win, Mac | — |  |
| SYNC-046 | P1 | Reset sync | In Progress | Win, Mac | tests/unit/sync_engine_test.cc (InternalsAndResetCollection) | Win (2026-11-26): "Reset this collection" in veyra://sync-internals (DELETE on the server, this device uploads its copy, devices behind the purge horizon get 410 and merge theirs back); a key rotation resets every collection. A device whose cursor equals the head at the reset gets no 410 (KNOWN_GAPS). A whole-account "Reset sync" in Settings is not built |
| SYNC-047 | P0 | Schema evolution and version negotiation | In Progress | Win, Mac | tests/unit/sync_plain_record_test.cc | PlainRecord codec keeps unknown fields at every level through decode, merge and encode; schema = max. Version negotiation: engine/server |
| SYNC-048 | P0 | Tombstone retention 90 days | In Progress | Win, Mac | tests/unit/sync_collections_test.cc | Tombstones kept 120 days by the adapters (bookmarks, history pages; passwords via the password manager's 90 days; delete rules 180 days with TTL) |
| SYNC-049 | P0 | Deterministic sync simulation tests | In Progress | Win, Mac | tests/unit/sync_collections_test.cc | In-memory v1 server (CAS, seq, tombstones, paging) + N devices with real stores, random offline periods, split download/upload, clock skew: 30 seeds x 3 devices x 300 steps and 8 x 5 x 400 converge (about 6 s). 2026-11-26: compaction with 410 full resyncs, a device away longer than the tombstone retention, store-unavailable retries, password first-sync dedupe collisions, seeded bookmark GUIDs (same seed = byte-identical run). The real engine is not in the loop yet (its own fake-server tests: sync_engine_test.cc) |

## 19.1 Deployment

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| SRV-001 | P0 | Docker image + compose | Implemented | Server | server/veyra-sync `go test ./...` | Server: veyra-sync 0.2.1 on the mini PC (2026-11-26), distroless non-root image linux/amd64+arm64, compose in /opt/veyra-sync |
| SRV-002 | P0 | Persistent named volume, restart-safe | Implemented | Server | server/veyra-sync `go test ./...` | Server: bind mount /mnt/data/veyra-sync (big disk), restart unless-stopped; data kept across redeploys and the schema 1→2 migration |
| SRV-003 | P0 | Encrypted transport over Tailscale | In Progress | Server | manual | Server: tailnet only (bound to the Tailscale address, WireGuard) + E2EE; plain HTTP until tailnet HTTPS certificates are enabled (ADR-0003 D1) |
| SRV-004 | P1 | Optional sync server pinning | Planned | Win, Mac | — |  |
| SRV-005 | P0 | Server idle resource budget | Implemented | Server | manual | Server: ~10 MB idle, 21 MB under a 110,000-record load test (README) |
| SRV-006 | P0 | Health endpoint, privacy-safe logs | Implemented | Server | server/veyra-sync `go test ./...` | Server: GET /healthz + Docker health check; logs route, status, ms, bytes only (no addresses, IDs, usernames, tokens) |
| SRV-007 | P0 | Admin CLI inside container | Implemented | Server | manual | Server: admin setup-token, accounts (usernames), devices, revoke, delete-account <username or id>, stats, compact, vacuum, backup, verify |

## 19.2 Server Behavior

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| SRV-010 | P0 | Zero-knowledge ciphertext storage | Implemented | Server | server/veyra-sync `go test ./...` | Server: ciphertext + metadata only (SYNC_PROTOCOL §14; usernames visible since round 11); TestPairingAndEncryptedRecords scans the DB for plaintext |
| SRV-011 | P0 | Versioned /v1 sync API | Implemented | Server | server/veyra-sync `go test ./...` | Server: /v1 protobuf (+ protojson) API, Veyra-Sync-Protocol: 1; round 11 adds register, sign-in, password change, account deletion |
| SRV-012 | P0 | Optimistic concurrency, client-side merge | Implemented | Server | server/veyra-sync `go test ./...` | Server: per-record CAS + per-collection sequence numbers; clients merge (HLC) |
| SRV-013 | P0 | Rate limits, validation, auth lockout | Implemented | Server | server/veyra-sync `go test ./...` | Server: body/batch/record limits, rate limits, auth lockout; sign-in 10 failures/15 min per username, 30 per address; 10 registrations/hour per address |
| SRV-014 | P0 | Nightly backups with tested restore | Implemented | Server | server/veyra-sync `go test ./...` | Server: daily 03:30 UTC VACUUM INTO + integrity check, keep 30, admin backup; restore drill 2026-11-26; on one disk (D6) |
| SRV-015 | P0 | Automatic versioned DB migrations | Implemented | Server | server/veyra-sync `go test ./...` | Server: user_version migrations, refuses newer schemas; migration 2 (usernames, login slot) applied to the live DB 2026-11-26 after a backup |
| SRV-016 | P1 | Compaction of versions and tombstones | Implemented | Server | server/veyra-sync `go test ./...` | Server: compaction every 6 h + admin compact (tombstones 120 d, op IDs 30 d) |
| SRV-017 | P2 | Optional crash/update/filter hosting | Planned | Server | — |  |
| SRV-018 | P0 | Go + SQLite server stack | Implemented | Server | server/veyra-sync `go test ./...` | Decided (ADR-003); Go 1.27 + modernc SQLite, deployed |

## 20.1 Providers & Models

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| AI-001 | P1 | First-class AI providers incl. local | Planned | Win, Mac | — |  |
| AI-002 | P1 | Per-provider settings and toggles | Planned | Win, Mac | — |  |
| AI-009 | P1 | Provider Test button | Planned | Win, Mac | — |  |
| AI-003 | P1 | Fetched model lists, no hardcoded IDs | Planned | Win, Mac | — |  |
| AI-004 | P1 | Per-task model selection | Planned | Win, Mac | — |  |
| AI-005 | P1 | Provider fallback order | Planned | Win, Mac | — |  |
| AI-006 | P1 | API keys only in OS keystore | Planned | Win, Mac | — |  |
| AI-007 | P1 | Usage, cost tracking and budget | Planned | Win, Mac | — |  |
| AI-008 | P1 | Streaming, sanitized Markdown responses | Planned | Win, Mac | — |  |

## 20.2 AI Panel & Context

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| AI-010 | P1 | AI chat in right-side panel | Planned | Win, Mac | — |  |
| AI-011 | P1 | Page and open-tab context | Planned | Win, Mac | — |  |
| AI-012 | P1 | Context chips before sending | Planned | Win, Mac | — |  |
| AI-013 | P1 | Isolated-world content extraction | Planned | Win, Mac | — |  |
| AI-014 | P1 | Sleeping tabs: cached text | Planned | Win, Mac | — |  |
| AI-015 | P1 | Long-context chunking and condensing | Planned | Win, Mac | — |  |
| AI-016 | P1 | Answers cite source tabs | Planned | Win, Mac | — |  |
| AI-017 | P1 | Encrypted local chat history | Planned | Win, Mac | — |  |
| AI-018 | P1 | Editable assistant context (system prompt) | Planned | Win, Mac | — |  |
| AI-019 | P1 | Per-model assistant context override | Planned | Win, Mac | — |  |

## 20.3 AI Features

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| AI-020 | P1 | Summarize page | Planned | Win, Mac | — |  |
| AI-021 | P1 | Summarize / compare tabs | Planned | Win, Mac | — |  |
| AI-022 | P1 | Ask about this page | Planned | Win, Mac | — |  |
| AI-023 | P1 | AI selection actions | Planned | Win, Mac | — |  |
| AI-024 | P1 | Search help | Planned | Win, Mac | — |  |
| AI-025 | P1 | Fast AI translation | Planned | Win, Mac | — |  |
| AI-026 | P2 | Analysis tools (tables, code, PDFs) | Planned | Win, Mac | — |  |
| AI-027 | P2 | Prompt library | Planned | Win, Mac | — |  |
| AI-028 | P2 | Explicit writing assist in fields | Planned | Win, Mac | — |  |
| AI-029 | P3 | AI grouping and history Q&A | Planned | Win, Mac | — |  |

## 20.4 AI Safety, Privacy & Prompt-Injection Defense

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| AI-040 | P1 | No implicit data sending | Planned | Win, Mac | — |  |
| AI-041 | P1 | Private tabs excluded from AI | Planned | Win, Mac | — |  |
| AI-042 | P1 | Sensitive-site exclusion list | Planned | Win, Mac | — |  |
| AI-043 | P1 | Never extract form/password/payment fields | Planned | Win, Mac | — |  |
| AI-044 | P1 | Page content untrusted; no actions | Planned | Win, Mac | — |  |
| AI-045 | P1 | Sanitized output, real link destinations | Planned | Win, Mac | — |  |
| AI-046 | P1 | Provider indicator and local-only mode | Planned | Win, Mac | — |  |
| AI-047 | P1 | AI requests via Chromium network | Planned | Win, Mac | — |  |
| AI-048 | P1 | Arabic default answers, correct bidi | Planned | Win, Mac | — |  |

## 21. Translation

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| TRN-001 | P1 | Local language detection and offer | In Progress | Win, Mac | `tests/unit/translate_core_test.cc`; `tests/translate/translate_e2e.ps1`, `translate_e2e_mac.sh` | Win, Mac: on-device detection (script + common words, the page lang as a hint; `core/languages.cc`); a quiet sidebar button offers to translate a page in another language; always / never per language, never per site |
| TRN-002 | P1 | Selectable translation engines with fallback | In Progress | Win, Mac | `tests/unit/translate_core_test.cc`; `tests/translate/translate_e2e.ps1`, `translate_e2e_mac.sh` (AI against loopback mocks) | Win, Mac: on-device Bergamot (Mozilla, Firefox Translations models; default, private, offline) and an optional AI provider (Anthropic or OpenAI-compatible; off by default, key in the OS keystore); order local -> AI, the next one is tried on failure. AI checked only against mocks, not a real provider |
| TRN-003 | P1 | Translation configurations; Arabic target | In Progress | Win, Mac | `ui/tests/translate.test.mjs`; `tests/translate/translate_e2e.ps1`, `translate_e2e_mac.sh` | Win, Mac: Settings -> Translation (selection: auto / modifier / button / off, delay, languages, both ways, Listen; pages: target (Arabic by default), offer, always / never; language files; AI provider). Device-local prefs, not synced |
| TRN-004 | P1 | Viewport-first fast translation | In Progress | Win, Mac | `tests/translate/translate_e2e.ps1`, `translate_e2e_mac.sh` | Win, Mac: on-screen segments first (IntersectionObserver), the rest as it scrolls into view; the engine runs off the UI thread (Web Workers in a hidden engine browser) |
| TRN-005 | P1 | DOM-preserving translation, show original | In Progress | Win, Mac | `tests/unit/translate_core_test.cc`; `tests/translate/translate_e2e.ps1`, `translate_e2e_mac.sh` | Win, Mac: inline elements travel through the engine as tags and keep their nodes (links, bold, listeners); code, `translate=no` and editable content skipped; Show original puts the original nodes back (checked: identical innerHTML) |
| TRN-006 | P1 | Quick translate selection | In Progress | Win, Mac | `tests/unit/translate_core_test.cc`; `tests/translate/translate_e2e.ps1`, `translate_e2e_mac.sh` | Win, Mac: card next to the selection (closed shadow root, top layer, takes no focus): the word's meaning in its sentence (word alignment), the whole sentence, Copy, Listen, Translate page; context menu and Ctrl/Cmd+Shift+U. 0.2.9 (`tests/unit/translate_headword_test.cc`): the headline is the word alone in dictionary form (`core/headword.cc`: Arabic without و/ف/ب/ل/ك/ال or pronoun suffixes, masculine singular, an imperative as the present; English without articles or object pronouns; the sentence only picks the sense), the AI engine also returns `dictionary` + `pos` (shown as a label); the card follows the theme, palette and finish (`cfg.look`) |
| TRN-007 | P1 | Per-session translation cache | In Progress | Win, Mac | `tests/unit/translate_core_test.cc`; `tests/translate/translate_e2e.ps1`, `translate_e2e_mac.sh` | Win, Mac: memory-only LRU per (engine, languages, segment), not for private windows; a page translated again comes from it in about 30 ms |
| TRN-008 | P2 | Translate input text | Planned | Win, Mac | — |  |
| TRN-009 | P2 | Local model download management | In Progress | Win, Mac | `tests/unit/translate_core_test.cc`; `tests/translate/translate_e2e.ps1`, `translate_e2e_mac.sh` | Win, Mac: language files from the update feed (`<feed>/translation/`), pinned by size and SHA-256, downloaded on demand with progress, stored once per install, deletable in Settings; published with `tools/release/publish_translation_models.ps1` |
| TRN-010 | P1 | Private windows use local engine | In Progress | Win, Mac | `tests/unit/translate_core_test.cc` | Win, Mac: in code (no AI provider and no cache for private windows); not yet checked end to end |
| TRN-011 | P1 | RTL rendering after translation | In Progress | Win, Mac | `tests/translate/translate_e2e.ps1`, `translate_e2e_mac.sh` | Win, Mac: translated blocks get the target language's lang and dir (Arabic right to left), restored by Show original |

## 22.1 Design Language

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| UI-001 | P0 | Minimal chrome height | Planned | Win, Mac | — |  |
| UI-002 | P0 | Design token system | In Progress | Win, Mac | ui/tests/controls.test.mjs | WebUI tokens in ui/src/styles/tokens.css (colour roles via light-dark(), type, spacing) + motion tokens; one set of form controls for the sidebar and every page (ui/src/lib/controls: Select, Switch, Checkbox, Radio, Slider, Segmented); native surfaces not tokenized |
| UI-003 | P0 | System UI fonts, shared type scale | Planned | Win, Mac | — |  |
| UI-004 | P0 | Single consistent icon set | In Progress | Win, Mac | — | Placeholder stroke icon set (ui/src/lib/icons.ts); icon-set ADR (Lucide/Phosphor) not done |
| UI-005 | P0 | Clear visual hierarchy and states | Planned | Win, Mac | — |  |
| UI-006 | P0 | Consistent Windows/macOS experience | Planned | Win, Mac | — |  |
| UI-007 | P1 | Mica/Acrylic/vibrancy with fallback | In Progress | Win, Mac | — | Win: the Frosted and Glossy finishes (THM-013) simulate it: blurred translucent overlays (backdrop-filter), colour painted under frosted glass, acrylic noise. DWM Mica/Acrylic (DWMWA_SYSTEMBACKDROP_TYPE) is not used: the CEF Views window and its browser views paint opaque (no translucent top-level Views window in CEF), so a system backdrop would never show. Mac: not compiled |
| UI-008 | P1 | Density options; Compact default | Planned | Win, Mac | — |  |
| UI-009 | P0 | Designed empty/loading/error states | In Progress | Win, Mac | ui/tests/statepanel.test.mjs; manual CDP screenshots of a dev build (history, downloads, bookmarks, settings, site settings) | Win: one StatePanel (ui/src/components/feedback/StatePanel.svelte: glyph, title, one line, one action; compact row form) on history, downloads, bookmarks manager, settings (lazy sections, startup/new tab/downloads/profiles/search/shields/updates/memory/history rows, no search match), site settings; loading shows only after 150 ms (CSS); failed loads offer Try again; palette says when commands fail; native bookmarks bar hint. New tab page keeps hiding failed widgets. Mac: not compiled |

## 22.2 Themes

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| THM-001 | P0 | Light/Dark/System themes, System default | In Progress | Win, Mac | tests/unit/settings_schema_test.cc, tests/unit/page_canvas_test.cc, tests/extensions/extension_popup_e2e.ps1 | Win: light/dark/system (default), live via SetChromeColorScheme + light-dark() tokens, per profile. Pages without a background of their own (light-only extension popups such as Google Translate's, plain web pages) are drawn on Chrome's canvas color (white, or #121212 for pages with a dark color-scheme) in the dark theme instead of the browser's dark grey (KNOWN_GAPS #17, 2026-11-27). Mac: not compiled |
| THM-011 | P0 | Indigo/Iris default accent | In Progress | Win, Mac | — | Win: --accent Indigo #4b3fd1 / Iris #a49bff in tokens.css; full OKLCH scale and user accent not built. 0.2.9: user accents and palettes built (THM-014); the Fold logo keeps Indigo |
| THM-012 | P0 | App icons generated from branding SVGs | In Progress | Win | — | Phase 1 (Win): Fold icon embedded in veyra.exe (tools/win/set_exe_icon.cc) + window/taskbar icon at runtime; from PNG exports, not yet generated from SVG in the build; macOS .icns pending |
| THM-002 | P1 | Custom theme palette editor | Planned | Win, Mac | — |  |
| THM-003 | P1 | Palette from single accent (OKLCH) | Planned | Win, Mac | — |  |
| THM-004 | P1 | Follow OS accent color | Planned | Win, Mac | — |  |
| THM-005 | P1 | WCAG AA contrast enforcement | Planned | Win, Mac | — |  |
| THM-006 | P1 | JSON themes, import/export, sync | Planned | Win, Mac | — |  |
| THM-007 | P1 | Six built-in curated themes | Planned | Win, Mac | — |  |
| THM-008 | P2 | Group/workspace accent influence | In Progress | Win, Mac | ui/tests/spaces.test.mjs; tests/spaces/spaces_e2e.ps1 | Win + Mac (2026-12-16): with two or more spaces the sidebar gets a faint wash of the shown space's colour (theme tokens only; none in high contrast). Group accent and NTP-image tint: not yet |
| THM-009 | P2 | Force dark mode for web content | Planned | Win, Mac | — |  |
| THM-010 | P0 | Private tint over any theme | In Progress | Win, Mac | --veyra-private-test | Win: styles/private.css overrides colour roles with !important on the sidebar and every internal page. Mac: not compiled |
| THM-013 | P1 | Finish: Matte / Glossy | In Progress | Win, Mac | tests/unit/settings_schema_test.cc; tests/unit/internal_pages_test.cc; ui/tests/theme.test.mjs; tests/window/window_e2e.ps1 (finish-*, finish params); tests/settings/settings_e2e.ps1 (finishes, sliders, reset) | Win: six finishes (Matte default, Glossy, Frosted, Satin, Paper, Aurora), each with its own 0..100 adjustments (appearance.<finish>.<param>, Reset to defaults), per profile, live in every window: veyra:// pages and the sidebar are served with `<html data-finish data-fx-*>` + ui/public/finish.css (outside the page budgets), so pages paint in their finish from the first frame; public finish tokens --sheen / --edge-highlight / --glass / --glass-blur / --shadow-raised (documented in tokens.css); native strip, bookmarks bar and notice bar take each finish's top colour. Settings → Appearance with previews and sliders, palette commands for all six. Finishes style today's components by class name until they use the tokens. Real Mica/Acrylic not used (see UI-007). Mac: not compiled |
| THM-014 | P1 | Color palettes | In Progress | Win, Mac | ui/tests/palette.test.mjs; tests/unit/palette_spec_test.cc; tests/unit/internal_pages_test.cc; tests/design/palette_e2e.ps1, palette_e2e_mac.sh | 0.2.9: Settings → Appearance → Colors (`PaletteControls.svelte`): 12 presets with light and dark faces (Indigo default, 3 with gradients) and Custom (accent, 2–3 stop gradient with an angle on accents and/or backgrounds, tint). `ui/src/lib/palette.ts` derives every token in OKLCH inside sRGB, text on the accent ≥ 4.5:1 (moved and said so in the UI); one pref `appearance.palette` (validated in C++ `palette_spec`, synced with appearance), served as `data-fx-p*` on `<html>` + `public/palette.css`, so the sidebar, native strip, every veyra:// page, menus and popups paint in it from the first frame; View Transition crossfade unless reduced motion; logo and New Tab live backgrounds untouched; the translate card follows it (TRN-006). Private windows keep their tint over it (THM-010). Checked: Windows palette e2e 92/92, macOS 105/105 (every preset in both themes, all finishes, first frame, forged values refused); on macOS a new page's first frame can use the system's scheme until theme.ts runs (THM-001, KNOWN_GAPS 23) |

## 22.3 Layout, Toolbar & Sidebar

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| TB-001 | P0 | Default toolbar buttons | In Progress | Win, Mac | — | Win: sidebar navigation row: back/forward/reload, address field, Shields, extensions, downloads (when active), profile, main menu |
| TB-002 | P1 | Customizable toolbar | Planned | Win, Mac | — |  |
| TB-003 | P1 | Toolbar layouts | Planned | Win, Mac | — |  |
| TB-004 | P0 | Bookmarks bar toggle | In Progress | Win, Mac | tests/window/bookmarksbar_e2e.ps1 (--veyra-bookmarksbar-test) | Win: native bookmarks bar between the title strip and the page, off by default, Ctrl+Shift+B / palette toggle, per-profile pref, folders, overflow chevron, context menu. Mac: not compiled |
| SB-010 | P0 | Default layout: tabs left, panels right | In Progress | Win | — | Phase 1 shell: left sidebar works on Windows; right panel not built |
| SB-011 | P1 | Customizable sidebars | Planned | Win, Mac | — |  |
| SB-012 | P1 | Sidebar panels via shortcuts/palette | Planned | Win, Mac | — |  |

## 22.4 Keyboard Shortcuts & Command Palette

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| KEY-001 | P0 | Chrome-compatible default shortcuts | In Progress | Win, Mac | tests/unit/commands_*_test.cc; --veyra-palette-test (occluded-window backgrounding off, so the zoom check is deterministic) | Win: the whole default table for built features (incl. Ctrl+1..9, Ctrl+Shift+T/A/P/E, F11, zoom, print); no Ctrl+Shift+B (no bookmarks bar), AI, translate, reader, task manager. Mac bindings defined, not compiled |
| KEY-002 | P1 | Shortcut customization UI | Planned | Win, Mac | — |  |
| KEY-003 | P0 | Command palette | In Progress | Win, Mac | tests/unit/commands_*_test.cc; --veyra-palette-test | Win: veyra://palette overlay: commands with shortcut hints, tabs, recently closed, bookmarks, history, settings sections, themes, profiles; recents first. No extension actions / AI prompts. Mac: not compiled |
| KEY-004 | P1 | Palette prefixes | In Progress | Win, Mac | tests/unit/commands_*_test.cc; --veyra-palette-test | Win: > @ * # / prefixes and chips; ? shows "not available yet" (no AI). Mac: not compiled |
| KEY-005 | P1 | Full keyboard operability | Planned | Win, Mac | — |  |
| KEY-006 | P2 | Vim-style navigation mode | Planned | Win, Mac | — |  |
| KEY-007 | P1 | Shortcuts cheat sheet | In Progress | Win, Mac | tests/unit/commands_*_test.cc; --veyra-palette-test | Win: "Keyboard shortcuts" view inside the palette; no veyra://shortcuts page. Mac: not compiled |

## 22.5 Animations & Motion

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| ANI-001 | P1 | Smooth purposeful animations | Planned | Win, Mac | — |  |
| ANI-002 | P1 | Motion tokens, max 300 ms | In Progress | Win, Mac | — | ui/src/lib/motion.ts: micro 100 / standard 180 / emphasis 250 ms |
| ANI-003 | P0 | Compositor animations at 60 fps | Planned | Win, Mac | — |  |
| ANI-004 | P0 | Respect reduce motion | In Progress | Win, Mac | — | WebUI transitions become fades under prefers-reduced-motion; no in-app toggle |

## 22.6 Accessibility

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| A11Y-001 | P1 | Screen reader exposure of UI | Planned | Win, Mac | — |  |
| A11Y-002 | P0 | Visible focus indicators | In Progress | Win, Mac | ui/tests/controls.test.mjs | Win: the shared form controls (UI-002) show focus rings; the dropdown is an ARIA combobox with a listbox (arrow keys, type-ahead); not checked on every interactive element, tab order not audited. Mac: not compiled |
| A11Y-003 | P1 | Respect OS contrast/transparency settings | Planned | Win, Mac | — |  |
| A11Y-004 | P1 | UI scale independent of zoom | Planned | Win, Mac | — |  |
| A11Y-005 | P1 | 24 px hit targets; not color-only | Planned | Win, Mac | — |  |
| A11Y-006 | P2 | axe-core checks in CI | Planned | Win, Mac | — |  |

## 22.7 Internationalization

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| I18N-001 | P1 | Externalized strings; English-only UI | Planned | Win, Mac | — |  |
| I18N-002 | P2 | RTL browser UI layout | Planned | Win, Mac | — |  |
| I18N-003 | P1 | Locale-aware dates, numbers, sorting | Planned | Win, Mac | — |  |
| I18N-004 | P2 | Additional UI languages | Planned | Win, Mac | — |  |

## 22.8 Internal Pages

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| UI-020 | P0 | Settings apply immediately | In Progress | Win, Mac | tests/unit/prefs_test.cc; tests/unit/settings_schema_test.cc; tests/settings/settings_e2e.ps1; ui/tests/settings.test.mjs | Win: veyra://settings/ applies changes immediately (prefs.db, settings.changed). One section at a time with a sticky left navigation (icons, active state, horizontal bar under 760 px, arrow keys), section heading and description, grouped cards of rows (ui/src/pages/settings/settings.css); every section a lazy chunk registered in ui/src/pages/settings/sections.ts. Fixed: navigation clicks remounted the page (popstate of hash navigations). Mac: not compiled |
| UI-021 | P1 | Settings import/export | Planned | Win, Mac | — |  |
| UI-022 | P1 | Deep links for every setting | In Progress | Win, Mac | tests/settings/settings_e2e.ps1; ui/tests/settings.test.mjs | Win: veyra://settings/#<section or setting> opens the section, scrolls to the setting and highlights it; Back/Forward move between sections; search over all sections shows matching rows with the words highlighted. The path form (veyra://settings/privacy#...) is not served yet. Mac: not compiled |
| UI-023 | P1 | Intent search (Settings and palette) | In Progress | Win, Mac | ui/tests/intent.test.mjs (108 phrases, about 30 Arabic); `tests/tools/tools_e2e.ps1`, `tools_e2e_mac.sh` | Win, Mac (0.2.9): ui/src/lib/intent (fold, stem, synonyms, IDF ranking; built from the settings sections and the command registry; no network, no AI). Settings: "Best matches" on top of the results (jump + highlight, or run one of 8 page/theme actions through commands.runPage); palette: matches first. Tab actions (zoom, translate this page, ...) run from the palette only |

## 22.9 Notifications, Prompts & Dialogs

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| UI-030 | P0 | OS notification center delivery | Blocked | Win, Mac | — | Notification API and Chromium's permission prompt work; stock CEF's toast bridge carries Chromium's identity (chrome_elf), see `docs/KNOWN_GAPS.md` #10 |
| UI-031 | P0 | Consistent non-blocking toasts | In Progress | Win, Mac | ui/tests/toast.test.mjs; manual CDP check of a dev build (position, focus kept, Undo, expiry, live region, sidebar tab menu) | Win: one Toaster (ui/src/lib/toast.ts + ui/src/components/feedback/Toaster.svelte, lazy chunk) bottom right on internal pages and in the sidebar: auto-dismiss 4 s / 8 s (errors, Undo), pauses on hover/focus/hidden page, at most 3, one action button, polite live region, never takes focus, reduced motion; used by settings, site settings, new tab, bookmarks manager (Undo, Ctrl+Z), history, downloads, tab menu (Copy link, Bookmark with Undo). Native hung-page notice bar unchanged. Mac: not compiled |
| UI-032 | P0 | Tab-modal JavaScript dialogs | In Progress | Win, Mac | — | Win: Chromium's tab-modal dialogs ("<origin> says", drawn inside the tab, sidebar and other tabs usable); "Block dialogs from this page" in the page menu and command `page.toggleDialogs` instead of a checkbox in the dialog |
| UI-033 | P1 | Do not disturb for notifications | Planned | Win, Mac | — |  |

## 22.10 Error & Interstitial Pages

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| UI-040 | P0 | Themed network error pages | In Progress | Win, Mac | tests/unit/error_pages_test.cc; veyra --veyra-self-test (error-page, error-retry, error-history-*, crashed-page, crashed-retry) | Win: veyra://error replaces Chromium's error page in place (location.replace, so Back/Forward skip the failure); address bar and features keep the failed URL; Retry/Reload/F5 reload it; kinds offline, dns, connection, timeout, ssl, generic + crashed tab page. ERR_ABORTED, cert errors, blocked-by-client/admin, cache-miss keep Chromium behavior. No "diagnostics" action yet. Mac not built |
| UI-041 | P0 | Distinct security interstitials | In Progress | Win, Mac | tests/unit/error_pages_test.cc (cert errors never replaced); manual | Win: Chromium's own certificate interstitial (red, "Back to safety" default, "Advanced" to proceed) is shown unchanged; verified manually 2026-11-22 with https://self-signed.badssl.com/ (expired.badssl.com was reset by the network here). Gap: the sidebar shows a lock for any https URL, also on the interstitial (IsSecureUrl is URL-based) |
| UI-042 | P1 | Offline indicator | In Progress | Win | manual; ui/tests/offline.test.mjs; tests/window/footer_e2e.ps1 | Win: "Offline" badge in the sidebar footer from NotifyNetworkConnectivityHintChange (network feature, docs/bridge/network.md); online state verified, offline state not yet verified on a disconnected machine. Win (2026-12-01): the pill takes the form that fits (full pill, round icon pill, the Fold mark giving way at the narrowest widths, icon pill in the rail): no overlap at 264/250/200 px and in the rail, offline (test switch --veyra-test-network-offline) and online (footer_e2e.ps1, geometry + screenshots); Mac not checked. Mac: stub. Cache labelling not built |

## 22.11 Main Menu

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| UI-050 | P0 | Main menu contents | In Progress | Win, Mac | --veyra-self-test (zoom); tests/window/sidebarnav_e2e.ps1; ui/tests/dismiss.test.mjs | Win: ⋯ menu: new tab/window/private window, history, downloads, favorites (the manager), zoom, print, find, settings, about, exit; fits the 200 DIP sidebar (shortcut hints hidden when narrow); every sidebar menu closes on a press outside the sidebar, window deactivation, move or Esc; no translate/AI yet. Mac: press watching not implemented, not compiled |
| UI-051 | P0 | Full macOS menu bar | In Progress | Mac | tests/unit/menubar_model_test.cc; tests/mac/menubar_e2e_mac.sh | 0.4.0: Veyra, File, Edit, View, History, Bookmarks, Profiles, Tab, Window, Help (app/features/menubar); validated from the key window, acts on the Veyra window also with the palette in front, both Mac tab styles; recent / recently closed / bookmarks / tabs / Share filled when a menu opens; keys from one function (MenuShortcutFor). docs/bridge/menubar.md |
| UI-052 | P1 | Submenus open on hover | In Progress | Win, Mac | tests/workspace/workspace_e2e.ps1; tests/tabs/tabsplus2_e2e.ps1 (and _mac) | 2026-12-13 (0.3.7): Recent, Recently deleted, Send to device etc. open on hover, scroll when long; at the normal sidebar width the list hangs under its item (a true side flyout needs a native overlay window) |
| UI-060 | P1 | Quick Wheel (hold right button) | In Progress | Win, Mac | tests/unit/wheel_model_test.cc, wheel_gesture_test.cc, internal_pages_test.cc; ui/tests/wheel.test.mjs; tests/wheel/wheel_e2e.ps1, wheel_e2e_mac.sh | 2026-12-11, docs/bridge/wheel.md. Win: hold via a thread message hook (Veyra's windows only), layered overlay; e2e passes (quick click = menu, hold = wheel, angle selection, centre cancel, page/link/image/video/selection actions, no wheel during text-selection drags, right drags or on pages that cancel the menu, settings validation + persistence across a restart, click mode); first frame 2-17 ms after the decision (renderer woken on the press), 16.7 ms frame interval (p95) while the selection moves; settings sync between two browsers on the test server (tests/wheel/wheel_sync_e2e.ps1, unit test wheel_sync_test.cc). Mac: hold tracked in RunContextMenu (event tracking loop), child NSPanel overlay; the same e2e passes (134 checks since 2026-12-11, as on Windows; first frame 8-11 ms, 16.7 ms p95); on the test Mac (display asleep) the first press after a tab switch sometimes never reached Chromium and was retried by the test. Driven by posted events only: the real mouse, Windows capture loss and Mac multi-display placement not checked by a human. 8 wedges by default (the brief said 6). No "Ask AI" (no AI feature in Veyra yet)  2026-12-11: slots never move: an action that cannot run keeps its slot, dimmed and not selectable (e2e checks New tab 0°, Vault 90°, Stash 180°, Back 270°); Vault / Stash stay available while signed out and open the Vault / Stash, which offer the sign-in. Pomodoro Focus / Skip work (2026-12-11): the timer is the most recently used one with an open tab, else the most recently used; its page applies the action (background tab too; with no tab it opens in the background); Focus reads Start focus / Start break / Pause / Resume; e2e runs start, pause and skip with the timer tab in the background, as the page under the wheel and with no tab open. Mac trackpad two-finger hold (2026-12-11, core/finger_hold.h + wheel_mac.mm, unit tests tests/unit/wheel_finger_test.cc): read from the trackpad's scroll phases (may begin / began / ended, momentum) in a local event monitor (slowest event 13-52 µs in the e2e), the context from a DevTools hit test of the page (3-8 ms); the Mac e2e posts scroll events with phases to Veyra's own queue (a normal scroll and its momentum still scroll the page; resting opens after the hold time, sliding selects, lifting runs New tab; centre lift cancels; a click closes it; the page never scrolls under it or from the flick after it; link ring over a link; never over a text field; setting off; click mode with 500 ms after a restart). Not felt by a human on a real trackpad yet. |

## 22.12 Onboarding

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| ONB-001 | P1 | First-run onboarding flow | Planned | Win, Mac | — |  |
| ONB-002 | P0 | Set as default browser flow | In Progress | Win, Mac | tests/unit/shell_registration_test.cc; tests/defaultbrowser/defaultbrowser_e2e.ps1 | Win: Settings → Default browser shows the state (UserChoice http/https) and "Make default" opens ms-settings:defaultapps?registeredAppUser=Veyra; build folders explain the installer is needed; no startup prompt (first-run step waits for ONB-001). Picking Veyra in Windows Settings verified by hand only. macOS not built |
| ONB-003 | P0 | Register URL and file handlers | In Progress | Win, Mac | tests/unit/shell_registration_test.cc; tests/unit/defaultbrowser_launch_args_test.cc; tests/defaultbrowser/defaultbrowser_e2e.ps1 | Win: installer registers http/https + .htm/.html/.pdf/.shtml/.svg/.webp/.xht/.xhtml (VeyraHTML, "Open with"); links/files open as tabs, validated (no veyra://, javascript:, ...); single instance per user data. No mailto: (not wanted). macOS not built |

## 22.13 Import

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| IMP-001 | P1 | Import bookmarks and history | Planned | Win, Mac | — |  |
| IMP-002 | P1 | Import engines, sessions, passwords | Planned | Win, Mac | — |  |
| IMP-003 | P1 | Non-destructive import with report | Planned | Win, Mac | — |  |

## 23.1 Windows 11

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| OSW-001 | P0 | Live title-bar theme detection | In Progress | Win | tests/unit/window_layout_test.cc; tests/window/window_e2e.ps1 (--veyra-window-test) | Win: caption strip follows theme, finish (THM-013, a strip colour per finish), private and profile tints live (frame.colors); DWM dark mode switched to match |
| OSW-002 | P0 | Snap Layouts / Snap Groups | In Progress | Win | tests/unit/window_layout_test.cc; tests/window/window_e2e.ps1 (--veyra-window-test) | Win: HTMAXBUTTON hit-test enables Snap Layouts/Groups; not checked visually with a real mouse |
| OSW-003 | P1 | Jump List | In Progress | Win | tests/unit/shell_registration_test.cc | Win: installed copies set "New window" / "New private window" tasks (launcher); none for build folders. No recently closed / frequently visited, not per profile. The jump list itself is checked by hand only |
| OSW-004 | P1 | Taskbar progress and identity | In Progress | Win | tests/unit/shell_registration_test.cc; tests/defaultbrowser/defaultbrowser_e2e.ps1 | Win: taskbar download progress (DL-006); AppUserModelID Veyra.Browser on the Start-menu shortcut and the installed browser process; per-profile AppUserModelID (PRF-004); no thumbnails |
| OSW-005 | P1 | SMTC integration | Planned | Win | — |  |
| OSW-006 | P0 | Toast notifications with app identity | Blocked | Win | — | Needs a CEF build with Veyra's install constants and notification_helper; installer contract in `docs/KNOWN_GAPS.md` #10 |
| OSW-007 | P1 | Windows Hello re-authentication | Planned | Win | — |  |
| OSW-008 | P1 | Respect focus assist, energy, metered | Planned | Win | — |  |
| OSW-009 | P0 | Installer capabilities, clean uninstall | In Progress | Win | tests/unit/update_*_test.cc; tests/unit/shell_registration_test.cc; tests/update/update_e2e.ps1; tests/defaultbrowser/defaultbrowser_e2e.ps1 | Win: Start-menu shortcut, HKCU uninstall entry, Default Apps capabilities (StartMenuInternet, RegisteredApplications, VeyraHTML), uninstall removes them and keeps user data unless asked. e2e uses a test-named HKCU root; real install not tried yet |
| OSW-010 | P2 | Windows Share UI | Planned | Win | — |  |

## 23.2 macOS

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| OSM-001 | P0 | Native menu bar and Services | In Progress | Mac | tests/unit/menubar_model_test.cc; tests/mac/menubar_e2e_mac.sh | 0.4.0: see UI-051; Services, Window (window list) and Help menus wired to AppKit; Speech, Emoji & Symbols, Share (macOS 13+). Services items themselves not tried by a person |
| OSM-002 | P0 | Trackpad gestures | In Progress | Mac | tests/unit/gestures_test.cc; tests/mac/gestures_e2e_mac.sh; tests/wheel/wheel_e2e_mac.sh | 0.4.0: two-finger swipe between pages over the page (not when the page scrolls sideways or takes the wheel), arrow overlay following the fingers, honours the system setting (app/features/gestures). Pinch / smart zoom: Chromium's own. Quick Wheel two-finger rest kept. Checked with posted events, not yet on a real trackpad. docs/bridge/gestures.md |
| OSM-003 | P1 | Dock menu and badge | Planned | Mac | — |  |
| OSM-004 | P1 | Touch ID re-authentication | In Progress | Mac | tests/unit/passwords_reauth_test.cc; ui/tests/passwords.test.mjs; tests/passwords/reauth_e2e.ps1; tests/passwords/reauth_e2e_mac.sh | 0.4.0: Touch ID or the Mac password (LocalAuthentication) before show / copy / edit / export, with the reason per action; grace 1 / 5 / 15 min (default 5, Settings › Passwords); a screen lock, sleep or user switch ends it (Mac). The real prompt is replaced by a stand-in in tests: not yet tried by a person. Windows: Windows Hello, same grace (KNOWN_GAPS: no lock detection) |
| OSM-005 | P1 | Now Playing / media keys | Planned | Mac | — |  |
| OSM-006 | P0 | UserNotifications with app identity | Planned | Mac | — |  |
| OSM-007 | P1 | macOS Share menu | Planned | Mac | — |  |
| OSM-008 | P1 | Respect Low Power/Data, a11y settings | Planned | Mac | — |  |
| OSM-009 | P0 | Hardened Runtime; ad-hoc signing now | Planned | Mac | — | Decided: ad-hoc signing (Q-05) |
| OSM-010 | P2 | Handoff (Experimental) | Planned | Mac | — |  |

## 24.2 Budgets

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| PERF-001 | P0 | Cold start budget | In Progress | Win, Mac | tests/perf/measure_startup.ps1, tests/perf/measure_startup_mac.sh | Win (2026-11-23, round 7): first launch of a fresh profile on the NVMe drive ≈ 0.8 s warm cache (the earlier 2.18 s was a hard-disk work folder); cold-cache run needs a reboot. Mac (2026-12-12, M2): fresh profile 0.36-0.74 s after `open` (warm file cache); the very first launch of a newly built app 3.7 s (macOS checks the new bundle before `main` runs) |
| PERF-002 | P0 | Warm start budget | In Progress | Win, Mac | tests/perf/measure_startup.ps1 | Win (2026-11-23, round 7, to omnibox focusable): A/B median 0.56 s (was 0.64 s), NTP painted 0.66 s (was 1.28 s, Graphite off); still over 0.5 s on a busy machine (2026-12-12 at 100 % CPU from parallel builds: median 2.1 s; the sidebar renderer start dominates). Mac (2026-12-12, M2): 0.50-0.64 s after `open`, 0.22-0.23 s after `main_entered` (`measure_startup_mac.sh`) |
| PERF-003 | P0 | Startup with 100 restored tabs | In Progress | Win, Mac | tests/perf/measure_startup.ps1 -Scenario Restore100 | Win: median 0.96 s, max 1.45 s (3 windows, local fixtures), pass; only active tabs load. Mac not measured |
| PERF-004 | P0 | New tab latency | In Progress | Win, Mac | tests/perf/measure_latency.ps1 | Win (round 7): field focused p95 ≈ 65 ms (pass); NTP first paint p50 ≈ 144 / p95 ≈ 155–163 ms (just over at p95; per-tab renderer start); OS input not included. Mac not measured |
| PERF-005 | P0 | Tab switch latency | In Progress | Win, Mac | tests/perf/measure_latency.ps1 | Win: p95 6.7 ms to the target page's first frame (pass; DWM present not included). Mac not measured |
| PERF-006 | P0 | UI animation frame times | Planned | Win, Mac | — | 2026-11-29: the sidebar's endless indicators (loading spinner, ambient level bars, download arc) are stepped: smooth ones made the sidebar draw at every refresh and doubled the GPU process CPU next to a playing video on Windows (docs/PERF_REFERENCE.md, video playback; `ui/tests/sidebar-motion.test.mjs`). Frame-time budget itself not measured yet |
| PERF-010 | P0 | Memory: 1 window + NTP vs Chrome | In Progress | Win, Mac | tests/perf/compare_browsers.ps1 | Win (2026-11-22): 240 MB vs Chrome 283 MB (−15 %), pass (Phase 1: 202 MB). 2026-12-12 (no Chrome run): Win 248-268 MB private in 8 processes; Mac 328-333 MB footprint in 8 processes (`measure_wakeups*`, NTP) |
| PERF-011 | P0 | Memory: 20-tab corpus vs Chrome | In Progress | Win, Mac | tests/perf/compare_browsers.ps1 -Scenarios corpus | Win, local corpus, 10 min: 898 vs Chrome 865 MB (+3.8 %), fail (budget −15 %); browser process 146 vs 123 MB. Public corpus and Mac not run |
| PERF-012 | P0 | Browser-process overhead vs cefclient | In Progress | Win, Mac | tests/perf/compare_browsers.ps1 | Win (2026-11-22): 50.5 MB vs cefsimple 39.7 MB (+10.8), pass (Phase 1: 33.6 MB). 2026-12-12 (0.3.4 code, no comparison run): Win 53-63 MB private; Mac 71-79 MB footprint |
| PERF-013 | P0 | Browser UI memory overhead | In Progress | Win, Mac | tests/perf/measure_baseline.ps1 | Win (Phase 1 build): about 19 MB UI renderer, 1st window (ADR-0001); per extra window and M2 not measured |
| PERF-014 | P0 | Idle CPU and wakeups | In Progress | Win, Mac | tests/perf/compare_browsers.ps1, tests/perf/measure_wakeups.ps1, tests/perf/measure_wakeups_mac.sh | Win (2026-11-22): 0.052 % idle CPU (Chrome 0.117 %), pass. 2026-12-12: the Agent Connector's accept thread woke 2-2.7 times/s all day while on; now 0.1/s (Win, measured per thread). Idle with veyra://settings/ open: Win 0.26-0.59 % of one core (0.04-0.10 % of the machine), Mac 0.22-0.42 % of one core; the browser UI thread 5-11 switches/s, mostly Chromium. With the new tab page open (live background animating): Win UI thread 77-88 switches/s, ~0.9 % of one core; Mac ~3 % of one core |
| PERF-015 | P0 | 8 GB Mac memory-pressure test | Planned | Mac | — |  |
| PERF-020 | P0 | Omnibox local suggestion latency | In Progress | Win, Mac | tests/unit/history_store_test.cc (50k-URL timing) | Store-level timing only; 200k seed and keystroke-to-render not measured |
| PERF-021 | P1 | History search on 200k entries | Planned | Win, Mac | — |  |
| PERF-022 | P0 | Ad-block per-request decision p99 | In Progress | Win, Mac | tests/perf/shields_bench.cc | Win: p99 16-26 µs on 100k synthetic requests (ADR-0005); live IO-thread timing not done |
| PERF-023 | P0 | Sync outbox write latency | Planned | Win, Mac | — |  |
| PERF-030 | P1 | Benchmarks within 3% of Chrome | Planned | Win, Mac | — |  |
| PERF-031 | P1 | Energy on M2 Mac vs Chrome | Planned | Mac | — |  |
| PERF-032 | P0 | Track app install size | In Progress | Win, Mac | tests/perf/measure_package.ps1 | Win (Phase 1): about 420 MB unpacked incl. all locales; Shields adds 3.1 MiB code + 9.1 MB lists. 0.3.4: Win 469 MB unpacked / 206.8 MB update zip, Mac 479 MB / 197.8 MB (locales 50 MB each; Mac: Veyra code 6 x 18.6 MB). 2026-12-12: the build tool veyra_brand_paks.exe no longer ships (package check fails on build-only files) |

## 24.3 Efficiency Requirements

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| PERF-040 | P0 | No polling; coalesced timers | In Progress | Win, Mac | manual (audit, docs/PERF_REFERENCE.md §7) | Win: timer audit 2026-11-22: repeating timers only for daily/6-hourly jobs and update ticks; open items: update tick when updates are off, downloads button 60 s interval. 2026-12-12: the Agent Connector accept loop waits up to 10 s instead of 500 ms (was 2-2.5 wakeups/s all day while on); Mac universal clipboard polls every 500 ms while on (no change notification; open item) |
| PERF-041 | P0 | Lazy service initialization | Planned | Win, Mac | — |  |
| PERF-042 | P0 | Size-limited favicon/thumbnail caches | In Progress | Win, Mac | manual (audit, docs/PERF_REFERENCE.md §8) | Win: favicons only in memory and session.db (≤ 8 KB each, bounded by open tabs × 3 snapshots); no thumbnails. No dedup/LRU. Mac: not compiled |
| PERF-043 | P1 | Automated perf tests in CI | Planned | Win, Mac | — |  |
| PERF-044 | P1 | Memory saver settings | In Progress | Win, Mac | tests/unit/tab_sleep_test.cc | Win: veyra://settings/#memory: timeout (auto/off/5 min..2 h), pinned tabs, never-sleep list (docs/bridge/memory.md). No aggressiveness levels. Mac: not compiled |
| PERF-045 | P1 | Hardware acceleration with blocklist | Planned | Win, Mac | — |  |

## 25. Reliability, Data Integrity & Diagnostics

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| REL-001 | P0 | No data loss; durable writes | In Progress | Win, Mac | tests/unit/database_test.cc | SQLite transactions (WAL) for every store; UI acknowledgement after commit not audited |
| REL-002 | P0 | Periodic SQLite integrity check | In Progress | Win, Mac | tests/unit (maintenance, recovery); tests/reliability/reliability_e2e.ps1 (--veyra-reliability-test) | Win: daily quick_check per profile (one delayed task); a damaged file is moved to Backups/Damaged and the newest good backup restored, with a calm notice. Mac: not compiled |
| REL-003 | P0 | Daily local DB backups | In Progress | Win, Mac | tests/unit (recovery); tests/reliability/reliability_e2e.ps1 (--veyra-reliability-test) | Win: verified daily online backups, keep 7; restore can be scheduled from Settings → System and is applied at next start. Mac: not compiled |
| REL-004 | P0 | Graceful degradation of services | In Progress | Win, Mac | tests/reliability/reliability_e2e.ps1 (shields-update-failed, shields-no-notice, shields-browsing-works); tests/unit/shields_list_update_test.cc | Win: failed Shields list update keeps last good copy, error only in Shields settings, no notice, browsing unaffected; sync/AI/translation not built yet. Mac: not compiled |
| REL-005 | P0 | Startup survives unreadable databases | In Progress | Win, Mac | tests/unit/profiles_store_test.cc (corrupted file) | Win: features answer "unavailable" if their DB fails to open; profiles.db recovers from corruption; no recovery prompt |
| REL-006 | P1 | Crash-free sessions at least 99.5% | Planned | Win, Mac | — |  |
| REL-007 | P0 | Redacted, rotated local logging | In Progress | Win, Mac | tests/unit/diagnostics_log_test.cc; tests/privacy/selftest_offline.ps1 (URL token not in log) | Win: WARNING level default, 3x12 MB rotation, URLs/paths redacted (docs/DIAGNOSTICS.md); no build-machine source paths in Veyra's own code (adblock-rust's panic paths still have them); no "Export diagnostics" bundle; not JSON. Mac: not compiled |
| REL-008 | P1 | UI-thread hang watchdog | Planned | Win, Mac | — |  |
| REL-009 | P0 | Disk-full handling | In Progress | Win, Mac | tests/unit (database); tests/reliability/reliability_e2e.ps1 (--veyra-reliability-test) | Win: a real SQLITE_FULL in session.db: one notice, file intact, the pending write retried every 30 s while it waits for space. Mac: not compiled |
| REL-012 | P0 | No browser crash on heavy sites (crash sweep; FedCM off on macOS) | In Progress | Win, Mac | tests/stability/fedcm_e2e_mac.sh and fedcm_e2e.ps1 (FedCM regression, fedcm_cdp.mjs); tests/stability/sweep_e2e.ps1 and sweep_e2e_mac.sh (live sites), 2026-12-10 | Mac 0.3.1 crash on reddit.com: FedCM on an Alloy tab (no account chooser) crashed the browser process; the FedCM content setting is now blocked on macOS for every profile and private context. Windows (Chrome-style tabs) keeps FedCM. Mac: AppKit window restoration is off (ApplePersistenceIgnoreState, registration default only): after crashes its modal "reopen windows?" alert held the next launch (no window, Cmd+Q ignored) until answered; found by the keep-tabs e2e. The sweep needs the internet; sites that do not load are INFO |
| REL-011 | P0 | Crash notice with an exportable report | In Progress | Win, Mac | tests/unit/crash_report_test.cc; tests/session/session_e2e.ps1; tests/session/session_e2e_mac.sh (--veyra-crashreport-test) | Win + Mac: "Veyra closed unexpectedly" with Save report… once after a browser-process crash; Settings → System → Crash reports lists the last 20 (GPU / page crashes quieter); the zip (report.txt with versions, OS, process, exception, crash keys, module build ids; the crashed run's log tail, redacted; the minidump) goes through the native Save dialog (Downloads by default), not uploaded. The dialog itself is not driven by a test |

## 26. Updates & Release Engineering

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| UPD-001 | P0 | Automatic background updates | In Progress | Win, Mac | tests/unit/update_*_test.cc; tests/update/update_e2e.ps1; tests/update/update_e2e_mac.sh | Win: check about 4 s after every launch (20 s until 0.2.8, 3 min until 0.2.5) then every 6 h, background download, apply on restart, menu dot + "Restart to update", critical prompt; 0.2.9: an "Update" pill in the sidebar footer and "Update now" in Settings > Updates once an update is staged (tests/tools/tools_e2e.ps1). Feed (mini PC) not set up. Mac (2026-11-27): same client and schedule, feed folder macos-arm64, applied on "Restart to update" or at the next start by the updater helper (tests/update/update_e2e_mac.sh) |
| UPD-002 | P0 | Ed25519-signed manifests and packages | In Progress | Win, Mac | tests/unit/update_*_test.cc; tests/update/update_e2e.ps1; tests/update/update_e2e_mac.sh | Win: Ed25519 (Monocypher 4.0.2) on manifest and package (size+SHA-256), checked before parsing; real key (id 3b9abefd4fc95b0c) embedded since 2026-11-22. Mac: the same checks on the macos-arm64 manifest and package (e2e: tampered package rejected). OS code signing deferred (Q-05) |
| UPD-003 | P0 | Sparkle 2 / Windows updater | In Progress | Win, Mac | tests/unit/update_*_test.cc; tests/update/update_e2e.ps1; tests/update/update_e2e_mac.sh | Win: custom per-user updater (ADR-0004). Mac (2026-11-27): Veyra's own updater instead of Sparkle (ADR-0004 decision 10): helper Contents/MacOS/veyra-updater swaps Veyra.app with one atomic rename (renamex_np RENAME_SWAP), re-registers with LaunchServices, relaunches; only /Applications or ~/Applications update, translocated / disk-image / not-writable copies say why updates are off. The owner's installed copy updates for real only after the next ship |
| UPD-004 | P0 | Atomic updates with rollback | In Progress | Win, Mac | tests/unit/update_*_test.cc; tests/update/update_e2e.ps1; tests/update/update_e2e_mac.sh | Win: versioned dirs + install.state pointer, N-1 kept; 3 launches without the 30 s health mark → rollback + skip (e2e). Mac (2026-11-27): N-1 bundle kept in <user data>/Updates/app; 3 launches without the health mark → the helper swaps it back + skip (e2e). A hang without crash is not detected (both) |
| UPD-005 | P0 | Update feed on mini PC via Tailscale | In Progress | Win, Mac, Server | tests/unit/update_*_test.cc; tests/update/update_e2e.ps1 | Win: feed URL from settings/--veyra-update-feed; no URL = no requests (e2e NetLog). Mini PC feed not set up yet |
| UPD-006 | P1 | Stable and Dev channels | In Progress | Win, Mac | tests/unit/update_*_test.cc; tests/update/update_e2e.ps1 | Win: Stable/Dev setting; switching back to Stable never downgrades |
| UPD-007 | P0 | Release notes contents | In Progress | Win, Mac | tests/unit/update_*_test.cc; tests/update/update_e2e.ps1 | Win: signed manifest carries release notes and CEF/Chromium versions; tools/release/release-notes-template.txt |
| UPD-008 | P0 | Versioning scheme | In Progress | Win, Mac | tests/unit/update_manifest_test.cc | Win: one version source (CMake project VERSION); veyra://about → Settings > About shows Veyra, Chromium, CEF |
| UPD-009 | P0 | Scripted reproducible release pipeline | In Progress | Win, Mac | tests/unit/update_*_test.cc; tests/update/update_e2e.ps1 | Win: veyra_release_tool + tools/release/package.ps1, release.ps1; release.ps1 needs the real key; publish.ps1 untested; ship.ps1 also builds, tests and packages the Mac release over ssh (tools/release/mac_release.sh, in parallel with Windows), signs its manifest on the PC and publishes macos-arm64; -SkipMac, -DryRun (throwaway key, nothing published); no notarization (Mac) |
| UPD-010 | P1 | Unsigned / ad-hoc builds for now | In Progress | Win, Mac | tests/unit/update_*_test.cc; tests/update/update_e2e.ps1; tests/update/update_e2e_mac.sh | Win: updater works with unsigned builds (e2e). Mac: the updater works with ad-hoc builds (e2e, 2026-11-27); macOS may ask for the keychain password once after an update (new signature) |
| UPD-011 | P1 | Documented CEF upgrade process | In Progress | Win, Mac | manual (docs/RELEASE.md) | CEF upgrade process documented in docs/RELEASE.md; not exercised yet |

## 27.2 Test Requirements

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| TST-001 | P0 | Automated test per requirement | In Progress | Win, Mac | tests/unit/ (ctest); --veyra-self-test; --veyra-private-test; --veyra-profile-test; --veyra-shields-test | Covers: tags in tests and headers; many IDs still untested; nothing has run in CI |
| TST-002 | P0 | CI on Windows and macOS | In Progress | Win, Mac | — | Phase 1: .github/workflows/windows.yml written, never run (not pushed); macOS deferred |
| TST-003 | P0 | Test-only loopback debugging port | In Progress | Win, Mac | tests/security/check_remote_debugging.ps1 | Win: --veyra-test-remote-debugging-port in VEYRA_TEST_HOOKS builds only, 127.0.0.1-bound, verified; no Playwright suite yet; Mac not compiled |
| TST-004 | P0 | Local test fixtures only | In Progress | Win, Mac | tests/privacy/selftest_offline.ps1 | Win: all self-tests and e2e suites use loopback fixtures; NetLog check of the self-tests passes (no external host). No local HTTPS/test-CA fixture yet; Mac not compiled |
| TST-005 | P0 | Mock AI/translation providers | Planned | Win, Mac | — |  |
| TST-006 | P0 | Security invariant tests every build | In Progress | Win, Mac | tests/security/* | Phase 1: static scan in CI; runtime sandbox check non-blocking in CI |
| TST-007 | P0 | Privacy tests on relevant PRs | In Progress | Win, Mac | tests/privacy/netlog_idle.ps1; tests/privacy/private_disk_diff.ps1 | Local only, not in CI |
| TST-008 | P1 | Flaky test quarantine policy | Planned | Win, Mac | — |  |
| TST-009 | P1 | Coverage for core services | Planned | Win, Mac | — |  |
| TST-010 | P1 | Manual release checklist | Planned | Win, Mac | — |  |

## 27.3 Sync Simulation Tests (detail)

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| SIM-001 | — | Random multi-client convergence | Planned | Client + Server | — | From 27.3 bullet list (not a table) |
| SIM-002 | — | Sync fault injection | Planned | Client + Server | — | From 27.3 bullet list (not a table) |
| SIM-003 | — | Bookmark tree invariants | Planned | Client + Server | — | From 27.3 bullet list (not a table) |
| SIM-004 | — | No plaintext on server | Planned | Client + Server | — | From 27.3 bullet list (not a table) |
| SIM-005 | — | Mixed-version client compatibility | Planned | Client + Server | — | From 27.3 bullet list (not a table) |

## 31. Licensing & Legal

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| LIC-001 | P0 | License compliance and credits page | In Progress | Win, Mac | — | THIRD_PARTY_NOTICES.md maintained (CEF, SQLite, adblock-rust, filter lists); no veyra://credits page |
| LIC-002 | P0 | No Chrome trademarks | In Progress | Win, Mac | tests/unit/url_input_test.cc; tests/unit/branding_pak_test.cc; manual (CDP probe, round 8 audit) | Win: windows, taskbar, installer, exe version info say Veyra; chrome://settings etc. open Veyra pages; Chromium's UI strings say Veyra (locale packs rewritten at build time, tools/brand_paks.cc); chrome_elf.dll / libcef.dll version resources still say Chromium (KNOWN_GAPS 12). Mac: not compiled |
| LIC-003 | P1 | Proprietary codec patent considerations | Planned | Win, Mac | — |  |
| LIC-004 | P2 | Widevine licensing | Planned | Win, Mac | — |  |
| LIC-005 | P0 | Filter list licensing and attribution | In Progress | Win, Mac | — | Bundled snapshot attributed in THIRD_PARTY_NOTICES.md; lists downloaded from their sources at runtime |
| LIC-006 | P1 | Verify model/icon/font licenses | Planned | Win, Mac | — |  |
| LIC-007 | P1 | AI provider terms and privacy links | Planned | Win, Mac | — |  |
| LIC-008 | P1 | CC0 ambient sounds, recorded sources | Planned | Win, Mac | — |  |

## 33.1 Vault — client and UI

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| VLT-001 | P1 | One Vault per sync account, all profiles | In Progress | Win, Mac | tests/unit/vault_engine_test.cc; tests/vault/vault_e2e.ps1 (64/64 on a throwaway 0.3.0 server, 2026-11-27) | Client: process-wide VaultService on the sync account (SyncLink), one index.db per install (<User Data>/Veyra/vault). Windows dev build; Mac not built yet |
| VLT-002 | P1 | End-to-end encrypted Vault (keyring from ARK) | In Progress | Win, Mac, Server | tests/unit/vault_crypto_test.cc (Go vectors: all 7 groups) | Client: libsodium port of §4 (keyring, node/stash/prefs envelopes, chunks, manifest, content hash, name tags), byte-exact with vectors.json. Mac not built yet |
| VLT-003 | P1 | Files, notes, links, folders; rename/move/copy/delete | In Progress | Win, Mac | tests/unit/vault_engine_test.cc; tests/vault/vault_e2e.ps1 (64/64 on a throwaway 0.3.0 server, 2026-11-27) | Client: create/rename/move/copy (shared content)/trash/restore/purge through the outbox. Windows; Mac not built yet |
| VLT-004 | P1 | Chunked resumable verified uploads, atomic commit | In Progress | Win, Mac, Server | tests/unit/vault_transfers_test.cc (kill + resume at every step); tests/vault/vault_e2e.ps1 (64/64 on a throwaway 0.3.0 server, 2026-11-27) | Client: 4 MiB chunks, ≤ 4 per file / 6 per device, resume with persisted chunk SHA-256s, re-stat before commit, commit with the node op; ~77 MB/s up from the PC over Tailscale. Mac not built yet |
| VLT-005 | P1 | Verified atomic downloads | In Progress | Win, Mac | tests/unit/vault_transfers_test.cc; tests/vault/vault_e2e.ps1 (64/64 on a throwaway 0.3.0 server, 2026-11-27) | Client: staged .vaultpart, every chunk (header SHA-256 + AEAD), manifest and content hash checked before the rename to a free name; Mark-of-the-Web; ~43 MB/s down. Mac not built yet |
| VLT-006 | P1 | CAS writes, keep-both conflicts, unique names | In Progress | Win, Mac, Server | tests/unit/vault_engine_test.cc (concurrent renames, same names, note edits); tests/vault/vault_e2e.ps1 (64/64 on a throwaway 0.3.0 server, 2026-11-27) | Client: CAS + rebase, keep-both names, conflict copies for note/content races. Mac not built yet |
| VLT-007 | P1 | Trash with 30-day restore | In Progress | Win, Mac, Server | tests/unit/vault_engine_test.cc; tests/vault/vault_e2e.ps1 (64/64 on a throwaway 0.3.0 server, 2026-11-27) | Client: trash, restore (free name / to the root), purge, empty trash, trashed folder listing. Mac not built yet |
| VLT-008 | P1 | File versions (30 days / 20) | In Progress | Win, Mac, Server | — | Client: vault.versions / downloadVersion / restoreVersion and veyra://vault-file/v/… implemented; not covered by a test yet. Mac not built yet |
| VLT-009 | P1 | Tags and client-side search with filters | In Progress | Win, Mac | ui/tests/vault.test.mjs (query syntax, chips, tag completion) | UI: search field (Ctrl/Cmd+K, /), #tag suggestions, chips All/Files/Images/Videos/Documents/Links/Notes, tag filter chips, "In this folder", "Include Stash"; Tags… dialog (add/remove on a selection). UI built against the dev mock (ui/src/pages/vault/devMock.ts); needs the C++ bridge (helper B) for a real run · Client (B): FTS5 index (unicode61, remove_diacritics, prefixes), query parser, 100k nodes 20 ms (tests/unit/vault_store_test.cc) |
| VLT-010 | P1 | Properties (dates, devices, sizes, versions) | In Progress | Win, Mac | ui/tests/vault.test.mjs (validators) | UI: details pane / Properties (i, Alt+Enter): added/modified date+time+device, original file date, location, stored size + verified, tags, versions (download, restore). UI built against the dev mock (ui/src/pages/vault/devMock.ts); needs the C++ bridge (helper B) for a real run |
| VLT-011 | P1 | veyra://vault page (Home, All files, Stash, Collections, Recent, Trash) | In Progress | Win, Mac | ui/tests/vault.test.mjs; npm run build (vault page 69.8/70 KB JS, own build) | UI: veyra://vault (ui/vault.html): Home (pinned, recent, tags, Stash column), All files with breadcrumbs, grid/list, sort, virtualized for thousands, Stash, Collections, Recent, Trash; every §12.2 state. UI built against the dev mock (ui/src/pages/vault/devMock.ts); needs the C++ bridge (helper B) for a real run |
| VLT-012 | P1 | Vault keyboard and accessibility | In Progress | Win, Mac | ui/tests/vault.test.mjs (grid keyboard model, selection) | UI: ARIA grid with roving tabindex, 2-D arrows, Home/End, PageUp/Down, Ctrl/Shift selection, Ctrl+A, F2, Delete, Enter, Space (quick look), Shift+F10 / context-menu key, Backspace/Alt+Up, Ctrl+C/X/V; menus, tree dialog, live region; reduced motion, forced colors. Not tried with a screen reader. UI built against the dev mock (ui/src/pages/vault/devMock.ts); needs the C++ bridge (helper B) for a real run |
| VLT-013 | P1 | Vault follows theme, accent and finish | In Progress | Win, Mac | screenshots light/dark × Matte/Glossy/Frosted/Satin/Paper/Aurora (mock) | UI: tokens only; cards, popovers, menus, dialogs use the public finish tokens (--sheen, --edge-highlight, --glass, --shadow-raised). UI built against the dev mock (ui/src/pages/vault/devMock.ts); needs the C++ bridge (helper B) for a real run |
| VLT-014 | P1 | Vault offline with queued changes | In Progress | Win, Mac | tests/unit/vault_engine_test.cc (OfflineOutboxSurvivesRestart) | Client: optimistic overlay over the index, outbox in index.db survives restarts. Mac not built yet |
| VLT-015 | P1 | Open files in a tab via veyra://vault-file (Range) | In Progress | Win, Mac | tests/vault/vault_e2e.ps1 (64/64 on a throwaway 0.3.0 server, 2026-11-27) (image, video media document, PDF viewer frame) | Client: veyra://vault-file handler (Range, allow-list, CSP, CORS for veyra://vault and veyra://ui), decrypts on demand, no plaintext on disk; Range parsing unit-tested, a real player's 206 not inspected. Mac not built yet |
| VLT-016 | P1 | Client-made encrypted thumbnails | In Progress | Win, Mac | ui/tests/stash.test.mjs (thumbnail size) | UI: WebP ≤ 320 px / 64 KiB from dropped image/video Files and lazily from small images' viewer URLs (vault.setThumbnail, stash.setThumbnail). UI built against the dev mock (ui/src/pages/vault/devMock.ts); needs the C++ bridge (helper B) for a real run |
| VLT-017 | P1 | Live Vault updates (feed + SSE), rollback warning | In Progress | Win, Mac, Server | tests/unit/vault_engine_test.cc (RollbackAndIntegrityWarnings); tests/vault/vault_e2e.ps1 (64/64 on a throwaway 0.3.0 server, 2026-11-27) | Client: change feeds with paging and 410 full read, SSE topics=vault with polling fallback, rollback and integrity warnings. Mac not built yet |
| VLT-018 | P1 | Account-wide pinned collections | In Progress | Win, Mac | — | UI: pinned folder/tag cards with mosaics, Pin to Home / Unpin, reorder, Collections view. UI built against the dev mock (ui/src/pages/vault/devMock.ts); needs the C++ bridge (helper B) for a real run |
| VLT-019 | P1 | Key rotation re-seals the Vault keyring | In Progress | Win, Mac | tests/unit/vault_engine_test.cc (RotationHookResealsKeyring…) | Client: sync engine rotation hook (engine_rotation.cc) re-seals the keyring with a new generation; other devices re-seal on epoch change. Mac not built yet |
| VLT-020 | P2 | Share links (v1.5) | Planned | Win, Mac, Server | — | Design sketch: docs/VAULT_SPEC.md §16.1; needs a reachable server (VPS or Tailscale sharing) |
| VLT-021 | P1 | Local encrypted chunk cache with limit | In Progress | Win, Mac | tests/unit/vault_engine_test.cc (CacheStaysUnderItsLimit) | Client: ciphertext chunk cache, LRU, 512 MiB default, setting 256 MiB…8 GiB, Clear cache. Mac not built yet |
| VLT-022 | P1 | Vault and Stash off in private windows | In Progress | Win, Mac | — | Client: every vault.* / stash.* command 403 from private windows except status ("private"); vault-file not registered on the private context. Not covered by a test yet |
| VLT-023 | P3 | Mobile Vault/Stash clients | Planned | Android, iOS | — | Post-v1 (VAULT_SPEC §16) |
| VLT-024 | P1 | OS drops (files, folders), paste, pickers | In Progress | Win, Mac | ui/tests/stash.test.mjs (drop parsing, two uploads at a time) | UI: page and Stash drops (vault.drop / stash.drop; accepted:false → slice upload in 1 MiB parts, folder trees via webkitGetAsEntry), paste (Ctrl/Cmd+V), pickers. UI built against the dev mock (ui/src/pages/vault/devMock.ts); needs the C++ bridge (helper B) for a real run · Client (B): drops by path from the sidebar (Alloy); Chrome-style tabs get no OnDragEnter (accepted:false → slice path); paste via the Windows clipboard (CF_HDROP, PNG/DIB, text), pickers; folder drops create the tree. Real drag/paste not tried by a human |
| VLT-025 | P1 | Large transfers wait on metered connections | In Progress | Win, Mac | — | Client: uploads/downloads > 50 MiB wait on metered networks unless "Allow"; Sync's "none" pauses all. Not covered by a test yet |

## 33.2 Vault — server

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| VLT-040 | P1 | Vault/Stash routes in veyra-sync | Implemented | Server | server/veyra-sync `go test ./...` (+ -race), vault-smoke | veyra-sync 0.3.0: /v1/vault/* and /v1/stash/* (VAULT_SPEC §6), same accounts/tokens/rate limits, `features: ["vault"]`, `?topics=vault` events; vault-smoke PASS on a throwaway container 2026-11-27; not deployed yet (owner go-ahead) |
| VLT-041 | P1 | Labeled storage folders under /mnt/data/veyra | In Progress | Server | — | compose mounts /mnt/data/veyra/vault → /vault, /stash; on-box READMEs updated; the one-time chown 65532:65532 + chmod 700 is a deploy step (server/veyra-sync/README.md "First deploy of 0.3.0") |
| VLT-042 | P1 | Durable writes and startup reconciliation | Implemented | Server | internal/vaultstore TestCrashOrderAndReconcile, TestStashToVaultAndRelocation | chunk pwrite → fdatasync → record; commit fsync(.part) → tx → rename → fsync(dir); startup reconcile (rename .part, mark damaged, stray files); relocation idempotent; temp_store=MEMORY (read-only root) |
| VLT-043 | P1 | Tree integrity and unique names per folder | Implemented | Server | internal/vaultstore TestNamesMovesCyclesDepth, TestConcurrentCAS; integration TestVaultConcurrentDevices | parent/cycle/depth 64/in-trash checks in the batch transaction; unique live name tags per folder (partial unique index); CAS on node version; op_id replay |
| VLT-044 | P1 | Quota, disk reserve, disk-full handling | Implemented | Server | internal/vaultstore TestLimitsQuotaAndReserve, TestNoSpaceAtPreallocAndWrite | used = referenced contents once + open uploads; available = min(quota left, disk free − reserve 50 GiB); preallocated .part (fallocate); ENOSPC → 507 insufficient_storage |
| VLT-045 | P1 | Vault background jobs (GC, expiry, compaction) | Implemented | Server | internal/vaultstore TestUploadExpiryAndDeadContents, TestVersionsKeepExpireRestore, TestFeedPagingAndCompaction | stash expiry 1 min, trash 30 d, versions 30 d / 20, uploads 48 h, dead contents 24 h + 7 d grace, tombstones 120 d / 31 d, account cleanup hourly |
| VLT-046 | P1 | Weekly scrub of stored contents | Implemented | Server | internal/vaultstore TestScrubFlagsFlippedByte | Sunday 04:00 UTC, 50 MB/s; size + every chunk SHA-256; mismatches → damaged (Node.damaged, Usage.damaged_contents), never repaired |
| VLT-047 | P1 | Daily vault.db snapshots; content backup decision | In Progress | Server | internal/vaultstore TestBackupVerify | vault.db: daily 03:40 UTC VACUUM INTO + integrity check, keep 30, admin vault backup/backups/verify. Content files are not backed up: owner decision D-2 open |
| VLT-048 | P1 | Admin CLI vault commands | Implemented | Server | run on the throwaway container 2026-11-27 | admin vault stats | usage | quota | gc [--now] | scrub | backup | backups | verify | reconcile [--fix] |
| VLT-049 | P1 | Account deletion removes Vault and Stash data | Implemented | Server | integration TestVaultAccountDeletionRemovesData; internal/vaultstore TestAccountDeletionCleanup | DELETE /v1/account and admin delete-account: rows at once, files by the cleanup job (also accounts missing from sync.db) |
| VLT-050 | P1 | Privacy-safe Vault logs | Implemented | Server | internal/server TestVaultErrorsMapAndLogsWithoutPaths | route patterns, status, duration, bytes only; jobs log counts; error texts without file paths (no content IDs) |
| VLT-051 | P1 | Vault server resource budget | Implemented | Server | measured 2026-11-27 (mini PC) | chunks streamed through 256 KiB buffers, ≤ 6 chunk transfers per device, ≤ 32 chunk writes server-wide; 1 GiB up/down: server ≤ 15 MB anonymous memory (256 MB limit), ~530–600 MB/s up, ~370–390 MB/s down on the box; ~107 MB/s from the PC over Tailscale |

## 33.3 Stash

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| STH-001 | P1 | Account-wide Stash between own devices | In Progress | Win, Mac | tests/vault/vault_e2e.ps1 (64/64 on a throwaway 0.3.0 server, 2026-11-27) | Client: account-wide Stash (text, links, files) between devices. Mac not built yet |
| STH-002 | P1 | Stash lifetime setting, server-side expiry | In Progress | Win, Mac, Server | tests/vault/vault_e2e.ps1 (64/64 on a throwaway 0.3.0 server, 2026-11-27) (lifetime 5 s expires on both devices) | Client: stash.previewTtl / setTtl (server range), hidden by the server clock until the server deletes. Mac not built yet |
| STH-003 | P1 | Footer Stash button + lazy popover | In Progress | Win, Mac | ui/tests/stash.test.mjs (footer layout, badge); sidebar 93.99/94 KB JS | UI: Stash button in the footer (profile moved left, Fold mark below 248 px or while the Offline pill shows), count badge from stash.changed, drop target; popover is a lazy chunk (sidebar.popup: full width from the rail). UI built against the dev mock (ui/src/pages/vault/devMock.ts); needs the C++ bridge (helper B) for a real run · Client (B): footer badge and popover verified in the real sidebar and the collapsed rail over CDP (tests/vault/vault_e2e.ps1 (64/64 on a throwaway 0.3.0 server, 2026-11-27)) |
| STH-004 | P1 | Stash by drop, paste, picker, text field | In Progress | Win, Mac | ui/tests/stash.test.mjs | UI: drop zone, paste (Ctrl/Cmd+V), + (stash.pick), quick text field (Enter; a URL becomes a link). UI built against the dev mock (ui/src/pages/vault/devMock.ts); needs the C++ bridge (helper B) for a real run |
| STH-005 | P1 | Stash item details and "Deletes in" | In Progress | Win, Mac | ui/tests/stash.test.mjs ("Deletes in" text, server clock) | UI: thumbnail / kind icon, title, size, device, time, "Deletes in 52m" (--warning under 1 h; refreshed every 30 s only while shown), uploading placeholder with progress; settings "Delete items after" with the shorten confirmation (D-4). UI built against the dev mock (ui/src/pages/vault/devMock.ts); needs the C++ bridge (helper B) for a real run |
| STH-006 | P1 | Stash actions incl. move to Vault without re-upload | In Progress | Win, Mac, Server | tests/vault/vault_e2e.ps1 (64/64 on a throwaway 0.3.0 server, 2026-11-27) (Move to Vault with no upload) | Client: copy, open, download, delete, clear, Move to Vault with the same FK and content. Mac not built yet |
| STH-007 | P1 | Live Stash updates | In Progress | Win, Mac, Server | tests/vault/vault_e2e.ps1 (64/64 on a throwaway 0.3.0 server, 2026-11-27) | Client: stash feed + stash events, stash.changed to every sidebar after ui.ready. Mac not built yet |
| STH-008 | P1 | End-to-end encrypted Stash | In Progress | Win, Mac, Server | tests/unit/vault_crypto_test.cc (stash vectors) | Client: stash metas sealed with S_gen. Mac not built yet |
| STH-009 | P1 | Stash limits | In Progress | Win, Mac, Server | — | Client: text > 60 KiB becomes a .txt file item; stash_full / item_exists handled. Not covered by a test yet |
| STH-010 | P1 | Ctrl/Cmd+Shift+S opens the Stash | In Progress | Win, Mac | — | Client: command stash.open (Mod+Shift+S, palette) sends stash.show to that window only. Not tested with real keys (no desktop input) |
| STH-011 | P1 | Stash off in private windows | In Progress | Win, Mac | ui/tests/stash.test.mjs (private rule) | UI: no Stash button in private windows (<html data-private>); page and popover show the private state. UI built against the dev mock (ui/src/pages/vault/devMock.ts); needs the C++ bridge (helper B) for a real run |

## 34. Workspace tabs

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| WRK-001 | P1 | Workspace tabs core + sidebar "new" menu | In Progress | Win, Mac | tests/unit/workspace_test.cc, internal_pages_test.cc, history_url_test.cc; ui/tests/workspace-menu.test.mjs, intent.test.mjs; tests/workspace/workspace_e2e.ps1 (114/114 Windows), workspace_e2e_mac.sh (114/114 macOS), 2026-12-09 | app/features/workspace (workspace.db, workspace.* commands, 30-day recently deleted, daily purge, busy/alarm keep the tab awake: sleep outcome busy-page); hosts kanban/canvas/mindmap/dashboard/pomodoro (strict CSP, error page when the html is missing, 9 MiB queries, history with the page title, never synced); sidebar right-click menu (lazy chunk) with Customize (pref appearance.workspaceMenu, synced); 5 palette commands + intent phrases |
| WRK-002 | P1 | Kanban board page | In Progress | Win, Mac | ui/tests/kanban.test.mjs, kanban-v2.test.mjs; tests/workspace/kanban_e2e.ps1 (91/91 Windows), kanban_e2e_mac.sh (91/91 macOS) with kanban_looks.mjs (colors under 2 themes × 6 finishes + 2 palettes, priority labels, checklist open/close with no overlap in any frame, reorder, card menu, mid-drag ghost, 320-card drag with no frame over 100 ms), 2026-12-11 | ui/kanban.html + ui/src/pages/kanban/ (board.ts schema v2: `card.open`, v1 boards read closed; schema.ts validation, ops.ts, checks.ts, interact.ts drag/keys; the checklist, card menu, filter, shortcuts, card sheet, archive and column menu are lazy chunks, the overlays one chunk with styles/kit.css); per-card tones (lib/tones.ts); undo (lib/undo.ts); document session (lib/docSession.ts). 2026-12-10 redesign: colors were hidden by public/finish.css's `.card` and `header` rules (cards are `.kc`, headers divs); labeled priority chips; checklists expand inside the card with a height animation (WAAPI); FLIP reads before writes (drop frame 240-350 ms → under 25 ms at 320 cards). Page budget 77 KB JS (reason in ui/vite.config.ts). Not checked by a human: how drag, the checklist grip and the menus feel with a real mouse / trackpad; RTL layout of the new parts |
| WRK-003 | P1 | Canvas whiteboard | In Progress | Win, Mac | ui/tests/canvas.test.mjs; tests/workspace/canvas_e2e.ps1 (92/92), canvas_e2e_mac.sh (92/92), 2026-12-11 | Page `ui/canvas.html` + `ui/src/pages/canvas/` (plain TypeScript, no Svelte; its own Vite build like the vault): 64 KB JS / 23 KB CSS on first load, the editing chunk (text editing, format bar, paste, 24 KB) prefetched when idle; export, help and pictures load on use. DOM objects in a transformed world layer with culling to the view; geometric hit testing; immutable objects (undo snapshots and the renderer compare by reference); three-way merge by object id when another tab saved. Rich text: JSON blocks + runs, `fromDom` sanitizer for typing and paste. Handwriting font = system fonts (Ink Free / Segoe Print / Bradley Hand / Chalkboard), only Inter is bundled. Pictures are stored inline as WebP data URLs (≤ 1600 px, ≤ 2 MB each). List shortcuts (2026-12-11): "- ", "* ", "+ ", "• ", "– " bullets, "1. ", "1) ", "1- " numbers ("2. " only right after a numbered item) as the space is typed; Enter after a line typed as "1- milk" makes it an item too; Enter on an empty nested item moves it out a level, at the top level ends the list; the shortcut is its own undo step (one undo gives back the typed marker, and that line keeps it). Text box resize: side bars on a selected text box and on any box being edited (the caret stays), grab strips along every side, moving sides snap to other boxes (Alt: off), double-click a side bar: natural width again. Not built: rotation. Not checked by a human: how list shortcuts and resizing feel with a real keyboard / mouse / trackpad, how it feels with a real mouse / trackpad / pinch, the system clipboard (copy, paste of text and pictures), the actual PNG/SVG download (the e2e checks the files the page makes, not the save) |
| WRK-004 | P1 | Mind map page | In Progress | Win, Mac | ui/tests/mindmap.test.mjs; tests/workspace/mindmap_e2e.ps1 (67/67), mindmap_e2e_mac.sh (67/67), 2026-12-11 | ui/mindmap.html + ui/src/pages/mindmap/ (map.ts schema v1, tree.ts validation and edits, layout.ts layouts and connector routing, keys.ts keys/drag/resize/pan, Shape.svelte shape menu, export.ts PNG/SVG: lazy chunks; 69.7/70 KB eager JS). 2026-12-11: the owner could not edit topics: editing itself worked, but Enter on a selected topic added a new one (his stray topics) and there was no visible way in. Now Enter, F2, double-click, a click on the selected topic, the Edit button or typing edit (caret at the end; typing replaces); Shift+Enter adds a sibling, Shift+Enter while editing a new line. Shapes: map, tree (right), org chart (down), upward, timeline, free (positions stored per topic, seeded from the current shape); connectors curved / elbow / straight (all paths 1 move + 9 cubic segments so any change animates); topics card / pill / underline; width handle (text rewraps, double-click: auto) and text size A-/A+. Drag moves the whole branch live; free: drop nudges clear of other topics, connectors route around topics (L-shapes and detours). Optional fields w, fs, x, y, layout, edge, style validated in parseMap (old maps unchanged). Not built: minimap. Not checked by a human: drag and resize feel with a real mouse / trackpad, routing quality in big hand-placed free maps (overlapping connector trunks can happen) |
| WRK-005 | P1 | Dashboard page (widgets, live data from any site) | In Progress | Win, Mac | tests/unit/dashboard_fetch_test.cc; ui/tests/dashboard.test.mjs; tests/workspace/dashboard_e2e.ps1 and dashboard_e2e_mac.sh with phases main, restart, look (remove from the widget menu, the settings sheet, Delete, undo; look: tests/workspace/layout_check.mjs walks every visible text on the Dashboard and Pomodoro pages in light and dark: none nearer than 8 px to the side of its background, under a control or over other text). Win 119/119 and Mac 119/119, 2026-12-11 | app/features/dashboard (dashboard.fetch/open/notify, pure rules in core/dashboard_fetch.*); ui/dashboard.html + ui/src/pages/dashboard/ (14 widget kinds, each a lazy chunk; picker, settings, starters, edit controls and validation lazy too); meters.sample and readinglist.list/open/showPanel also allowed for the dashboard host. Every card has an options menu (Settings, Refresh now, Remove; the header keeps its corner free); cards lift on hover, enter and leave with a short spring (none with reduced motion); loading skeletons; no dark title bars. Known limits: docs/KNOWN_GAPS.md (Dashboard) |
| WRK-006 | P1 | Pomodoro page | In Progress | Win, Mac | ui/tests/pomodoro.test.mjs; tests/workspace/workspace_e2e.ps1 and workspace_e2e_mac.sh (its Pomodoro checks: runs, rings on time in a background tab, reload, restart; Win 114/114 and Mac 114/114, 2026-12-11) and dashboard_e2e's look phase (the page idle, running and its settings sheet, light and dark) | ui/pomodoro.html + ui/src/pages/pomodoro/: timer from wall-clock timestamps with a progress ring, focus/short/long with lengths and "long break every N", auto-start, task label, today's day strip with totals, WebAudio chimes per moment + volume + your own sound (≤ 2 MB, base64 in the document, decodeAudioData), ticking and ambience (off by default), 5 color moods, tab title "12:34 · Focus" and a progress tab icon, keys Space/S/R/1-3; rings from the browser's alarm in a background tab; the tab never sleeps while it runs. Sounds, settings sheet and the day strip are lazy chunks (page 67.33/70 KB JS); a dial with minute ticks and a breathing halo while it runs, no dark header bars. The browser can start/pause/skip an open timer through its document (docs/bridge/workspace.md, "Pomodoro from the browser"; nothing uses it yet). Limits: KNOWN_GAPS #25. Not heard by a human yet: the chimes, ticking and ambience (tests check the timing, not the sound) |
| WRK-007 | P1 | Recent and Recently deleted documents | In Progress | Win, Mac | tests/unit/workspace_test.cc (RecentlyDeletedList); ui/tests/workspace-menu.test.mjs; tests/workspace/workspace_e2e.ps1 and workspace_e2e_mac.sh (WRK-007 checks), 2026-12-10 | workspace.list {deleted: true}, workspace.openDoc {id, restore?} (sidebar only); the menu's two lists live in its lazy chunk. Closing a tab only forgets the tab (the document stays) |
| AGT-030 | P1 | Favorites, history, downloads, reading list tools | In Progress | Win, Mac | tests/unit/agent_tools_test.cc; tests/agent/agent_tools_e2e.ps1 and agent_tools_e2e_mac.sh (Win 137/137 offline and 163/163 with a throwaway veyra-sync; Mac 137/137 and 163/163, 2026-12-11) | docs/bridge/agent.md "Veyra-feature tools"; not yet tried with a real Claude client |
| AGT-031 | P1 | Vault and Stash tools | In Progress | Win, Mac | tests/unit/agent_tools_test.cc; tests/agent/agent_tools_e2e.ps1 and agent_tools_e2e_mac.sh (Win 137/137 offline and 163/163 with a throwaway veyra-sync; Mac 137/137 and 163/163, 2026-12-11) | docs/bridge/agent.md "Veyra-feature tools"; not yet tried with a real Claude client. 0.3.6 (security audit S6): "Reading Vault and Stash content" (Ask by default) in Settings, Claude & agents; Win agent_tools 166/166 offline |
| AGT-032 | P1 | Workspace document tools | In Progress | Win, Mac | tests/unit/agent_tools_test.cc; tests/agent/agent_tools_e2e.ps1 and agent_tools_e2e_mac.sh (Win 137/137 offline and 163/163 with a throwaway veyra-sync; Mac 137/137 and 163/163, 2026-12-11) | docs/bridge/agent.md "Veyra-feature tools"; not yet tried with a real Claude client |
| AGT-033 | P1 | Settings tools (catalog, validation, approval) | In Progress | Win, Mac | tests/unit/agent_tools_test.cc; tests/agent/agent_tools_e2e.ps1 and agent_tools_e2e_mac.sh (Win 137/137 offline and 163/163 with a throwaway veyra-sync; Mac 137/137 and 163/163, 2026-12-11) | docs/bridge/agent.md "Veyra-feature tools"; not yet tried with a real Claude client |
| AGT-034 | P1 | Shields, sync and devices, translation, reader view, ambient, Quick Wheel, palette tools | In Progress | Win, Mac | tests/unit/agent_tools_test.cc; tests/agent/agent_tools_e2e.ps1 and agent_tools_e2e_mac.sh (Win 137/137 offline and 163/163 with a throwaway veyra-sync; Mac 137/137 and 163/163, 2026-12-11) | docs/bridge/agent.md "Veyra-feature tools"; not yet tried with a real Claude client |

## 35. Veyra Agent Connector (Claude)

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| AGT-001 | P1 | MCP server (HTTP + stdio shim), both MCP eras | In Progress | Win, Mac | tests/unit/agent_transport_test.cc; tests/agent/agent_e2e.ps1 (95/95 Windows), agent_e2e_mac.sh (95/95 macOS), 2026-12-11 | app/features/agent (agent_server, agent_endpoint, core/mcp, agent_stdio); legacy SDK 1.32.2 and modern SDK 2.4.0 (pinned 2026-07-28 and auto) pass |
| AGT-002 | P1 | Token, Origin/Host checks, limits | In Progress | Win, Mac | tests/unit/agent_transport_test.cc; tests/agent/agent_e2e.ps1 (95/95 Windows), agent_e2e_mac.sh (95/95 macOS), 2026-12-11 | 401/403/415/405/413 checked live; token in the OS keystore |
| AGT-003 | P1 | Settings → Claude & agents | In Progress | Win, Mac | e2e (section text, light/dark screenshots viewed) | ui/src/pages/settings/AgentSection.svelte (lazy); copy buttons not clicked by a human (clipboard) |
| AGT-004 | P1 | Approval cards | In Progress | Win, Mac | e2e (card clicked in the sidebar; deny/allow via the bridge) | ui/src/components/agent (lazy via PanelChrome); 2 min timeout = deny (unit) |
| AGT-005 | P1 | Glow, pill with Stop, marked tabs, title mark | In Progress | Win, Mac | e2e (glow/pill/marks present; light/dark screenshots viewed) | Not seen by a human on a real screen |
| AGT-006 | P1 | Policy classes; no self-escalation | In Progress | Win, Mac | tests/unit/agent_core_test.cc; tests/agent/agent_e2e.ps1 (95/95 Windows), agent_e2e_mac.sh (95/95 macOS), 2026-12-11 | Allowlist + bridge guard for agent.* prefs |
| AGT-007 | P1 | Stop | In Progress | Win, Mac | tests/agent/agent_e2e.ps1 (95/95 Windows), agent_e2e_mac.sh (95/95 macOS), 2026-12-11 | Pill Stop clicked in the e2e |
| AGT-008 | P1 | Activity log | In Progress | Win, Mac | tests/agent/agent_e2e.ps1 (95/95 Windows), agent_e2e_mac.sh (95/95 macOS), 2026-12-11 | Typed text never logged |
| AGT-009 | P1 | Where Claude browses (own window / current window) | In Progress | Win, Mac | tests/agent/agent_e2e.ps1 (95/95 Windows), agent_e2e_mac.sh (95/95 macOS), 2026-12-11 | Windows: shown without activation (WS_EX_NOACTIVATE); Mac: owner window re-activated |
| AGT-010 | P1 | Private windows invisible | In Progress | Win, Mac | tests/agent/agent_e2e.ps1 (95/95 Windows), agent_e2e_mac.sh (95/95 macOS), 2026-12-11 |  |
| AGT-011 | P1 | Page tools via CDP | In Progress | Win, Mac | tests/unit/agent_page_rules_test.cc; tests/agent/agent_e2e.ps1 (95/95 Windows), agent_e2e_mac.sh (95/95 macOS), 2026-12-11 | Fixture pages only; not tried on live sites |
| AGT-012 | P1 | Page safety rules | In Progress | Win, Mac | tests/agent/agent_e2e.ps1 (95/95 Windows), agent_e2e_mac.sh (95/95 macOS), 2026-12-11 | JS-submitted forms not detected (KNOWN_GAPS) |
| AGT-013 | P1 | Tab and window tools | In Progress | Win, Mac | tests/agent/agent_e2e.ps1 (95/95 Windows), agent_e2e_mac.sh (95/95 macOS), 2026-12-11 | new_window and wake_tab not driven by the e2e |
| AGT-014 | P1 | Tests | In Progress | Win, Mac | tests/agent/agent_e2e.ps1 (95/95 Windows), agent_e2e_mac.sh (95/95 macOS), 2026-12-11 | Windows and macOS e2e, light/dark screenshots viewed on both |

## 36. Built-in VPN (Veyra only)

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| VPN-001 | P1 | Import .conf / .zip / paste; keys only in the keystore | In Progress | Win, Mac | tests/unit/vpn_config_test.cc, vpn_store_test.cc; ui/tests/vpn.test.mjs; tests/vpn/vpn_e2e.ps1, vpn_e2e_mac.sh | Import, broken file, duplicate, no key in replies checked by the e2e; drag and drop and the zip picker not driven by a human |
| VPN-002 | P1 | Country and city from the file name | In Progress | Win, Mac | tests/unit/vpn_config_test.cc; tests/vpn/vpn_e2e.ps1, vpn_e2e_mac.sh | Mullvad, Proton (Secure Core), IVPN, AirVPN, Windscribe names; real provider files not tried |
| VPN-003 | P1 | Engine program, SOCKS5 for this Veyra only, restart, recovery | In Progress | Win, Mac | tests/unit/vpn_store_test.cc; tests/vpn/vpn_e2e.ps1, vpn_e2e_mac.sh | Real engine (vpn-engine bca9534) and test peer on 127.0.0.1; network_changed sent (test hook); the address-change / wake detection itself not driven by a test |
| VPN-004 | P1 | Kill switch and its page, reload when back | In Progress | Win, Mac | tests/vpn/vpn_e2e.ps1, vpn_e2e_mac.sh | Engine killed (stub) / peer paused (real); nothing reached the site; page screenshots viewed |
| VPN-005 | P1 | Scope: normal / private / both; private location | In Progress | Win, Mac | tests/vpn/vpn_e2e.ps1, vpn_e2e_mac.sh | Private windows of all profiles follow the Default profile (KNOWN_GAPS) |
| VPN-006 | P1 | No leaks (DNS, WebRTC, QUIC, IPv6, old connections) | In Progress | Win, Mac | tests/vpn/vpn_e2e.ps1, vpn_e2e_mac.sh | Leak checks: remote DNS, tunnel IP, DNS in the tunnel, WebRTC candidates, refuser port, private context; QUIC not tested (Chromium uses none through SOCKS) |
| VPN-007 | P1 | Always direct: local, Tailscale, own list | In Progress | Win, Mac | tests/unit/vpn_config_test.cc; tests/vpn/vpn_e2e.ps1, vpn_e2e_mac.sh | Loopback and an own entry checked; LAN/Tailscale only by unit tests |
| VPN-008 | P1 | Agents cannot use the VPN | In Progress | Win, Mac | tests/unit/agent_core_test.cc | vpn.* forbidden; prefs outside the settings schema |
| VPN-009 | P1 | Address-bar badge and popover with the picker | In Progress | Win, Mac | tests/vpn/vpn_e2e.ps1, vpn_e2e_mac.sh (light/dark screenshots viewed) | Lazy chunk via PanelChrome; no badge in the rail (KNOWN_GAPS); not used by a human yet |
| VPN-010 | P1 | Settings → VPN | In Progress | Win, Mac | ui/tests/vpn.test.mjs; tests/vpn/vpn_e2e.ps1, vpn_e2e_mac.sh (light/dark screenshots viewed) | Lazy section; RTL and reduced motion by code review only |
| VPN-011 | P2 | Performance | In Progress | Win, Mac | manual (engine bench, docs/bridge/vpn_engine.md) | Engine: 1.7 Gbit/s Mac, 300-840 Mbit/s on the busy PC (local test peer); page-load overhead not measured |
| VPN-012 | P1 | Tests | In Progress | Win, Mac | tests/unit/vpn_*_test.cc; ui/tests/vpn.test.mjs; tests/vpn/ | Unit + e2e on Windows and macOS with the stub and the real engine |

## Withdrawn / Deferred

Struck IDs in requirements.md. IDs are never reused (requirements 0.2).

| ID | Title | State | Reason |
|---|---|---|---|
| PLT-003 | macOS Intel x64 builds | Deferred | Deferred 2026-11-21: no Intel test hardware; avoid arm64-only assumptions. |
| PLT-005 | Universal 2 / separate Intel bundles | Deferred | Deferred with PLT-003; macOS ships arm64-only. |
