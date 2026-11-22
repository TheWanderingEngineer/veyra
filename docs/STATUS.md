# Veyra — Feature Status

> Source of truth for requirements: [`requirements.md`](../requirements.md). This file tracks **implementation status only**.
> Status values follow requirements Section 0.4: Planned · In Progress · Implemented · Tested · Experimental · Blocked · Won't Do.
> Last updated: 2026-11-21 (Phase 1 start). Requirement IDs tracked: **530** active, 2 withdrawn/deferred.

**Rules**

- Never mark a row beyond its real status (requirements 0.4, 0.6 #9). *Implemented* means verified manually on Windows 11 x64 **and** macOS arm64 unless the Platforms column says otherwise; *Tested* means automated tests pass in CI on all listed platforms.
- **Tests** column: path or name of the test(s) carrying `// Covers: <ID>`; `manual` with a reason if manual-only (TST-001).
- **Phase 1 items** (Notes start with "Phase 1") are to be updated by the implementer as the foundation spike progresses. Everything else is Planned until its phase starts.
- Platforms: `Win` = Windows 11 x64, `Mac` = macOS Apple Silicon, `Server` = Go sync server (Docker on mini PC), `Linux` = post-1.0.
- When requirements.md adds an ID, add a row here in the same section. Regenerate-check: every `**AREA-NNN**` in requirements.md must appear exactly once in this file.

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
- [16.4 Safe Browsing (malware/phishing protection)](#164-safe-browsing-malwarephishing-protection) (3)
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
- [22.2 Themes](#222-themes) (12)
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
- [Withdrawn / Deferred](#withdrawn--deferred)

## 4. Target Platforms

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| PLT-001 | P0 | Run on Windows 11 x64 | In Progress | Win | — | Phase 1: shell builds and runs on Windows 11 (2026-11-21) |
| PLT-002 | P0 | Run on macOS Apple Silicon | In Progress | Mac | — | Phase 1: macOS code + CMake written from CEF sample; not yet compiled on a Mac |
| PLT-004 | P0 | Minimum macOS version policy | Planned | Mac | — |  |
| PLT-006 | P0 | Per-user Windows install, no admin | Planned | Win | — |  |
| PLT-007 | P0 | Full HiDPI / per-monitor DPI support | Planned | Win, Mac | — |  |
| PLT-008 | P0 | Platform layer behind interfaces, stubs | In Progress | Win, Mac | — | Phase 1: app/platform/{win,mac} for paths; more interfaces as features land |
| PLT-010 | P3 | Linux x64 post-1.0 target | Planned | Linux | — | Post-1.0; CI compile check after Phase 2 |
| PLT-009 | P0 | Sync server Docker images amd64/arm64 | Planned | Server | — |  |

## 5.2 Architecture Requirements

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| ARC-001 | P0 | Embed Chromium via CEF stable branch | In Progress | Win, Mac | — | Phase 1: CEF 158.0.3 (Chromium 158.0.8127.18) pinned; runs on Windows |
| ARC-002 | P0 | Preserve Chromium multi-process model | In Progress | Win, Mac | — | Phase 1 (Win): 7 processes at idle — browser, GPU, network, storage, renderers |
| ARC-003 | P0 | Browser UI separated from web content | In Progress | Win, Mac | — | Phase 1 (Win): sidebar in its own BrowserView, tabs in separate views |
| ARC-004 | P0 | veyra:// scheme, bundled resources only | In Progress | Win, Mac | — | Phase 1 (Win): veyra://ui served from resources/ui, path allow-list, CSP header |
| ARC-005 | P0 | Typed, validated UI message bridge | In Progress | Win, Mac | — | Phase 1 (Win): cefQuery JSON bridge; browser side checks UI browser + origin + size |
| ARC-006 | P0 | Single command registry for all actions | Planned | Win, Mac | — |  |
| ARC-007 | P0 | Veyra HTTP via Chromium network stack | Planned | Win, Mac | — |  |
| ARC-008 | P0 | Per-profile request context; in-memory private | Planned | Win, Mac | — |  |
| ARC-009 | P0 | No blocking work on UI thread | Planned | Win, Mac | — |  |
| ARC-010 | P1 | Feature flags in veyra://experiments | Planned | Win, Mac | — |  |
| ARC-011 | P0 | Services behind interfaces, testable without CEF | Planned | Win, Mac | — |  |
| ARC-012 | P0 | Injectable monotonic and wall clocks | Planned | Win, Mac | — |  |

## 5.4 Data Storage Layout

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| ARC-020 | P0 | SQLite WAL, schema versions, migrations | Planned | Win, Mac | — |  |
| ARC-021 | P0 | Avoid duplicate Chromium history/bookmark storage | Planned | Win, Mac | — | Phase 1: evaluate in ADR-002 |
| ARC-022 | P0 | Secrets never stored in plaintext | Planned | Win, Mac | — |  |

## 6.1 Toolchain

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| BLD-001 | P0 | C++20; Objective-C++ only in mac | In Progress | Win, Mac | — | Phase 1: C++20 via CEF toolchain flags |
| BLD-002 | P0 | CMake + Ninja with presets | In Progress | Win, Mac | — | Phase 1: CMakePresets.json (win-x64-*, mac-arm64-*), tools/build.ps1 |
| BLD-003 | P0 | Compilers: MSVC/clang-cl, Apple Clang | In Progress | Win, Mac | — | Phase 1: Windows verified with MSVC 14.51 (VS Build Tools 2026) |
| BLD-004 | P0 | Pinned CEF with SHA-256 verification | In Progress | Win, Mac | — | Phase 1: cmake/cef_version.cmake + FetchCEF.cmake (SHA-256), Windows verified |
| BLD-005 | P0 | Pinned C++ dependency management | Planned | Win, Mac | — | Phase 1: decide in ADR-009 |
| BLD-006 | P0 | Warnings as errors; clang-format/tidy | Planned | Win, Mac | — | Phase 1: configs committed |
| BLD-007 | P0 | Release hardening (ASLR, CFG, Hardened Runtime) | Planned | Win, Mac | — |  |
| BLD-008 | P1 | ASan/UBSan test runs nightly | Planned | Win, Mac | — |  |
| BLD-009 | P1 | Incremental debug build under 60 s | Planned | Win, Mac | — |  |
| BLD-010 | P2 | Scripted CEF/Chromium source build | Planned | Win, Mac | — |  |
| BLD-011 | P0 | WebUI: TypeScript + Vite, bundled | Planned | Win, Mac | — | Phase 1: only if WebUI prototype proceeds (ADR-001/007) |

## 7.1 Windows

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| WIN-001 | P0 | Multiple windows per profile | In Progress | Win, Mac | — | Phase 1 (Win): one window; multi-window not built |
| WIN-002 | P0 | Custom title bar, native caption controls | Planned | Win, Mac | — |  |
| WIN-003 | P0 | Snap Layouts and Aero Snap | Planned | Win | — |  |
| WIN-004 | P0 | Remember and restore window placement | Planned | Win, Mac | — |  |
| WIN-005 | P0 | Full-screen mode with auto-hide toolbar | Planned | Win, Mac | — |  |
| WIN-006 | P1 | Native full screen per OS | Planned | Win, Mac | — |  |
| WIN-007 | P1 | Focus/Zen mode | Planned | Win, Mac | — |  |
| WIN-008 | P1 | Popup windows with read-only origin | Planned | Win, Mac | — |  |
| WIN-009 | P1 | Open site as app window | Planned | Win, Mac | — |  |

## 7.2 Tabs

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| TAB-001 | P0 | Basic tab operations | In Progress | Win, Mac | veyra --veyra-self-test | Win: Chrome-style child-window tabs; open/close/activate/switch via sidebar + Ctrl+T/W/Tab; self-test PASS (open 3, switch, close active, resize) |
| TAB-002 | P0 | Drag tabs between windows | Planned | Win, Mac | — |  |
| TAB-003 | P0 | Reopen closed tabs and windows | Planned | Win, Mac | — |  |
| TAB-004 | P0 | Tab state indicators | Planned | Win, Mac | — |  |
| TAB-005 | P0 | Mute/unmute tab | Planned | Win, Mac | — |  |
| TAB-006 | P0 | Tab context menu | Planned | Win, Mac | — |  |
| TAB-007 | P0 | Tab overflow behavior | Planned | Win, Mac | — |  |
| TAB-008 | P1 | Tab hover cards | Planned | Win, Mac | — |  |
| TAB-009 | P0 | Tab search across windows | Planned | Win, Mac | — |  |
| TAB-010 | P1 | New tab position setting | Planned | Win, Mac | — |  |
| TAB-011 | P1 | Multi-select tabs | Planned | Win, Mac | — |  |
| TAB-012 | P1 | Duplicate tab detection | Planned | Win, Mac | — |  |
| TAB-013 | P2 | Tab sorting and old-tab cleanup | Planned | Win, Mac | — |  |

## 7.3 Pinned Tabs

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| PIN-001 | P0 | Pin/unpin tabs | Planned | Win, Mac | — |  |
| PIN-002 | P0 | Pinned tabs persist and sync | Planned | Win, Mac | — |  |
| PIN-003 | P1 | Pinned tabs keep their origin | Planned | Win, Mac | — |  |

## 7.4 Tab Groups

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| GRP-001 | P0 | Create named, colored tab groups | Planned | Win, Mac | — |  |
| GRP-002 | P0 | Collapse/expand groups | Planned | Win, Mac | — |  |
| GRP-003 | P0 | Drag tabs and groups | Planned | Win, Mac | — |  |
| GRP-004 | P1 | Saved groups, synced | Planned | Win, Mac | — |  |
| GRP-005 | P1 | Group context menu | Planned | Win, Mac | — |  |
| GRP-006 | P2 | Auto-grouping suggestions | Planned | Win, Mac | — |  |

## 7.5 Vertical Tabs

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| VT-001 | P0 | Vertical tabs on left by default | In Progress | Win, Mac | — | Phase 1 (Win): vertical tab list in left sidebar works |
| VT-002 | P0 | Resizable, collapsible vertical tab panel | Planned | Win, Mac | — |  |
| VT-003 | P0 | Pinned grid and group sections | Planned | Win, Mac | — |  |
| VT-004 | P1 | Reclaim title bar with vertical tabs | Planned | Win, Mac | — |  |
| VT-005 | P3 | Tree-style tabs | Planned | Win, Mac | — |  |

## 7.6 Tab Memory Management (critical for RAM goals)

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| MEM-001 | P0 | Tab discarding with RAM-adaptive timeout | Planned | Win, Mac | — |  |
| MEM-002 | P0 | Never-discard exemptions | Planned | Win, Mac | — |  |
| MEM-003 | P0 | Respond to OS memory pressure | Planned | Win, Mac | — |  |
| MEM-004 | P1 | Sleeping tab visuals and commands | Planned | Win, Mac | — |  |
| MEM-005 | P1 | Background throttling and EcoQoS | Planned | Win, Mac | — |  |
| MEM-006 | P0 | Lazy tab loading on session restore | Planned | Win, Mac | — |  |
| MEM-007 | P1 | veyra://task-manager | Planned | Win, Mac | — |  |

## 7.7 Workspaces & Split View

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| WS-001 | P2 | Split view | Planned | Win, Mac | — |  |
| WS-002 | P2 | Workspaces (Spaces) | Planned | Win, Mac | — |  |
| WS-003 | P3 | Web panels in sidebar | Planned | Win, Mac | — |  |

## 7.8 Page Features

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| PG-001 | P0 | Back/forward/reload/stop/home | Planned | Win, Mac | — | Phase 1: back/forward/reload in prototype |
| PG-002 | P0 | Find in page | Planned | Win, Mac | — |  |
| PG-003 | P0 | Per-site zoom | Planned | Win, Mac | — |  |
| PG-004 | P0 | Print preview and Save as PDF | In Progress | Win, Mac | — | Win: Chrome print preview appears in a Chrome-style tab (spike); not yet exercised in Veyra itself |
| PG-005 | P0 | Save page, view source, DevTools | In Progress | Win, Mac | veyra --veyra-self-test | Win: DevTools opens for the active tab (F12 / Ctrl+Shift+I; self-test PASS). Save page / view source not built |
| PG-006 | P1 | Reader mode | Planned | Win, Mac | — |  |
| PG-007 | P1 | Screenshot tool | Planned | Win, Mac | — |  |
| PG-008 | P1 | Picture-in-Picture button | Planned | Win, Mac | — |  |
| PG-009 | P1 | Copy link to highlight / clean link | Planned | Win, Mac | — |  |
| PG-010 | P1 | Page info / site panel | Planned | Win, Mac | — |  |
| PG-011 | P2 | Caret browsing and read aloud | Planned | Win, Mac | — |  |
| PG-012 | P2 | QR code for page URL | Planned | Win, Mac | — |  |

## 7.9 Context Menus

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| CTX-001 | P0 | Standard context menus | Planned | Win, Mac | — |  |
| CTX-002 | P0 | OS-native spell-check suggestions | Planned | Win, Mac | — |  |
| CTX-003 | P1 | AI and translate selection actions | Planned | Win, Mac | — |  |
| CTX-004 | P1 | Themed, keyboard-navigable context menus | Planned | Win, Mac | — |  |

## 7.10 Drag & Drop

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| DND-001 | P0 | Drag links, files and images | Planned | Win, Mac | — |  |
| DND-002 | P0 | File drop uploads into pages | Planned | Win, Mac | — |  |
| DND-003 | P1 | Drag URLs to bookmark | Planned | Win, Mac | — |  |

## 8. Address Bar (Omnibox) & Search

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| OMN-001 | P0 | Unified address/search field | In Progress | Win, Mac | — | Phase 1 (Win): address field navigates or searches; no suggestions yet |
| OMN-002 | P0 | Inline URL autocomplete | Planned | Win, Mac | — |  |
| OMN-003 | P0 | Grouped suggestion dropdown | Planned | Win, Mac | — |  |
| OMN-004 | P0 | Local suggestions within 30 ms | Planned | Win, Mac | — |  |
| OMN-005 | P0 | Search engines; Brave default | In Progress | Win, Mac | unit (url_input_test) | Phase 1: Brave Search default template; engine list not built |
| OMN-006 | P0 | Keyword search shortcuts | Planned | Win, Mac | — |  |
| OMN-007 | P0 | Disable suggestions; off in private | Planned | Win, Mac | — |  |
| OMN-008 | P0 | URL security display, IDN protection | Planned | Win, Mac | — |  |
| OMN-009 | P0 | Delete history suggestions | Planned | Win, Mac | — |  |
| OMN-010 | P1 | Local quick answers | Planned | Win, Mac | — |  |
| OMN-011 | P1 | Commands from the omnibox | Planned | Win, Mac | — |  |
| OMN-012 | P1 | Explicit Ask AI entry | Planned | Win, Mac | — |  |
| OMN-013 | P1 | Omnibox status chips | Planned | Win, Mac | — |  |
| OMN-014 | P2 | Intranet/localhost typo correction | Planned | Win, Mac | — |  |
| OMN-015 | P0 | Local hosts always navigate | In Progress | Win, Mac | unit (url_input_test) | Phase 1: app/core/url_input.cc, unit tests pass on Windows |

## 9. New Tab Page & Startup

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| NTP-001 | P0 | Fast local New Tab Page | Planned | Win, Mac | — |  |
| NTP-002 | P0 | Omnibox focused on new tab | Planned | Win, Mac | — |  |
| NTP-003 | P1 | Three selectable NTP styles | Planned | Win, Mac | — |  |
| NTP-004 | P1 | Optional local NTP widgets | Planned | Win, Mac | — |  |
| NTP-005 | P2 | Custom URL as NTP | Planned | Win, Mac | — |  |
| STR-001 | P0 | Startup options; clean NTP default | Planned | Win, Mac | — |  |
| STR-002 | P0 | Continue where you left off | Planned | Win, Mac | — |  |

## 10.1 Bookmarks

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| BMK-001 | P0 | Add/edit/remove bookmarks | Planned | Win, Mac | — |  |
| BMK-002 | P0 | Folders and bookmarks bar | Planned | Win, Mac | — |  |
| BMK-003 | P0 | Bookmark manager page | Planned | Win, Mac | — |  |
| BMK-004 | P0 | Bookmark import/export | Planned | Win, Mac | — |  |
| BMK-005 | P0 | Stable GUIDs; recently deleted area | Planned | Win, Mac | — |  |
| BMK-006 | P1 | Bookmark all tabs / open folder | Planned | Win, Mac | — |  |
| BMK-007 | P1 | Bookmarks sidebar panel | Planned | Win, Mac | — |  |
| BMK-008 | P2 | Tags, notes, dead-link finder | Planned | Win, Mac | — |  |

## 10.2 History

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| HIS-001 | P0 | Record visits in SQLite | Planned | Win, Mac | — |  |
| HIS-002 | P0 | History page with search/delete | Planned | Win, Mac | — |  |
| HIS-003 | P0 | Clear browsing data dialog | Planned | Win, Mac | — |  |
| HIS-004 | P0 | History retention and pruning | Planned | Win, Mac | — |  |
| HIS-005 | P1 | Instant FTS5 history search | Planned | Win, Mac | — |  |
| HIS-006 | P2 | Opt-in local page-content index | Planned | Win, Mac | — |  |
| HIS-007 | P0 | No history in private; exclusions | Planned | Win, Mac | — |  |

## 10.3 Downloads

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| DL-001 | P0 | Download manager | In Progress | Win, Mac | — | Phase 1: downloads save to Downloads without UI (OnBeforeDownload); manager UI not built |
| DL-002 | P0 | Download settings | Planned | Win, Mac | — |  |
| DL-003 | P0 | Mark-of-the-Web / quarantine on downloads | In Progress | Win, Mac | — | Phase 1 (Win): MOTW ZoneId=3 + HostUrl verified on an internet download; macOS quarantine pending |
| DL-004 | P0 | Dangerous download warnings | Planned | Win, Mac | — |  |
| DL-005 | P1 | Download bubble and panel | Planned | Win, Mac | — |  |
| DL-006 | P1 | Taskbar/Dock download progress | Planned | Win, Mac | — |  |
| DL-007 | P1 | Optional Safe Browsing download checks | Planned | Win, Mac | — |  |

## 10.4 Reading List

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| RL-001 | P1 | Reading list | Planned | Win, Mac | — |  |
| RL-002 | P1 | Reading list sync | Planned | Win, Mac | — |  |
| RL-003 | P2 | Offline reading list copies | Planned | Win, Mac | — |  |

## 11.1 Profiles

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| PRF-001 | P0 | Fully isolated multiple profiles | Planned | Win, Mac | — |  |
| PRF-002 | P0 | Profile picker and switcher | Planned | Win, Mac | — |  |
| PRF-003 | P0 | Profile name, avatar, accent | Planned | Win, Mac | — |  |
| PRF-004 | P1 | Per-profile taskbar/Dock identity | Planned | Win, Mac | — |  |
| PRF-005 | P1 | Open link in another profile | Planned | Win, Mac | — |  |
| PRF-006 | P1 | Guest window | Planned | Win, Mac | — |  |
| PRF-007 | P1 | Delete profile with full removal | Planned | Win, Mac | — |  |
| PRF-008 | P2 | Per-site profile routing rules | Planned | Win, Mac | — |  |
| PRF-009 | P3 | Container tabs | Planned | Win, Mac | — |  |

## 11.2 Private Browsing

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| INC-001 | P0 | Private windows: in-memory, no disk writes | Planned | Win, Mac | — |  |
| INC-002 | P0 | Destroy private data on last close | Planned | Win, Mac | — |  |
| INC-003 | P0 | Distinct, non-overridable private styling | Planned | Win, Mac | — |  |
| INC-004 | P0 | Extensions off in private by default | Planned | Win, Mac | — |  |
| INC-005 | P0 | Private: no suggestions, AI, sync | Planned | Win, Mac | — |  |
| INC-006 | P1 | Private downloads removed from list | Planned | Win, Mac | — |  |
| INC-007 | P1 | Third-party cookies blocked in private | Planned | Win, Mac | — |  |
| INC-008 | P2 | OS-auth lock for private windows | Planned | Win, Mac | — |  |

## 12. Session Restoration & Crash Recovery

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| SES-001 | P0 | Continuous debounced session saving | Planned | Win, Mac | — |  |
| SES-002 | P0 | Atomic session writes, 3 snapshots | Planned | Win, Mac | — |  |
| SES-003 | P0 | Restore after unclean exit | Planned | Win, Mac | — |  |
| SES-004 | P0 | Renderer crash page | Planned | Win, Mac | — |  |
| SES-005 | P0 | GPU process crash handling | Planned | Win, Mac | — |  |
| SES-006 | P0 | Hung page dialog | Planned | Win, Mac | — |  |
| SES-007 | P1 | Crash-loop Safe Mode | Planned | Win, Mac | — |  |
| SES-008 | P1 | Form data restoration | Planned | Win, Mac | — |  |
| SES-009 | P1 | Named saved sessions | Planned | Win, Mac | — |  |
| SES-010 | P0 | Local crash dumps, opt-in upload | Planned | Win, Mac | — |  |

## 13. PDF, Media, Codecs & DRM

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| MED-001 | P0 | Built-in PDF viewer | In Progress | Win, Mac | — | Phase 1 (Win, Alloy): PDF viewer opens remote PDFs with full toolbar (manual check) |
| MED-002 | P0 | Open codecs, hardware decode | Planned | Win, Mac | — |  |
| MED-003 | P1 | Proprietary codecs via custom CEF build | Planned | Win, Mac | — | Phase 6 (ADR-006); see KNOWN_GAPS |
| MED-004 | P2 | Widevine DRM (likely Blocked) | Planned | Win, Mac | — | Expected Blocked (VMP); see KNOWN_GAPS |
| MED-005 | P0 | Autoplay policy | Planned | Win, Mac | — |  |
| MED-006 | P1 | Global media controls and OS integration | Planned | Win, Mac | — |  |
| MED-007 | P1 | WebRTC, camera, mic, screen share | Planned | Win, Mac | — |  |
| MED-008 | P1 | Picture-in-Picture incl. Document PiP | Planned | Win, Mac | — |  |
| MED-009 | P2 | Open PDFs externally option | Planned | Win, Mac | — |  |

## 13.1 Ambient Sounds & Music Player

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| AMB-001 | P1 | Page-independent ambient/music player | Planned | Win, Mac | — |  |
| AMB-002 | P1 | Sidebar footer button and mini-player | Planned | Win, Mac | — |  |
| AMB-003 | P1 | Bundled offline CC0 ambient library | Planned | Win, Mac | — |  |
| AMB-004 | P1 | Multi-sound mixer and presets | Planned | Win, Mac | — |  |
| AMB-005 | P1 | Local music playback | Planned | Win, Mac | — |  |
| AMB-006 | P2 | Internet radio streams | Planned | Win, Mac | — |  |
| AMB-007 | P1 | Sleep/focus timer with fades | Planned | Win, Mac | — |  |
| AMB-008 | P1 | Auto-ducking for web audio | Planned | Win, Mac | — |  |
| AMB-009 | P1 | OS media controls integration | Planned | Win, Mac | — |  |
| AMB-010 | P1 | Native low-memory playback budget | Planned | Win, Mac | — |  |
| AMB-011 | P1 | Player settings and mixes sync | Planned | Win, Mac | — |  |
| AMB-012 | P1 | Player makes no network requests | Planned | Win, Mac | — |  |
| AMB-013 | P2 | Animated level indicator | Planned | Win, Mac | — |  |

## 14. Extensions

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| EXT-001 | P1 | Chrome MV3 extension support | In Progress | Win, Mac | manual (UI Automation) | Win: Bitwarden installed from the Chrome Web Store and persists; see docs/EXTENSIONS_COMPAT.md |
| EXT-002 | P1 | veyra://extensions management page | In Progress | Win, Mac | — | Win: installed list read from the profile (Secure Preferences + manifests); management = chrome://extensions via the puzzle button |
| EXT-003 | P1 | Extension actions in Veyra toolbar | In Progress | Win, Mac | manual (UI Automation) | Win: sidebar row under the address field opens action popups (380x600). Limitation: popups can't fully act on the active tab (background-service queries, no activeTab grant) — see docs/EXTENSIONS_COMPAT.md |
| EXT-004 | P1 | Extension permission warnings | In Progress | Win, Mac | — | Win: Chrome install prompt lists permissions (shown as its own dialog window) |
| EXT-005 | P1 | Compat list; must-have set tested | In Progress | Win, Mac | manual (UI Automation) | Bitwarden, Dark Reader, Google Translate install and open their popups; popups can't see the active tab (open issue) — docs/EXTENSIONS_COMPAT.md |
| EXT-009 | P1 | Extension pop-ups positioned correctly | Planned | Win, Mac | — |  |
| EXT-010 | P0 | Never load other browsers' external extensions | In Progress | Win, Mac | manual | Phase 1 (Win): `--disable-default-apps` skips the external providers (registry + external JSON). The `external_registry_loader_win.cc` "Missing value path" log line is gone and the PDF viewer still works. Mac not checked; no automated test yet |
| EXT-006 | P1 | Extension auto-updates | Planned | Win, Mac | — |  |
| EXT-007 | P1 | No extra extension privileges | Planned | Win, Mac | — |  |
| EXT-008 | — | Note: MV2 unavailable upstream | Planned | Win, Mac | — | Informational note, not a deliverable |

## 15.1 Security Invariants (non-negotiable, tested on every build)

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| SEC-001 | P0 | Sandbox always enabled | In Progress | Win, Mac | tests/security/check_sandbox.ps1 | Phase 1 (Win): automated token check passes (renderers Untrusted, GPU Low); network service Medium = WARN; CI step non-blocking |
| SEC-002 | P0 | Site isolation always enabled | In Progress | Win, Mac | — | Phase 1 (Win): chrome://process-internals shows Site Per Process (manual); CI check to add |
| SEC-003 | P0 | No dangerous switches in release | In Progress | Win, Mac | tests/security/scan_forbidden_switches.ps1 + check_sandbox.ps1 | Phase 1: static scan + runtime command-line check pass; scan runs in CI |
| SEC-004 | P0 | Chromium certificate verification only | Planned | Win, Mac | — |  |
| SEC-005 | P0 | Chromium-style certificate interstitials | In Progress | Win, Mac | tests/unit/error_pages_test.cc; manual | Win: OnCertificateError is not overridden; Veyra's error pages skip every certificate/pinning error, so Chromium's interstitial stays (verified with self-signed.badssl.com). HSTS no-bypass not yet verified |
| SEC-006 | P0 | Web/extensions cannot reach Veyra internals | Planned | Win, Mac | — |  |
| SEC-007 | P0 | Strict CSP on internal pages | Planned | Win, Mac | — |  |
| SEC-008 | P0 | No remote code execution paths | Planned | Win, Mac | — |  |
| SEC-009 | P0 | Untrusted handling of all IPC messages | Planned | Win, Mac | — |  |

## 15.2 Secure Navigation & Web Security

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| SEC-020 | P0 | HTTPS-First, optional HTTPS-Only | In Progress | Win, Mac | unit (url_input_test) | Phase 1: typed public hosts default to https:// (unit tested); HTTPS-First fallback not built |
| SEC-021 | P0 | Mixed content blocking | Planned | Win, Mac | — |  |
| SEC-022 | P0 | Configurable DNS-over-HTTPS | Planned | Win, Mac | — |  |
| SEC-023 | P0 | Pop-up blocking with exceptions | Planned | Win, Mac | — |  |
| SEC-024 | P0 | External protocol handler prompts | Planned | Win, Mac | — |  |
| SEC-025 | P0 | file:// access restrictions | Planned | Win, Mac | — |  |
| SEC-026 | P1 | Address bar anti-spoofing | Planned | Win, Mac | — |  |
| SEC-027 | P1 | Private Network Access protections | Planned | Win, Mac | — |  |

## 15.3 Per-Site Permissions & Cookie Controls

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| PERM-001 | P0 | Permission prompts for all capabilities | In Progress | Win, Mac | — | Win: Chrome-style tabs show Chrome permission bubbles (separate top-level popup window); Alloy fallback auto-denies |
| PERM-002 | P0 | Omnibox-anchored, origin-showing prompts | In Progress | Win, Mac | — | Win: Chrome bubble shows origin; anchored at tab area top-left, not at Veyra address field yet |
| PERM-003 | P0 | Per-site settings page | Planned | Win, Mac | — |  |
| PERM-004 | P1 | Quiet notification prompts | Planned | Win, Mac | — |  |
| PERM-005 | P1 | Auto-revoke unused permissions | Planned | Win, Mac | — |  |
| PERM-006 | P0 | Third-party cookie blocking and controls | Planned | Win, Mac | — |  |
| PERM-007 | P0 | Cookie and site data viewer | Planned | Win, Mac | — |  |
| PERM-008 | P1 | OS privacy permission guidance (TCC) | Planned | Win, Mac | — |  |

## 15.5 Secure Development

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| SEC-040 | P1 | libFuzzer fuzz targets | Planned | Win, Mac | — |  |
| SEC-041 | P1 | SBOM per release | Planned | Win, Mac | — |  |
| SEC-042 | P0 | Security checklist on sensitive PRs | Planned | Win, Mac | — |  |
| SEC-043 | P0 | Chromium security update SLA | Planned | Win, Mac | — |  |
| SEC-044 | P1 | Dependency vulnerability monitoring | Planned | Win, Mac | — |  |

## 16.1 No Telemetry & Minimal Outbound Traffic

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| PRIV-001 | P0 | No analytics or telemetry | Planned | Win, Mac | — |  |
| PRIV-002 | P0 | Outbound endpoint register maintained | Planned | Win, Mac | — |  |
| PRIV-003 | P0 | Automated idle-traffic privacy test | In Progress | Win, Mac | tests/privacy/netlog_idle.ps1 | Phase 1 (Win): NetLog idle capture works. Idle phase PASSES at 120 s and 600 s. NTP/settings steps not done; not in CI yet |
| PRIV-004 | P0 | Disable/replace Google background services | In Progress | Win, Mac | tests/privacy/netlog_idle.ps1 | Phase 1 (Win): component updater, component downloads, network time, AI-Mode eligibility (folae) and search-engine preconnect disabled; no idle Google contacts left. Autofill server query (content-autofill.googleapis.com) still sent on page loads |

## 16.2 Anti-Tracking

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| PRIV-010 | P0 | Block third-party cookies; partitioning | Planned | Win, Mac | — |  |
| PRIV-011 | P0 | Network-level tracker blocking | Planned | Win, Mac | — |  |
| PRIV-012 | P0 | Strip tracking URL parameters | Planned | Win, Mac | — |  |
| PRIV-013 | P0 | Send Global Privacy Control | Planned | Win, Mac | — |  |
| PRIV-014 | P0 | Strict referrer policy default | Planned | Win, Mac | — |  |
| PRIV-015 | P0 | WebRTC local IP protection | Planned | Win, Mac | — |  |
| PRIV-016 | P1 | Bounce-tracking mitigation | Planned | Win, Mac | — |  |
| PRIV-017 | P1 | Cookie-banner auto-reject/hide | Planned | Win, Mac | — |  |
| PRIV-018 | P2 | Non-breaking fingerprinting mitigations | Planned | Win, Mac | — |  |
| PRIV-019 | P1 | Local privacy report | Planned | Win, Mac | — |  |
| PRIV-020 | P1 | Forget this site | Planned | Win, Mac | — |  |

## 16.3 Ad & Tracker Blocking Engine (Shields)

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| SHLD-001 | P0 | Built-in EasyList/uBO-syntax blocker | Planned | Win, Mac | — |  |
| SHLD-002 | P0 | Default filter lists | Planned | Win, Mac | — |  |
| SHLD-003 | P0 | Automatic list updates, bundled snapshot | Planned | Win, Mac | — |  |
| SHLD-004 | P0 | Per-site Shields toggle | Planned | Win, Mac | — |  |
| SHLD-005 | P0 | Blocking levels; Standard default | Planned | Win, Mac | — |  |
| SHLD-011 | P0 | Custom allowlist and blocklist | Planned | Win, Mac | — |  |
| SHLD-006 | P1 | Scriptlet injection | Planned | Win, Mac | — |  |
| SHLD-007 | P1 | Custom rules editor, element picker | Planned | Win, Mac | — |  |
| SHLD-008 | P0 | Shields latency and memory budget | Planned | Win, Mac | — |  |
| SHLD-009 | P1 | Measure request interception overhead | Planned | Win, Mac | — | Phase 1: measure interception overhead (ADR-005) |
| SHLD-010 | P1 | Shields exceptions and rules sync | Planned | Win, Mac | — |  |

## 16.4 Safe Browsing (malware/phishing protection)

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| SAFE-001 | P1 | Optional local-list Safe Browsing | Planned | Win, Mac | — | Renamed from SB-001 (2026-11-21) |
| SAFE-002 | P1 | Safe Browsing first-run choice | Planned | Win, Mac | — |  |
| SAFE-003 | P1 | Malware/phishing interstitials | Planned | Win, Mac | — |  |

## 17. Passwords, Passkeys & Autofill

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| PWD-001 | P1 | Password manager extensions work | Planned | Win, Mac | — |  |
| PWD-002 | P2 | Built-in password manager | Planned | Win, Mac | — |  |
| PWD-003 | P2 | Keystore vault, OS re-auth | Planned | Win, Mac | — |  |
| PWD-004 | P2 | Separate password sync keys | Planned | Win, Mac | — |  |
| PWD-005 | P2 | CSV password import/export | Planned | Win, Mac | — |  |
| PWD-006 | P2 | Password health checks | Planned | Win, Mac | — |  |
| PWD-007 | P1 | WebAuthn / passkeys | Planned | Win, Mac | — | macOS platform passkeys Experimental; see KNOWN_GAPS |
| PWD-008 | P2 | Address autofill | Planned | Win, Mac | — |  |
| PWD-009 | P3 | Payment card autofill | Planned | Win, Mac | — |  |
| PWD-010 | P1 | External TOTP/passkeys unaffected | Planned | Win, Mac | — |  |

## 18.3 Sync Requirements

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| SYNC-001 | P0 | Optional per-profile, per-type sync | Planned | Win, Mac | — |  |
| SYNC-002 | P0 | Local-first outbox, async upload | Planned | Win, Mac | — |  |
| SYNC-003 | P0 | Push notifications, polling fallback | Planned | Win, Mac | — |  |
| SYNC-004 | P0 | Sync latency targets | Planned | Win, Mac | — |  |
| SYNC-005 | P0 | Initial sync within 60 s | Planned | Win, Mac | — |  |
| SYNC-006 | P0 | Incremental sync by sequence number | Planned | Win, Mac | — |  |
| SYNC-007 | P0 | Idempotent uploads | Planned | Win, Mac | — |  |
| SYNC-008 | P0 | Hybrid Logical Clock timestamps | Planned | Win, Mac | — |  |
| SYNC-009 | P0 | Sync status UI | Planned | Win, Mac | — |  |
| SYNC-010 | P0 | veyra://sync-internals diagnostics | Planned | Win, Mac | — |  |
| SYNC-011 | P1 | Tabs from other devices | Planned | Win, Mac | — |  |
| SYNC-012 | P1 | Send tab to device | Planned | Win, Mac | — |  |
| SYNC-013 | P1 | Batched, compressed, padded payloads | Planned | Win, Mac | — |  |
| SYNC-014 | P1 | Respect metered / Low Data Mode | Planned | Win, Mac | — |  |
| SYNC-015 | P1 | Separate synced history retention | Planned | Win, Mac | — |  |

## 18.4 End-to-End Encryption

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| SYNC-020 | P0 | XChaCha20-Poly1305 client encryption | Planned | Win, Mac | — |  |
| SYNC-021 | P0 | Account Root Key hierarchy | Planned | Win, Mac | — |  |
| SYNC-022 | P0 | ARK protection and recovery passphrase | Planned | Win, Mac | — |  |
| SYNC-023 | P0 | AAD binds ciphertext to record | Planned | Win, Mac | — |  |
| SYNC-024 | P0 | Keyed-hash record IDs | Planned | Win, Mac | — |  |
| SYNC-025 | P0 | Device enrollment by pairing | Planned | Win, Mac | — |  |
| SYNC-026 | P0 | Ed25519 device auth, short-lived tokens | Planned | Win, Mac | — |  |
| SYNC-027 | P0 | Device revocation and key rotation | Planned | Win, Mac | — |  |
| SYNC-028 | P1 | Rollback/withholding detection | Planned | Win, Mac | — |  |
| SYNC-029 | P0 | Recovery kit at setup | Planned | Win, Mac | — |  |
| SYNC-030 | P1 | Isolated crypto module with vectors | Planned | Win, Mac | — |  |

## 18.5 Offline Operation, Conflicts & Recovery

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| SYNC-040 | P0 | Full offline operation with outbox | Planned | Win, Mac | — |  |
| SYNC-041 | P0 | Automatic deterministic conflict resolution | Planned | Win, Mac | — |  |
| SYNC-042 | P0 | Bookmark conflict rules | Planned | Win, Mac | — |  |
| SYNC-043 | P0 | History merge and tombstone rules | Planned | Win, Mac | — |  |
| SYNC-044 | P0 | Conflict log | Planned | Win, Mac | — |  |
| SYNC-045 | P1 | Bookmark snapshot restore | Planned | Win, Mac | — |  |
| SYNC-046 | P1 | Reset sync | Planned | Win, Mac | — |  |
| SYNC-047 | P0 | Schema evolution and version negotiation | Planned | Win, Mac | — |  |
| SYNC-048 | P0 | Tombstone retention 90 days | Planned | Win, Mac | — |  |
| SYNC-049 | P0 | Deterministic sync simulation tests | Planned | Win, Mac | — |  |

## 19.1 Deployment

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| SRV-001 | P0 | Docker image + compose | Planned | Server | — |  |
| SRV-002 | P0 | Persistent named volume, restart-safe | Planned | Server | — |  |
| SRV-003 | P0 | Encrypted transport over Tailscale | Planned | Server | — |  |
| SRV-004 | P1 | Optional sync server pinning | Planned | Win, Mac | — |  |
| SRV-005 | P0 | Server idle resource budget | Planned | Server | — |  |
| SRV-006 | P0 | Health endpoint, privacy-safe logs | Planned | Server | — |  |
| SRV-007 | P0 | Admin CLI inside container | Planned | Server | — |  |

## 19.2 Server Behavior

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| SRV-010 | P0 | Zero-knowledge ciphertext storage | Planned | Server | — |  |
| SRV-011 | P0 | Versioned /v1 sync API | Planned | Server | — |  |
| SRV-012 | P0 | Optimistic concurrency, client-side merge | Planned | Server | — |  |
| SRV-013 | P0 | Rate limits, validation, auth lockout | Planned | Server | — |  |
| SRV-014 | P0 | Nightly backups with tested restore | Planned | Server | — |  |
| SRV-015 | P0 | Automatic versioned DB migrations | Planned | Server | — |  |
| SRV-016 | P1 | Compaction of versions and tombstones | Planned | Server | — |  |
| SRV-017 | P2 | Optional crash/update/filter hosting | Planned | Server | — |  |
| SRV-018 | P0 | Go + SQLite server stack | Planned | Server | — | Decided (ADR-003) |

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
| TRN-001 | P1 | Local language detection and offer | Planned | Win, Mac | — |  |
| TRN-002 | P1 | Selectable translation engines with fallback | Planned | Win, Mac | — |  |
| TRN-003 | P1 | Translation configurations; Arabic target | Planned | Win, Mac | — |  |
| TRN-004 | P1 | Viewport-first fast translation | Planned | Win, Mac | — |  |
| TRN-005 | P1 | DOM-preserving translation, show original | Planned | Win, Mac | — |  |
| TRN-006 | P1 | Quick translate selection | Planned | Win, Mac | — |  |
| TRN-007 | P1 | Per-session translation cache | Planned | Win, Mac | — |  |
| TRN-008 | P2 | Translate input text | Planned | Win, Mac | — |  |
| TRN-009 | P2 | Local model download management | Planned | Win, Mac | — |  |
| TRN-010 | P1 | Private windows use local engine | Planned | Win, Mac | — |  |
| TRN-011 | P1 | RTL rendering after translation | Planned | Win, Mac | — |  |

## 22.1 Design Language

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| UI-001 | P0 | Minimal chrome height | Planned | Win, Mac | — |  |
| UI-002 | P0 | Design token system | Planned | Win, Mac | — |  |
| UI-003 | P0 | System UI fonts, shared type scale | Planned | Win, Mac | — |  |
| UI-004 | P0 | Single consistent icon set | Planned | Win, Mac | — |  |
| UI-005 | P0 | Clear visual hierarchy and states | Planned | Win, Mac | — |  |
| UI-006 | P0 | Consistent Windows/macOS experience | Planned | Win, Mac | — |  |
| UI-007 | P1 | Mica/Acrylic/vibrancy with fallback | Planned | Win, Mac | — |  |
| UI-008 | P1 | Density options; Compact default | Planned | Win, Mac | — |  |
| UI-009 | P0 | Designed empty/loading/error states | Planned | Win, Mac | — |  |

## 22.2 Themes

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| THM-001 | P0 | Light/Dark/System themes, System default | Planned | Win, Mac | — |  |
| THM-011 | P0 | Indigo/Iris default accent | Planned | Win, Mac | — |  |
| THM-012 | P0 | App icons generated from branding SVGs | In Progress | Win | — | Phase 1 (Win): Fold icon embedded in veyra.exe (tools/win/set_exe_icon.cc) + window/taskbar icon at runtime; from PNG exports, not yet generated from SVG in the build; macOS .icns pending |
| THM-002 | P1 | Custom theme palette editor | Planned | Win, Mac | — |  |
| THM-003 | P1 | Palette from single accent (OKLCH) | Planned | Win, Mac | — |  |
| THM-004 | P1 | Follow OS accent color | Planned | Win, Mac | — |  |
| THM-005 | P1 | WCAG AA contrast enforcement | Planned | Win, Mac | — |  |
| THM-006 | P1 | JSON themes, import/export, sync | Planned | Win, Mac | — |  |
| THM-007 | P1 | Six built-in curated themes | Planned | Win, Mac | — |  |
| THM-008 | P2 | Group/workspace accent influence | Planned | Win, Mac | — |  |
| THM-009 | P2 | Force dark mode for web content | Planned | Win, Mac | — |  |
| THM-010 | P0 | Private tint over any theme | Planned | Win, Mac | — |  |

## 22.3 Layout, Toolbar & Sidebar

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| TB-001 | P0 | Default toolbar buttons | Planned | Win, Mac | — |  |
| TB-002 | P1 | Customizable toolbar | Planned | Win, Mac | — |  |
| TB-003 | P1 | Toolbar layouts | Planned | Win, Mac | — |  |
| TB-004 | P0 | Bookmarks bar toggle | Planned | Win, Mac | — |  |
| SB-010 | P0 | Default layout: tabs left, panels right | In Progress | Win | — | Phase 1 shell: left sidebar works on Windows; right panel not built |
| SB-011 | P1 | Customizable sidebars | Planned | Win, Mac | — |  |
| SB-012 | P1 | Sidebar panels via shortcuts/palette | Planned | Win, Mac | — |  |

## 22.4 Keyboard Shortcuts & Command Palette

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| KEY-001 | P0 | Chrome-compatible default shortcuts | Planned | Win, Mac | — |  |
| KEY-002 | P1 | Shortcut customization UI | Planned | Win, Mac | — |  |
| KEY-003 | P0 | Command palette | Planned | Win, Mac | — |  |
| KEY-004 | P1 | Palette prefixes | Planned | Win, Mac | — |  |
| KEY-005 | P1 | Full keyboard operability | Planned | Win, Mac | — |  |
| KEY-006 | P2 | Vim-style navigation mode | Planned | Win, Mac | — |  |
| KEY-007 | P1 | Shortcuts cheat sheet | Planned | Win, Mac | — |  |

## 22.5 Animations & Motion

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| ANI-001 | P1 | Smooth purposeful animations | Planned | Win, Mac | — |  |
| ANI-002 | P1 | Motion tokens, max 300 ms | Planned | Win, Mac | — |  |
| ANI-003 | P0 | Compositor animations at 60 fps | Planned | Win, Mac | — |  |
| ANI-004 | P0 | Respect reduce motion | Planned | Win, Mac | — |  |

## 22.6 Accessibility

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| A11Y-001 | P1 | Screen reader exposure of UI | Planned | Win, Mac | — |  |
| A11Y-002 | P0 | Visible focus indicators | Planned | Win, Mac | — |  |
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
| UI-020 | P0 | Settings apply immediately | Planned | Win, Mac | — |  |
| UI-021 | P1 | Settings import/export | Planned | Win, Mac | — |  |
| UI-022 | P1 | Deep links for every setting | Planned | Win, Mac | — |  |

## 22.9 Notifications, Prompts & Dialogs

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| UI-030 | P0 | OS notification center delivery | Planned | Win, Mac | — |  |
| UI-031 | P0 | Consistent non-blocking toasts | Planned | Win, Mac | — |  |
| UI-032 | P0 | Tab-modal JavaScript dialogs | Planned | Win, Mac | — |  |
| UI-033 | P1 | Do not disturb for notifications | Planned | Win, Mac | — |  |

## 22.10 Error & Interstitial Pages

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| UI-040 | P0 | Themed network error pages | In Progress | Win, Mac | tests/unit/error_pages_test.cc; veyra --veyra-self-test (error-page, error-retry, error-history-*, crashed-page, crashed-retry) | Win: veyra://error replaces Chromium's error page in place (location.replace, so Back/Forward skip the failure); address bar and features keep the failed URL; Retry/Reload/F5 reload it; kinds offline, dns, connection, timeout, ssl, generic + crashed tab page. ERR_ABORTED, cert errors, blocked-by-client/admin, cache-miss keep Chromium behavior. No "diagnostics" action yet. Mac not built |
| UI-041 | P0 | Distinct security interstitials | In Progress | Win, Mac | tests/unit/error_pages_test.cc (cert errors never replaced); manual | Win: Chromium's own certificate interstitial (red, "Back to safety" default, "Advanced" to proceed) is shown unchanged; verified manually 2026-11-22 with https://self-signed.badssl.com/ (expired.badssl.com was reset by the network here). Gap: the sidebar shows a lock for any https URL, also on the interstitial (IsSecureUrl is URL-based) |
| UI-042 | P1 | Offline indicator | In Progress | Win | manual | Win: "Offline" badge in the sidebar footer from NotifyNetworkConnectivityHintChange (network feature, docs/bridge/network.md); online state verified, offline state not yet verified on a disconnected machine. Mac: stub. Cache labelling not built |

## 22.11 Main Menu

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| UI-050 | P0 | Main menu contents | Planned | Win, Mac | — |  |
| UI-051 | P0 | Full macOS menu bar | Planned | Mac | — |  |

## 22.12 Onboarding

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| ONB-001 | P1 | First-run onboarding flow | Planned | Win, Mac | — |  |
| ONB-002 | P0 | Set as default browser flow | Planned | Win, Mac | — |  |
| ONB-003 | P0 | Register URL and file handlers | Planned | Win, Mac | — |  |

## 22.13 Import

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| IMP-001 | P1 | Import bookmarks and history | Planned | Win, Mac | — |  |
| IMP-002 | P1 | Import engines, sessions, passwords | Planned | Win, Mac | — |  |
| IMP-003 | P1 | Non-destructive import with report | Planned | Win, Mac | — |  |

## 23.1 Windows 11

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| OSW-001 | P0 | Live title-bar theme detection | Planned | Win | — |  |
| OSW-002 | P0 | Snap Layouts / Snap Groups | Planned | Win | — |  |
| OSW-003 | P1 | Jump List | Planned | Win | — |  |
| OSW-004 | P1 | Taskbar progress and identity | Planned | Win | — |  |
| OSW-005 | P1 | SMTC integration | Planned | Win | — |  |
| OSW-006 | P0 | Toast notifications with app identity | Planned | Win | — |  |
| OSW-007 | P1 | Windows Hello re-authentication | Planned | Win | — |  |
| OSW-008 | P1 | Respect focus assist, energy, metered | Planned | Win | — |  |
| OSW-009 | P0 | Installer capabilities, clean uninstall | Planned | Win | — |  |
| OSW-010 | P2 | Windows Share UI | Planned | Win | — |  |

## 23.2 macOS

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| OSM-001 | P0 | Native menu bar and Services | Planned | Mac | — |  |
| OSM-002 | P0 | Trackpad gestures | Planned | Mac | — |  |
| OSM-003 | P1 | Dock menu and badge | Planned | Mac | — |  |
| OSM-004 | P1 | Touch ID re-authentication | Planned | Mac | — |  |
| OSM-005 | P1 | Now Playing / media keys | Planned | Mac | — |  |
| OSM-006 | P0 | UserNotifications with app identity | Planned | Mac | — |  |
| OSM-007 | P1 | macOS Share menu | Planned | Mac | — |  |
| OSM-008 | P1 | Respect Low Power/Data, a11y settings | Planned | Mac | — |  |
| OSM-009 | P0 | Hardened Runtime; ad-hoc signing now | Planned | Mac | — | Decided: ad-hoc signing (Q-05) |
| OSM-010 | P2 | Handoff (Experimental) | Planned | Mac | — |  |

## 24.2 Budgets

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| PERF-001 | P0 | Cold start budget | Planned | Win, Mac | — | Phase 1: baseline (docs/PERF_REFERENCE.md) |
| PERF-002 | P0 | Warm start budget | Planned | Win, Mac | — |  |
| PERF-003 | P0 | Startup with 100 restored tabs | Planned | Win, Mac | — |  |
| PERF-004 | P0 | New tab latency | Planned | Win, Mac | — |  |
| PERF-005 | P0 | Tab switch latency | Planned | Win, Mac | — |  |
| PERF-006 | P0 | UI animation frame times | Planned | Win, Mac | — |  |
| PERF-010 | P0 | Memory: 1 window + NTP vs Chrome | Planned | Win, Mac | — | Phase 1: baseline |
| PERF-011 | P0 | Memory: 20-tab corpus vs Chrome | Planned | Win, Mac | — |  |
| PERF-012 | P0 | Browser-process overhead vs cefclient | Planned | Win, Mac | — | Phase 1: baseline vs cefclient |
| PERF-013 | P0 | Browser UI memory overhead | Planned | Win, Mac | — | Phase 1: decides ADR-001 |
| PERF-014 | P0 | Idle CPU and wakeups | Planned | Win, Mac | — |  |
| PERF-015 | P0 | 8 GB Mac memory-pressure test | Planned | Mac | — |  |
| PERF-020 | P0 | Omnibox local suggestion latency | Planned | Win, Mac | — |  |
| PERF-021 | P1 | History search on 200k entries | Planned | Win, Mac | — |  |
| PERF-022 | P0 | Ad-block per-request decision p99 | Planned | Win, Mac | — |  |
| PERF-023 | P0 | Sync outbox write latency | Planned | Win, Mac | — |  |
| PERF-030 | P1 | Benchmarks within 3% of Chrome | Planned | Win, Mac | — |  |
| PERF-031 | P1 | Energy on M2 Mac vs Chrome | Planned | Mac | — |  |
| PERF-032 | P0 | Track app install size | Planned | Win, Mac | — |  |

## 24.3 Efficiency Requirements

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| PERF-040 | P0 | No polling; coalesced timers | Planned | Win, Mac | — |  |
| PERF-041 | P0 | Lazy service initialization | Planned | Win, Mac | — |  |
| PERF-042 | P0 | Size-limited favicon/thumbnail caches | Planned | Win, Mac | — |  |
| PERF-043 | P1 | Automated perf tests in CI | Planned | Win, Mac | — |  |
| PERF-044 | P1 | Memory saver settings | Planned | Win, Mac | — |  |
| PERF-045 | P1 | Hardware acceleration with blocklist | Planned | Win, Mac | — |  |

## 25. Reliability, Data Integrity & Diagnostics

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| REL-001 | P0 | No data loss; durable writes | Planned | Win, Mac | — |  |
| REL-002 | P0 | Periodic SQLite integrity check | Planned | Win, Mac | — |  |
| REL-003 | P0 | Daily local DB backups | Planned | Win, Mac | — |  |
| REL-004 | P0 | Graceful degradation of services | Planned | Win, Mac | — |  |
| REL-005 | P0 | Startup survives unreadable databases | Planned | Win, Mac | — |  |
| REL-006 | P1 | Crash-free sessions at least 99.5% | Planned | Win, Mac | — |  |
| REL-007 | P0 | Redacted, rotated local logging | Planned | Win, Mac | — |  |
| REL-008 | P1 | UI-thread hang watchdog | Planned | Win, Mac | — |  |
| REL-009 | P0 | Disk-full handling | Planned | Win, Mac | — |  |

## 26. Updates & Release Engineering

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| UPD-001 | P0 | Automatic background updates | Planned | Win, Mac | — |  |
| UPD-002 | P0 | Ed25519-signed manifests and packages | Planned | Win, Mac | — |  |
| UPD-003 | P0 | Sparkle 2 / Windows updater | Planned | Win, Mac | — |  |
| UPD-004 | P0 | Atomic updates with rollback | Planned | Win, Mac | — |  |
| UPD-005 | P0 | Update feed on mini PC via Tailscale | Planned | Win, Mac, Server | — | Decided (ADR-004) |
| UPD-006 | P1 | Stable and Dev channels | Planned | Win, Mac | — |  |
| UPD-007 | P0 | Release notes contents | Planned | Win, Mac | — |  |
| UPD-008 | P0 | Versioning scheme | Planned | Win, Mac | — |  |
| UPD-009 | P0 | Scripted reproducible release pipeline | Planned | Win, Mac | — |  |
| UPD-010 | P1 | Unsigned / ad-hoc builds for now | Planned | Win, Mac | — | Decided (Q-05) |
| UPD-011 | P1 | Documented CEF upgrade process | Planned | Win, Mac | — |  |

## 27.2 Test Requirements

| ID | Priority | Short title | Status | Platforms | Tests | Notes |
|---|---|---|---|---|---|---|
| TST-001 | P0 | Automated test per requirement | In Progress | Win, Mac | veyra --veyra-self-test | First integration self-test (tabs); not yet run by ctest/CI |
| TST-002 | P0 | CI on Windows and macOS | In Progress | Win, Mac | — | Phase 1: .github/workflows/windows.yml written, never run (not pushed); macOS deferred |
| TST-003 | P0 | Test-only loopback debugging port | Planned | Win, Mac | — |  |
| TST-004 | P0 | Local test fixtures only | Planned | Win, Mac | — |  |
| TST-005 | P0 | Mock AI/translation providers | Planned | Win, Mac | — |  |
| TST-006 | P0 | Security invariant tests every build | In Progress | Win, Mac | tests/security/* | Phase 1: static scan in CI; runtime sandbox check non-blocking in CI |
| TST-007 | P0 | Privacy tests on relevant PRs | In Progress | Win, Mac | tests/privacy/netlog_idle.ps1 | Phase 1: local/self-hosted only |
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
| LIC-001 | P0 | License compliance and credits page | Planned | Win, Mac | — |  |
| LIC-002 | P0 | No Chrome trademarks | Planned | Win, Mac | — |  |
| LIC-003 | P1 | Proprietary codec patent considerations | Planned | Win, Mac | — |  |
| LIC-004 | P2 | Widevine licensing | Planned | Win, Mac | — |  |
| LIC-005 | P0 | Filter list licensing and attribution | Planned | Win, Mac | — |  |
| LIC-006 | P1 | Verify model/icon/font licenses | Planned | Win, Mac | — |  |
| LIC-007 | P1 | AI provider terms and privacy links | Planned | Win, Mac | — |  |
| LIC-008 | P1 | CC0 ambient sounds, recorded sources | Planned | Win, Mac | — |  |

## Withdrawn / Deferred

Struck IDs in requirements.md. IDs are never reused (requirements 0.2).

| ID | Title | State | Reason |
|---|---|---|---|
| PLT-003 | macOS Intel x64 builds | Deferred | Deferred 2026-11-21: no Intel test hardware; avoid arm64-only assumptions. |
| PLT-005 | Universal 2 / separate Intel bundles | Deferred | Deferred with PLT-003; macOS ships arm64-only. |
