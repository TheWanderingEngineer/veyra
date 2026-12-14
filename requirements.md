# Veyra Browser — Requirements Specification

> **Document version:** 0.3 (Draft — all open questions answered; personalization defaults recorded)
> **Last updated:** 2026-11-21
> **Current phase:** Phase 1 — Foundation Spike (Phase 0 completed 2026-11-21)
> **Implementation status:** Phase 1 spike in progress. Live per-requirement status is tracked in `docs/STATUS.md`; this document defines scope, not progress.
> **Audience:** The developer (sole owner and primary user) and Claude Code (implementation assistant).

---

## Table of Contents

0. [How to Use This Document](#0-how-to-use-this-document)
1. [Current Phase — What We Are Doing Now](#1-current-phase--what-we-are-doing-now)
2. [Product Vision, Principles & Non-Goals](#2-product-vision-principles--non-goals)
3. [User & Usage Scenarios](#3-user--usage-scenarios)
4. [Target Platforms](#4-target-platforms)
5. [Architecture Overview](#5-architecture-overview)
6. [Build, Toolchain & Repository](#6-build-toolchain--repository)
7. [Core Browsing: Windows, Tabs & Page Features](#7-core-browsing-windows-tabs--page-features)
8. [Address Bar (Omnibox) & Search](#8-address-bar-omnibox--search)
9. [New Tab Page & Startup](#9-new-tab-page--startup)
10. [Bookmarks, History, Downloads & Reading List](#10-bookmarks-history-downloads--reading-list)
11. [Profiles & Private Browsing](#11-profiles--private-browsing)
12. [Session Restoration & Crash Recovery](#12-session-restoration--crash-recovery)
13. [PDF, Media, Codecs & DRM](#13-pdf-media-codecs--drm)
14. [Extensions](#14-extensions)
15. [Security](#15-security)
16. [Privacy, Anti-Tracking & Content Blocking (Shields)](#16-privacy-anti-tracking--content-blocking-shields)
17. [Passwords, Passkeys & Autofill](#17-passwords-passkeys--autofill)
18. [Sync — Client](#18-sync--client)
19. [Sync — Self-Hosted Server](#19-sync--self-hosted-server)
20. [Built-in AI Assistant](#20-built-in-ai-assistant)
21. [Translation](#21-translation)
22. [Visual Design & UI/UX](#22-visual-design--uiux)
23. [Native OS Integration](#23-native-os-integration)
24. [Performance & Resource Efficiency](#24-performance--resource-efficiency)
25. [Reliability, Data Integrity & Diagnostics](#25-reliability-data-integrity--diagnostics)
26. [Updates & Release Engineering](#26-updates--release-engineering)
27. [Testing & Quality Assurance](#27-testing--quality-assurance)
28. [Roadmap & Milestones](#28-roadmap--milestones)
29. [Known Technical Challenges & Mitigations](#29-known-technical-challenges--mitigations)
30. [Open Decisions (ADRs) & Questions](#30-open-decisions-adrs--questions)
31. [Licensing & Legal](#31-licensing--legal)
32. [Glossary](#32-glossary)
33. [Veyra Vault & Stash](#33-veyra-vault--stash)
34. [Workspace tabs](#34-workspace-tabs)

---

## 0. How to Use This Document

### 0.1 Purpose

This is the single source of truth for **what** Veyra must do and **how well** it must do it. Architecture details live in ADRs (`docs/adr/`), implementation status lives in `docs/STATUS.md` (created in Phase 1). If scope changes, this document is updated **first**.

### 0.2 Requirement IDs

- Format: `AREA-NNN` (e.g., `TAB-012`, `SYNC-030`).
- IDs are **stable** — never renumbered or reused. Removed requirements are marked ~~struck~~ with "Withdrawn: reason".
- Code, tests, commits and PRs reference requirement IDs (e.g., a test comment `// Covers: TAB-012`).

### 0.3 Priorities

| Priority | Meaning |
|---|---|
| **P0** | Foundation / Daily-Driver MVP. The browser cannot be used daily without it. |
| **P1** | v1.0 — "Veyra replaces my everyday browser on both platforms." |
| **P2** | Post-1.0 enhancement. Valuable, not blocking replacement. |
| **P3** | Exploratory / nice-to-have. May never ship. |

### 0.4 Status Lifecycle

Every feature is tracked with exactly one status:

| Status | Definition |
|---|---|
| **Planned** | Specified here, not started. |
| **In Progress** | Actively being built on a branch. |
| **Implemented** | Merged; works when verified manually on Windows x64 **and** macOS (or explicitly documented as platform-specific). |
| **Tested** | Implemented **and** covered by automated tests that pass in CI on all target platforms. |
| **Experimental** | Available only behind a flag in `veyra://experiments`; may break; not counted toward v1.0. |
| **Blocked** | Cannot proceed due to an external dependency (e.g., DRM licensing). Reason recorded. |
| **Won't Do** | Deliberately rejected. Reason recorded. |

A feature MUST NOT be described as working (in docs, UI, or conversation) beyond its actual status.

### 0.5 Normative Language

**MUST** / **MUST NOT** = mandatory. **SHOULD** / **SHOULD NOT** = strong default; deviation requires a written reason. **MAY** = optional.

### 0.6 Working Agreement (rules for the developer and Claude Code)

1. **Security invariants (Section 15) are non-negotiable.** If a convenience feature conflicts with them, the feature is redesigned or dropped — never the invariant.
2. **Never assume Chrome compatibility** because Veyra uses Chromium. Compatibility is claimed only per feature/site after verification.
3. **Reuse Chromium** behavior and components before writing custom equivalents.
4. **Prefer established, maintained libraries.** Each new dependency is justified, license-checked, version-pinned, and listed in `THIRD_PARTY_NOTICES.md`.
5. **Incremental delivery.** Every feature lands with automated tests. No large unreviewed merges.
6. **Cross-platform parity.** A feature is not "Implemented" until it works on Windows 11 x64 and macOS Apple Silicon (arm64), unless marked platform-specific.
7. **Performance budgets (Section 24) are enforced.** A regression beyond budget blocks merge.
8. **Major decisions are written down** as ADRs (context, options, decision, consequences).
9. **Be honest about status.** Distinguish Implemented, Tested and Experimental at all times.
10. **No telemetry.** No code path may send usage data to anyone except user-configured endpoints (Section 16.1).

---

## 1. Current Phase — What We Are Doing Now

### 1.1 State of the Project (2026-11-22)

| Item | State |
|---|---|
| Requirements | **This document — Draft v0.3, all open questions answered (Section 1.5)** |
| Branding | **Approved:** Fold icon, lowercase `veyra` wordmark, Indigo palette, slogan "The web, quietly." (`branding/BRAND.md`) |
| Repository | Git repository initialized; remote `github.com/TheWanderingEngineer/veyra` (private). |
| Code | Phase 2 in progress (Windows): SQLite + feature plug-ins + internal pages (ADR-0010); history, bookmarks, sessions/crash recovery, new tab page, settings page with live light/dark/system theme and search engine choice, downloads manager, new/private windows (in-memory, disk-diff tested), main menu, multiple profiles (ADR-0011), Shields v1 (adblock-rust, ADR-0005 accepted), themed error pages, pinned tabs and tab groups (drag reorder, tab menu, favicons, mute, lazy restore), the command registry with the default shortcut table, command palette and tab search, and auto-update v1 for Windows (per-user installer, Ed25519-signed updates, rollback; ADR-0004 accepted, tested against a local feed; the signing key exists, the mini PC feed does not yet), Veyra's own window frame with Snap Layouts, saved window placement and a resizable/collapsible tab panel (ADR-0012 proposed), sleeping tabs (discard; history lost, CEF limit), omnibox keywords, custom engines and remote suggestions, and privacy defaults (third-party cookies blocked, referrer trimming, WebRTC public-only, DoH setting, site settings, cookie viewer) are merged. Round 6 added page context menus routed into Veyra windows (Google items removed, OS spell check), drag & drop, a dialog block, database checks/backups/recovery, a hung-page notice, local-only crash reports, single instance with command-line URLs, Default Apps registration (real install not tried), the bookmarks bar, local test fixtures, warnings as errors and release hardening checks. Round 7 made startup faster (Skia Ganesh instead of Graphite: new tab page painted in 0.66 s instead of 1.28 s). Round 8 added the autoplay policy (sound needs a user interaction, per-site allow), an offer to turn off hardware acceleration after repeated GPU crashes, toasts and designed empty/loading/error states, Veyra version resources and veyra:// pages in place of Chromium's, and logs without user paths. Over budget: warm start on a busy machine (PERF-002), new tab paint p95 (PERF-004), 20-tab corpus vs Chrome (PERF-011). Round 9 added the tab speaker with click-to-mute (renderer-side media watch), ambient sounds (native WASAPI player with procedurally generated sounds, mixer, presets, sleep timer, ducking), a Matte/Glossy finish for the whole browser, animated new tab scenes, gradients and your own wallpaper, a redesigned Settings page, content-sized extension popups anchored to their button, pinned-tab menus and favorites polish; Chromium's Gemini component extension is disabled. Round 10 moved the Windows build to a locally built CEF with proprietary codecs (ADR-0006; the prebuilt CEF stays the default) and added Veyra's name in Chromium's UI strings (locale packs rewritten at build time), Back/Forward history menus, sidebar menus that close on any outside press, removal of recently closed entries with Undo, one set of form controls for the sidebar and every page, six adjustable finishes (Matte, Glossy, Frosted, Satin, Paper, Aurora), tab groups as tinted blocks with custom colours, ambient sounds from YouTube links (hidden embedded player, only after a user action) and a security and privacy audit (web pages can no longer load veyra:// resources; `docs/audits/2026-11-25-security-privacy.md`). Next: real install check, then macOS. Phase 1 (Windows) complete: Chrome-style child-window tabs + WebUI sidebar, extension buttons/popups, privacy hardening (zero idle Google contacts), self-test, CI workflow (not yet run). macOS code written, not compiled. See `docs/STATUS.md` and the Phase 1 summary in `docs/PHASE1_SUMMARY.md`. |
| CEF builds | CEF 158.0.3 (Chromium 158.0.8127.18) pinned for windows64 and macosarm64 |
| Sync server | **v1 implemented and deployed (2026-11-26):** `server/veyra-sync/` (Go + SQLite; protocol `docs/SYNC_PROTOCOL.md`; ADR-0003 addendum) runs on the mini PC at `http://100.74.232.97:8788` (tailnet only) with daily backups. The sync client in Veyra is not written yet. |
| CI | Windows workflow written (`.github/workflows/windows.yml`), never run. |
| Decisions | Platform scope, server language, remote access, signing, search, UI language and password strategy decided (Section 1.5). UI technology decided for Windows: WebUI sidebar (ADR-0001), Chrome-style child-window tabs (ADR-0002); macOS confirmation pending. |

### 1.2 Phase 0 Goals

1. Capture complete functional and non-functional requirements (this document).
2. Identify every major architectural decision and draft ADRs with recommendations.
3. Answer blocking open questions with the developer (Section 30.2).
4. Define the exact scope of the Phase 1 foundation spike.

### 1.3 Phase 0 Exit Criteria

- [x] Developer has reviewed and approved this document (2026-11-21).
- [x] Blocking questions Q-01 to Q-06 are answered (2026-11-21), including reference machine specs.
- [x] Non-blocking questions Q-07 to Q-12 answered (2026-11-21).
- [x] Brand identity (icon, logo, slogan) chosen (2026-11-21).
- [ ] ADR-001 (UI technology), ADR-002 (CEF browser style), ADR-003 (sync server language/stack) and ADR-004 (update mechanism) are drafted.
- [ ] Phase 1 task list exists.

### 1.4 Immediately Next (Phase 1 — Foundation Spike)

The goal of Phase 1 is to **de-risk** the hardest technical unknowns before building features:

1. Initialize git repository, directory layout (Section 6.3), CMake presets, `.gitignore`, license notices.
2. Download a pinned CEF binary distribution (SHA-256 verified) for Windows x64 and macOS arm64.
3. Build a minimal Veyra shell: one window, one tab, a URL field, back/forward/reload — on both targets.
4. Verify security baseline: sandbox enabled, site isolation enabled, no dangerous switches (automated check).
5. Prototype the browser-chrome UI with the leading ADR-001 option and measure memory/startup cost.
6. Verify in the chosen CEF browser style: PDF viewer, print preview, a Chrome Web Store MV3 extension install, permission prompts, DevTools.
7. Measure baseline: cold start, idle memory (all processes), compared against `cefclient` and Chrome of the same Chromium version.
8. Set up CI that builds and runs unit tests on Windows and macOS.
9. Record results in ADRs; update this document where findings change requirements.

### 1.5 Decision Log

| Date | Question | Decision | Affects |
|---|---|---|---|
| 2026-11-21 | Q-01 UI technology | **Decide by measurement.** Prototype the internal WebUI in Phase 1; keep it only if it meets PERF-013 (≤ 80 MB first window, ≤ 15 MB per extra window); otherwise use native CEF Views. | ADR-001, PERF-013 |
| 2026-11-21 | Q-02 Sync server language | **Go** (with SQLite in WAL mode, in Docker). | ADR-003, SRV-018 |
| 2026-11-21 | Q-03 Remote access to mini PC | **Tailscale/WireGuard** private network; no ports exposed to the internet. | SRV-003 |
| 2026-11-21 | Q-04 Platforms / test hardware | **Windows 11 x64 and macOS Apple Silicon (arm64) only.** macOS Intel is out of scope for now. Developer has an Apple Silicon Mac (specs recorded in the Q-04 Reference machines row below). | PLT-003, PLT-005, BLD-002, TST-002 |
| 2026-11-21 | Q-05 Code signing | **Unsigned for now.** macOS builds use ad-hoc signing (required for arm64 code to run); Ed25519 update signing stays mandatory. Revisit paid signing before the 30-day validation (Phase 7). | UPD-010, OSM-009 |
| 2026-11-21 | Q-06 Default search & UI language | **Brave Search** default; configurable, with Google, DuckDuckGo and custom engines available. **English-only UI** at launch; RTL UI layout deferred to P2. | OMN-005, I18N-001, I18N-002 |
| 2026-11-21 | Q-10 Passwords for v1.0 | **Password-manager extension** (e.g., Bitwarden/1Password) for v1.0; built-in manager after 1.0. | Section 17 |
| 2026-11-21 | Q-04 Reference machines | **Windows:** Intel Core i5-8600K (6C/6T), 32 GB RAM, NVIDIA GTX 1080 Ti, Samsung 970 NVMe, Windows 11 Pro build 26200 (desktop, no battery). **macOS:** Apple M2, **8 GB RAM**. The 8 GB Mac is the binding constraint for memory budgets. | Section 24, MEM-001 |
| 2026-11-21 | Q-07 Must-have extensions | **Bitwarden, Dark Reader, Google Translate** (including its quick pop-up translation). | EXT-005, PWD-001 |
| 2026-11-21 | Q-08 AI providers | **Anthropic, OpenAI, Google Gemini, DeepSeek, OpenRouter and local (Ollama/LM Studio)** — all first-class, each with API key, **Test** button and enable/disable toggle; plus a user-editable/uploadable **assistant context** text. | AI-001, AI-002, AI-009, AI-018 |
| 2026-11-21 | Q-09 Proprietary codecs | **Later (Phase 6).** Start with prebuilt CEF. | MED-003, ADR-006 |
| 2026-11-21 | Q-11 Repository hosting | **GitHub private repository.** Update feed must not require credentials (see UPD-005). | UPD-005, TST-002 |
| 2026-11-21 | Q-12 Linux | **Yes, plan for it** as a post-1.0 target with CI builds once the core is stable. Portability is now a MUST. | PLT-008, PLT-010 |
| 2026-11-21 | Personalization defaults | **Vertical tabs** on the left by default; **AI and tool panels on the right**; **appearance follows system**; **startup opens a clean New Tab Page**; brand/default accent **deep indigo/violet**. | VT-001, SB-010, THM-001, THM-011, STR-001 |
| 2026-11-21 | Brand identity | **Fold** icon (two bars forming a V, right bar tucked behind the left — "two devices, one continuous thread"); lowercase `veyra` wordmark drawn as paths; palette Indigo `#4B3FD1` (light) / Iris `#A49BFF` (dark), Ink `#13121A`, Paper `#F7F7FA`; slogan **"The web, quietly."** Source of truth: `branding/` (regenerate with `branding/source/build_brand.py`). | THM-011, UI-004, Section 2.1 |
| 2026-11-21 | Ambient sound & music player | Add a built-in calm background player (nature sounds mixer + local music), one button in the left sidebar footer, native low-memory playback. Phase 4. | Section 13.1 (AMB-*) |
| 2026-11-21 | Update hosting & repository | Update feed served **from the mini PC over Tailscale**. Repository: `github.com/TheWanderingEngineer/veyra` (private). | UPD-005, ADR-004 |
| 2026-11-21 | Phase 1 finding: CEF runtime styles | A Chrome-style CEF window can host at most **one** Chrome-style browser view, so per-tab Chrome-style views are impossible. Phase 1 shell uses Alloy-style tabs. A follow-up spike (one attached Chrome-style view per window) was refused or crashed `libcef.dll` in all 4 variants, while CEF's own cefsimple sample runs Chrome style fine on the same machine — so the trigger is in Veyra's integration and is fixable; Chrome style stays blocked until a crash stack or step-by-step port of cefsimple's structure finds it. **Risk: EXT-001 (extensions), MED-001 (PDF), PG-004 (print preview)** depend on this (ADR-002 findings). | ADR-002, EXT-001, MED-001, PG-004 |
| 2026-11-21 | ADR-002 decided (Windows) | Tabs = **Chrome-style browsers in native child windows** inside the Views window; sidebar = Alloy BrowserView. Unblocks Chrome extensions, Chrome PDF viewer, permission bubbles and print preview. macOS equivalent to verify. | ADR-002, EXT-001, MED-001, PG-004, PERM-002 |
| 2026-11-21 | Extension popup limitation accepted | Extension popups work from the sidebar, but cannot fully act on the active tab (background-service queries, no activeTab grant) because CEF exposes Chrome's action plumbing only for single-BrowserView windows. Accepted for now; revisit via CEF upstream or a CEF patch later. | EXT-003, EXT-009, docs/EXTENSIONS_COMPAT.md |
| 2026-11-21 | ADR-001 decided (Windows) | WebUI sidebar kept: ≈ 19 MB UI renderer vs 80 MB budget; M2 confirmation pending. | ADR-001, PERF-013 |
| 2026-11-21 | Safe Browsing IDs renamed | SB-001..003 → **SAFE-001..003** to avoid clashing with sidebar IDs SB-010..012 (IDs were days old and unreferenced in code). | Section 16.4 |
| 2026-11-21 | Phase 2 architecture (ADR-0010) | Features are **plug-ins** (`app/features/<name>/`, registered statically, picked up by CMake/Vite globs) with **one SQLite database per feature** in `<profile>/Veyra/` on its own thread. Internal pages (`veyra://newtab`, `history`, `bookmarks`, `settings`) are pages of the UI bundle in normal tabs; web content can never navigate to `veyra://`, and each page may call only the commands its feature allows. The new tab page is now `veyra://newtab/`. | ARC-005, ARC-020, SEC-006, NTP-001 |
| 2026-11-21 | Phase 0 sign-off | Developer approved the requirements and asked to start Phase 1. | Section 1 |
| 2026-11-21 | More personalization | **NTP style selectable in settings** (Search + shortcuts — default, Minimal, Clock + background); **Compact density** default; **Shields Standard** default with Aggressive in settings, per-site one-click toggle, custom allowlists/blocklists, automatic list updates; **Arabic** is the default translation target and default AI answer language (English UI remains). | NTP-003, UI-008, SHLD-005, SHLD-011, TRN-003, AI-018, AI-048 |
| 2026-11-22 | Updater & installer (ADR-0004) | **Accepted:** custom per-user Windows updater (launcher + versioned folders + pointer); self-extracting per-user installer built from the launcher; install root `%LOCALAPPDATA%\Programs\Veyra`; healthy after 30 s, rollback after 3 failed launches, keep N-1; Monocypher (Ed25519) + miniz; one offline signing key for all channels; feed layout `<feed>/windows-x64/<channel>.json`; plain HTTP acceptable inside the tailnet (Ed25519 is the trust anchor); update settings process-wide; macOS: Sparkle 2 with the same key pair. | UPD-001..011, PLT-006, OSW-009 |
| 2026-11-22 | Privacy & search defaults | **Accepted:** remote search suggestions **on** in normal windows, **off** in private windows (no cookies, never for typed addresses or `=` calculations); secure DNS stays Chromium's **"automatic"** (upgrades only to the current DNS provider's DoH, no new party); **third-party cookies blocked**, cross-origin referrers trimmed to the origin, WebRTC **public interface only** (no local IPs). | OMN-007, INC-005, SEC-022, PRIV-010, PRIV-014, PRIV-015 |
| 2026-11-26 | Sync protocol v1 (ADR-0003 addendum, `docs/SYNC_PROTOCOL.md`) | **Accepted for implementation (owner approved starting Phase 3):** the server is a blind blob store with per-record compare-and-swap and per-collection sequence numbers; clients merge by HLC; tombstones kept 120 days, then `410 resync_required`; first device by setup token, further devices by pairing (code + commitment + 6-digit SAS) or recovery key; Ed25519 challenge → 1-hour tokens; Server-Sent Events instead of WebSocket (`CefURLRequest` cannot open WebSockets); one sync account per profile; daily `VACUUM INTO` backups, 30 kept. **To confirm by the owner** (ADR-0003 D1..D8): HTTP inside the tailnet until HTTPS certificates are enabled (SRV-003); HKDF-SHA256 instead of `crypto_kdf` BLAKE2b (SYNC-021); generated recovery key only, no own passphrase (SYNC-022); device names in clear on the server; backups on the same disk (SRV-014); server-side snapshots = the daily backups (SYNC-045); password vault key wrapping (PWD-004). | SYNC-003, SYNC-006..008, SYNC-020..029, SYNC-045, SYNC-048, SRV-001..018 |
| 2026-12-08 | Startup default | **Continue where you left off** is the default startup mode (owner, after 0.2.9: "tabs always come back"); profiles that never chose a mode switch to it, an explicit choice is kept. Replaces the 2026-11-21 "clean New Tab Page" default. | STR-001, SES-001 |
| 2026-12-14 | Clipboard command warning | New **SAFE-004** (owner, after a fake "Human Verification" page on a mistyped address put a cmd command on the clipboard): Veyra warns when a page copies a command and removes clearly harmful ones; on by default, checked on the computer only. ADR-0018. | SAFE-004 |
| 2026-12-13 | Safe Browsing source | **Local lists only** (owner, round 0.3.7): Veyra checks navigations against downloaded public phishing / malware lists (malware-filter project) on the computer; no Google Safe Browsing, no API key, no lookups. On by default. ADR-0016 supersedes ADR-0008. | SAFE-001..003, DL-007 |

---

## 2. Product Vision, Principles & Non-Goals

### 2.1 Vision

> **Veyra — The web, quietly.**

Veyra is a modern, privacy-focused, Chromium-based desktop web browser built with CEF for personal daily use on Windows 11 and macOS. It provides a clean, premium interface, fast and reliable end-to-end-encrypted sync through a self-hosted server, built-in content blocking, quick translation, and a multi-provider AI assistant that understands open pages — without telemetry and without weakening Chromium's security model.

### 2.2 Definition of Success

Veyra is successful when it can **reliably replace the developer's everyday browser on both Windows and macOS**, maintaining a synchronized browsing experience without sacrificing essential functionality, security, performance, or privacy.

**End goal:** A polished, secure, independently controlled personal browser — not a Chromium demo or a basic WebView application.

### 2.3 Measurable Success Criteria

| ID | Criterion |
|---|---|
| **SC-1** | Veyra is the default browser on both the Windows and Mac machines for **30 consecutive days**, with fallback to another browser only for documented known gaps (e.g., DRM streaming if Blocked). |
| **SC-2** | Bookmarks, history, open tabs and settings stay synchronized across devices for those 30 days with **zero data loss** and no manual intervention. |
| **SC-3** | All performance budgets in Section 24 are met on the reference machines. |
| **SC-4** | A fresh install, launched and left idle for 10 minutes, makes **no network requests** other than to explicitly configured endpoints (sync server, update feed, filter-list sources, optional Safe Browsing) — verified by automated privacy test. |
| **SC-5** | All security invariants (Section 15.1) pass automated checks in CI on every build. |
| **SC-6** | No unrecovered crash or data loss incident in the 30-day period; any crash restores the full session. |

### 2.4 Design Principles

1. **Security first** — Chromium's sandbox, site isolation and certificate validation are never weakened.
2. **Private by default** — no telemetry, no tracking, minimal third-party contact, blocking on by default.
3. **Reuse, don't reinvent** — Chromium does rendering, networking, media, PDF; Veyra builds the product around it.
4. **Lean and fast** — every feature has a resource cost budget; idle means idle.
5. **Calm, premium UI** — content first, chrome minimal, motion purposeful, consistent across OSes.
6. **Owned infrastructure** — sync and updates run on infrastructure the developer controls.
7. **Honest status** — what works, what is tested, and what is experimental is always clear.
8. **Recoverable** — no user action or crash should cause irrecoverable data loss.

### 2.5 Non-Goals (current scope)

- Writing or forking a rendering engine (Blink/V8 are used as provided by Chromium/CEF).
- Mobile platforms (iOS/Android).
- Windows ARM64, Windows 10, macOS Intel (x64) — not targeted now.
- Linux before v1.0 — Linux is a **planned post-1.0 target** (PLT-010); code MUST stay portable now.
- Interoperability with Google Chrome Sync or signing into the browser with a Google account. (Signing into Google *websites* works normally.)
- Public distribution, multi-tenant sync hosting, monetization, or an extension store.
- Guaranteed parity with every Chrome extension or Chrome-only feature.
- Autonomous AI agents that click, type or submit on websites (v1). The AI is read-and-assist only.
- Tor or a crypto wallet. (A built-in VPN was a non-goal until 2026-12-12; it is now Section 36, Veyra only.)

---

## 3. User & Usage Scenarios

### 3.1 Primary User

A single power user / software developer who:
- Uses a Windows 11 PC and a Mac daily and switches between them.
- Runs a home mini PC as a Docker host (sync server, optionally local LLMs).
- Works with web apps, documentation, GitHub, localhost dev servers, DevTools, multiple identities (work/personal).
- Cares about privacy, speed, low RAM usage, keyboard-driven workflows and visual polish.

### 3.2 Key Scenarios (acceptance-level user stories)

| ID | Scenario | Key requirements |
|---|---|---|
| **US-01** | Works on Windows during the day, opens the Mac in the evening, and continues exactly where they left off: sees the Windows tabs under "Tabs from other devices", opens them with one click; bookmarks added on Windows are already there. | SYNC-*, TAB-*, SES-* |
| **US-02** | On a plane with no internet: reorganizes bookmarks, browses cached pages, deletes some history. On landing, everything reconciles automatically without duplicates or lost edits. | SYNC-040..049 |
| **US-03** | Researching with 15 tabs open, opens the AI chat, asks "compare the pricing across these tabs" and gets an answer citing each tab. | AI-* |
| **US-04** | Opens a Japanese article; Veyra offers translation, translates in under 2 seconds for the visible area, and remembers "always translate Japanese". | TRN-* |
| **US-05** | Uses separate Work and Personal profiles side by side, each with its own cookies, extensions, theme color and sync data. | PRF-* |
| **US-06** | The machine loses power with 40 tabs in 3 windows. On restart, all windows, tab groups, pinned tabs and back/forward history are restored. | SES-*, REL-* |
| **US-07** | Opens a private window for a sensitive search; on closing it, nothing remains on disk. | INC-* |
| **US-08** | Hits a page full of ads and cookie banners; it loads clean and fast; one click disables blocking for that site if it breaks. | SHLD-* |
| **US-09** | Presses a shortcut, types "dark", and toggles the theme from the command palette without touching the mouse. | KEY-*, THM-* |
| **US-10** | Develops a web app on `localhost:5173` with DevTools open, in a profile with no extensions and no blocking. | DEV-*, PRF-* |

---

## 4. Target Platforms

| ID | Pri | Requirement |
|---|---|---|
| **PLT-001** | P0 | Veyra MUST run on **Windows 11 x64** (23H2 and later). |
| **PLT-002** | P0 | Veyra MUST run on **macOS Apple Silicon (arm64)**. |
| ~~**PLT-003**~~ | — | ~~macOS Intel (x64) builds.~~ **Deferred (2026-11-21):** out of scope for now; no Intel test hardware. Code SHOULD avoid arm64-only assumptions so Intel can be added later. |
| **PLT-004** | P0 | Minimum macOS version is **macOS 13 Ventura** (the minimum declared by CEF 158's bundle template, `LSMinimumSystemVersion 13.0`), or higher if a future pinned Chromium requires it. |
| ~~**PLT-005**~~ | — | ~~Separate arm64/x64 bundles, Universal 2 binary.~~ **Deferred** with PLT-003; macOS ships as an arm64-only bundle. |
| **PLT-006** | P0 | Windows installation MUST be per-user without administrator rights (installed under `%LOCALAPPDATA%`), like Chrome's per-user install. |
| **PLT-007** | P0 | Full HiDPI support: per-monitor DPI awareness v2 on Windows, Retina on macOS, correct rendering when moving windows between monitors with different scale factors. |
| **PLT-008** | P0 | All OS-specific code lives in a platform layer (`platform/win`, `platform/mac`, later `platform/linux`) behind interfaces. Core logic MUST NOT include OS headers directly. Each platform interface has a stub implementation so a new platform compiles before it is fully implemented. |
| **PLT-010** | P3 | **Linux x64** (Wayland and X11) is a planned post-1.0 target. Once Phase 2 is stable, CI SHOULD compile the core and unit tests on Linux to catch portability regressions early, even before Linux builds are usable. |
| **PLT-009** | P0 | The sync server MUST run in Docker on the mini PC; images MUST be built for **linux/amd64** and **linux/arm64**. |

---

## 5. Architecture Overview

### 5.1 High-Level Component View

```
┌──────────────────────── Veyra browser process (C++) ────────────────────────┐
│  App Core        : AppController, WindowManager, TabModel, ProfileManager,  │
│                    CommandRegistry, SessionService, SettingsService          │
│  Feature Services: Bookmarks, History, Downloads, ReadingList, Shields,     │
│                    SyncClient, AIService, TranslationService, Updater,       │
│                    PasswordService, ThemeService, PermissionService          │
│  UI Host         : CEF Views windows + internal UI surfaces (veyra://...)   │
│  Platform Layer  : win/ (Win32, DWM, WinRT toasts, Jump Lists, DPAPI)        │
│                    mac/ (AppKit, Objective-C++, Keychain, NSUserActivity)    │
│  Storage         : Veyra SQLite DBs (per profile) + Chromium-managed storage │
└──────────┬───────────────────────────┬───────────────────────────────────────┘
           │ Chromium IPC (Mojo)       │
  ┌────────▼─────────┐  ┌──────────────▼──────┐  ┌─────────────┐  ┌──────────┐
  │ Renderer procs   │  │ GPU process         │  │ Network svc │  │ Utility  │
  │ sandboxed,       │  │ sandboxed           │  │             │  │ (audio,  │
  │ site-isolated    │  │                     │  │             │  │ storage) │
  └──────────────────┘  └─────────────────────┘  └─────────────┘  └──────────┘

SyncClient ──TLS 1.3──▶ Veyra Sync Server (Docker on mini PC) — stores ciphertext only
AIService  ──TLS──────▶ LLM providers chosen by the user (cloud APIs or local Ollama)
Updater    ──TLS──────▶ Update feed (signed manifests + signed packages)
```

### 5.2 Architecture Requirements

| ID | Pri | Requirement |
|---|---|---|
| **ARC-001** | P0 | Veyra MUST embed Chromium via **CEF** (Chromium Embedded Framework) using an official CEF release branch matching a Chromium **Stable** release. |
| **ARC-002** | P0 | Chromium's multi-process model MUST be preserved: sandboxed renderers, site-per-process isolation, separate GPU and network service processes. |
| **ARC-003** | P0 | Browser-chrome UI (tab strip, toolbar, omnibox, sidebar, menus) MUST be clearly separated from web content. Web content MUST never be able to draw over or impersonate browser UI. |
| **ARC-004** | P0 | All internal UI pages use a custom scheme **`veyra://`** registered as standard, secure, and isolated. They MUST be served from resources bundled in the app — never from the network. |
| **ARC-005** | P0 | A typed, versioned message bridge connects internal UI pages to the browser process. Every message MUST be validated in the browser process (type, size, origin, profile). Only `veyra://` origins may access the bridge, and each page gets only the capabilities it needs (e.g., `veyra://history` cannot read passwords). |
| **ARC-006** | P0 | **One command registry** is the single source of truth for all user actions. Menus, keyboard shortcuts, context menus, toolbar buttons and the command palette all invoke commands from it. |
| **ARC-007** | P0 | All Veyra-originated HTTP traffic (sync, AI, updates, filter lists, translation) MUST go through Chromium's network stack (e.g., `CefURLRequest` bound to the correct request context) so proxy settings, certificate verification, HSTS and secure DNS apply uniformly. A second TLS stack in the client MUST NOT be introduced without an ADR. |
| **ARC-008** | P0 | Each profile has its own `CefRequestContext` with its own storage path; private windows use an in-memory request context. |
| **ARC-009** | P0 | Long-running or blocking work (disk I/O, SQLite, crypto, network) MUST NOT run on the UI thread. Target: no UI-thread task longer than 8 ms. |
| **ARC-010** | P1 | Feature flags: experimental features are toggled in `veyra://experiments`, stored per profile, and default to off. |
| **ARC-011** | P0 | Services communicate through interfaces so they can be unit-tested without CEF (dependency injection, fakes for network/clock/storage). |
| **ARC-012** | P0 | A monotonic clock abstraction and an injectable wall clock are used everywhere (needed for deterministic sync and session tests). |

### 5.3 Key Architectural Decisions (summary; details in Section 30)

- **ADR-001 — Browser-chrome UI technology.** Options: (a) internal WebUI (HTML/CSS/TS served from `veyra://`, hosted in CEF Views); (b) native CEF Views controls; (c) separate native UIs per OS (Win32/AppKit). **Recommendation:** (a) for consistency, theming and animation speed, **conditional on the Phase 1 memory measurement** meeting PERF budgets. One shared UI renderer process per profile is the target.
- **ADR-002 — CEF browser style.** Current CEF uses the Chrome bootstrap and offers "Chrome style" and "Alloy style" browsers. **Recommendation:** Chrome-style browsers for web content (needed for extensions, PDF, print preview, permission bubbles, autofill), with the Chrome toolbar disabled so Veyra provides its own UI. To verify per CEF version: which Chrome features remain available and how extension toolbar actions/popups can be surfaced.
- **ADR-003 — Sync server stack** (Section 19).
- **ADR-004 — Update mechanism** (Section 26).
- **ADR-005 — Content-blocking engine** (Section 16).
- **ADR-006 — Proprietary codecs / custom CEF build** (Section 13).

### 5.4 Data Storage Layout

| Data | Storage | Location |
|---|---|---|
| Cookies, cache, IndexedDB, localStorage, service workers, permissions | Chromium-managed | Profile directory |
| Bookmarks, history, downloads list, reading list, sessions, settings, sync metadata, AI chat history | Veyra SQLite (WAL mode), one DB per domain per profile | Profile directory |
| Secrets (sync keys, AI API keys, password vault key) | OS secure storage: **DPAPI / Windows Credential Manager**, **macOS Keychain** | OS-managed |
| Logs, crash dumps | Local files with rotation | `…/Veyra/Logs`, `…/Veyra/Crashpad` |

Paths:
- Windows: `%LOCALAPPDATA%\Veyra\User Data\<Profile>`
- macOS: `~/Library/Application Support/Veyra/<Profile>`, caches in `~/Library/Caches/Veyra/<Profile>`

| ID | Pri | Requirement |
|---|---|---|
| **ARC-020** | P0 | SQLite databases MUST use WAL mode, `foreign_keys=ON`, explicit schema versions, and forward-only migrations with tests for every migration. |
| **ARC-021** | P0 | Veyra MUST evaluate whether Chrome-style CEF also runs Chromium's own History/Bookmarks services, and disable or avoid duplicate storage if so (documented in ADR-002). |
| **ARC-022** | P0 | Secrets MUST never be stored in plaintext files, SQLite, logs, or crash dumps. |

---

## 6. Build, Toolchain & Repository

### 6.1 Toolchain

| ID | Pri | Requirement |
|---|---|---|
| **BLD-001** | P0 | Language: **C++20** for the browser. Objective-C++ only inside `platform/mac`. |
| **BLD-002** | P0 | Build system: **CMake** (≥ 3.28) with **Ninja**, using `CMakePresets.json` for: `win-x64-debug`, `win-x64-release`, `mac-arm64-debug`, `mac-arm64-release`, plus `asan` variants. |
| **BLD-003** | P0 | Compilers: MSVC from Visual Studio 2022 or newer on Windows (verified: VS Build Tools 2026, MSVC 14.51, with CEF 158); Apple Clang (Xcode) on macOS. |
| **BLD-004** | P0 | The CEF binary distribution version is pinned in one file (e.g., `cmake/cef_version.cmake`) and downloaded with **SHA-256 verification**. Changing CEF is a single, reviewable commit. |
| **BLD-005** | P0 | Third-party C++ dependencies are managed with **vcpkg manifest mode** (pinned baseline) or CMake `FetchContent` with pinned hashes — decided in Phase 1. No unpinned downloads. |
| **BLD-006** | P0 | Warnings are errors in CI (`/W4 /WX`, `-Wall -Wextra -Werror` with justified exceptions). `clang-format` and `clang-tidy` configs are committed and enforced. |
| **BLD-007** | P0 | Release builds enable hardening: ASLR, DEP, Control Flow Guard (Windows), stack protection, macOS Hardened Runtime. |
| **BLD-008** | P1 | ASan and UBSan builds run the unit and integration test suites in CI at least nightly. |
| **BLD-009** | P1 | Incremental debug build after a one-file change completes in < 60 seconds on the dev machine. |
| **BLD-010** | P2 | Build from CEF/Chromium source (needed for proprietary codecs, ADR-006) is scripted and documented, runnable on a dedicated machine. |
| **BLD-011** | P0 | Internal UI (if WebUI per ADR-001): TypeScript, a compile-time-light framework (e.g., Svelte, Lit or Preact — decided in ADR-001), bundled with Vite; output is packed into app resources at build time. No runtime CDN or remote code. |

### 6.2 Recommended Libraries (subject to ADRs)

| Purpose | Library | License | Notes |
|---|---|---|---|
| Browser engine | CEF | BSD-3 | Pinned binary distribution |
| Local database | SQLite | Public domain | WAL mode |
| Cryptography | libsodium | ISC | XChaCha20-Poly1305, Argon2id, X25519, Ed25519, BLAKE2b |
| Content blocking | Brave `adblock-rust` (via `cxx` FFI) | MPL-2.0 | Mature EasyList/uBO-syntax engine; adds a Rust toolchain (ADR-005) |
| Serialization (sync wire) | Protocol Buffers | BSD-3 | Shared schema with server |
| JSON | nlohmann/json or simdjson | MIT/Apache-2.0 | Config, theme files |
| Logging | spdlog + fmt | MIT | Rotating file sink |
| Testing | GoogleTest / GoogleMock | BSD-3 | Unit and integration |
| Crash capture | Crashpad (bundled with CEF) | Apache-2.0 | Local dumps; optional self-hosted upload |
| macOS updates | Sparkle 2 | MIT | EdDSA-signed appcasts |
| Windows updates | WinSparkle or custom updater | MIT | ADR-004 |
| Article extraction | Mozilla Readability.js | Apache-2.0 | Reader mode + AI context extraction |
| Local translation | Bergamot translator (Firefox Translations) | MPL-2.0 | Model licenses to verify |
| Icons | Lucide or Phosphor (one set only) | ISC / MIT | Consistent icon language |
| Native audio (ambient player) | miniaudio (+ libopus/opusfile for Opus loops) | Public domain / MIT-0; BSD-3 | Single-file, tiny footprint (AMB-010) |

### 6.3 Proposed Repository Layout

```
veyra/
├─ app/                  # Browser C++ code
│  ├─ core/              # App controller, windows, tabs, commands, profiles
│  ├─ services/          # bookmarks, history, downloads, sync_client, ai, translate, shields, ...
│  ├─ ui_host/           # CEF Views windows, UI bridge
│  ├─ platform/win/      # Windows-only code
│  ├─ platform/mac/      # macOS-only code (Objective-C++)
│  └─ resources/         # icons, packed UI bundle, default filter lists snapshot
├─ ui/                   # Internal WebUI source (TypeScript) — if ADR-001 = WebUI
├─ sync-server/          # Self-hosted sync service + Dockerfile + docker-compose.yml
├─ proto/                # Shared protobuf schemas (sync protocol)
├─ tests/
│  ├─ unit/  integration/  e2e/ (Playwright)  privacy/  security/  perf/  sync-sim/
├─ tools/                # Scripts: fetch CEF, package, sign, notarize, release
├─ cmake/
├─ docs/
│  ├─ adr/  STATUS.md  ARCHITECTURE.md  THREAT_MODEL.md  KNOWN_GAPS.md
├─ requirements.md       # This document
├─ THIRD_PARTY_NOTICES.md
└─ CMakePresets.json
```

---

## 7. Core Browsing: Windows, Tabs & Page Features

### 7.1 Windows

| ID | Pri | Requirement |
|---|---|---|
| **WIN-001** | P0 | Multiple browser windows per profile; each window has its own tab strip. |
| **WIN-002** | P0 | Custom-drawn title bar integrating tabs (no OS title bar), with native window controls: caption buttons on the right on Windows, traffic lights on the left on macOS. |
| **WIN-003** | P0 | Windows 11 **Snap Layouts** MUST work when hovering the maximize button (correct `WM_NCHITTEST` → `HTMAXBUTTON` handling), plus Aero Snap drag-to-edge. |
| **WIN-004** | P0 | Window position, size, maximized/full-screen state and monitor are remembered and restored; off-screen windows are moved back onto a visible monitor. |
| **WIN-005** | P0 | Full-screen mode (F11 / ⌃⌘F) with auto-hiding toolbar revealed on hover at top edge; HTML5 element full screen with "Press Esc to exit" notice. |
| **WIN-006** | P1 | macOS native full screen in its own Space; Windows full screen covers taskbar. |
| **WIN-007** | P1 | "Focus/Zen mode": hide all chrome except a minimal top strip; toggle via shortcut and palette. |
| **WIN-008** | P1 | Popup windows (window.open with features) open as minimal windows with a read-only, always-visible origin display (anti-spoofing). |
| **WIN-009** | P1 | App-like windows: "Open site as app window" (no tab strip, own taskbar/Dock icon where feasible). |

### 7.2 Tabs

| ID | Pri | Requirement |
|---|---|---|
| **TAB-001** | P0 | Open, close, reorder (drag), duplicate, reload, and switch tabs. Closing the last tab never closes the window or the app: a new tab page takes its place (pinned tabs count as tabs); closing the window itself still does. |
| **TAB-002** | P0 | Drag a tab out of the strip to create a new window; drag a tab into another window's strip to move it (keeps page state, no reload). |
| **TAB-003** | P0 | Reopen closed tabs (Ctrl/⌘+Shift+T) in reverse order, including whole closed windows, with back/forward history preserved. "Recently closed" list keeps at least 25 entries. |
| **TAB-004** | P0 | Tab indicators: loading spinner, favicon, title, audio playing, muted, camera/mic/screen-share in use, crashed, unread title change (optional). |
| **TAB-005** | P0 | Mute/unmute a tab from its audio indicator or context menu. |
| **TAB-006** | P0 | Tab context menu: new tab to the right, reload, duplicate, pin/unpin, mute, add to group, move to new window / other window, bookmark, copy link, close, close others, close to the right, close duplicates. |
| **TAB-007** | P0 | Tab overflow behavior: tabs shrink to a minimum width, then the strip scrolls, with a tab search/list button always visible. |
| **TAB-008** | P1 | Tab hover cards: title, origin, memory usage, and a page thumbnail (thumbnail generation must be cheap; optional). |
| **TAB-009** | P0 | **Tab search** (Ctrl/⌘+Shift+A): fuzzy search across open tabs in all windows of the profile, plus recently closed tabs. |
| **TAB-010** | P1 | New tab position setting: at end, or next to the current tab (with "opener" relationship for links). |
| **TAB-011** | P1 | Multi-select tabs (Ctrl/⌘-click, Shift-click) to move, close, group, pin, or bookmark together. |
| **TAB-012** | P1 | Duplicate tab detection: optional prompt "Already open — switch to it?" when opening a URL that is already open. |
| **TAB-013** | P2 | Tab sorting (by domain, by last used) and "close tabs older than N days" cleanup. |
| **TAB-014** | P1 | Rename a tab (context menu, F2, double-click on the title): the custom name replaces the page title wherever tabs are listed (sidebar, window title, palette, recently closed), survives navigation, sleep, moves and restarts, and can be reset to the page title. |
| **TAB-015** | P1 | Link click behavior setting (per profile, synced): a plain left click on a link opens it in a new tab right after the current one and switches to it (default), or in the same tab, or in a new tab only for links to other sites. Modified and middle clicks, `target=_blank`, forms, script navigations, back/forward, Veyra's own pages and downloads keep their behavior; no empty tab is left behind by a download. |
| **TAB-016** | P1 | Undo for tab changes (per window, the last ~30, this session only): close (one, others, above/below, duplicates, a group), move/reorder, move to a new window, group, ungroup, add to / remove from a group, delete a group, pin/unpin. A closed tab comes back at its place, in its group, pinned or not (its back/forward history is not restored: CEF limit). After each one a single toast with "Undo" (updated, never stacked); Ctrl/Cmd+Z in Veyra's own UI, and in a page only while the toast shows and no text field has the focus; "Undo <action>" in the tab menu. |
| **TAB-017** | P1 | Ghost tabs: temporary tabs that close by themselves after a time without use (default 1 day; 30 min, 1 h, 6 h, 12 h, 1 day, 3 days, 1 week, 1 month; a profile setting and a per-tab choice). Opened from the main menu, Ctrl/Cmd+Alt+N, or "Make ghost tab" in the tab menu ("Keep this tab" undoes it). Unused = not the active tab of a focused window and no sound. Checked on a timer and at startup (restored ghosts keep their last use; expired ones are dropped before they load); they close quietly. Never synced or sent, refused by mirrored groups, not in recently closed, their pages not in history. A quiet mark; the hover card says when it closes. |
| **TAB-018** | P1 | Shorter tab titles (setting, on by default): on-device rules only (no network, no AI) drop unread counters, site and search-page names and clutter, and cut long titles to about 32-40 characters, Arabic/RTL included; the full title stays in the hover card and the tooltip; a name the user gave (TAB-014) wins. |
| **TAB-019** | P1 | Closing the active tab shows the tab used before it (most recently used, per window) on every close path; closing another tab keeps the active one; a link-opened tab still goes back to its opener (TAB-015). Setting "After closing a tab": the tab used before (default) or the one next to it. |

### 7.3 Pinned Tabs

| ID | Pri | Requirement |
|---|---|---|
| **PIN-001** | P0 | Pin/unpin tabs. Pinned tabs show icon-only, sit at the start of the strip (or top of vertical tabs), and cannot be closed by "close others". |
| **PIN-002** | P0 | Pinned tabs persist across restarts (even if "continue where you left off" is off) and sync per device. |
| **PIN-003** | P1 | Option: pinned tabs keep their origin — navigating to another site from a pinned tab opens a new tab. |

### 7.4 Tab Groups

| ID | Pri | Requirement |
|---|---|---|
| **GRP-001** | P0 | Create groups from one or more tabs; set name and color (palette of at least 9 colors adapted to light/dark themes). |
| **GRP-002** | P0 | Collapse/expand groups; collapsed groups' tabs may be discarded from memory (TAB memory policy). |
| **GRP-003** | P0 | Drag tabs into/out of groups; drag whole groups between positions and windows. |
| **GRP-004** | P1 | **Saved groups**: save a group, close it, and reopen it later from a toolbar/sidebar list; saved groups sync across devices. |
| **GRP-005** | P1 | Group context menu: rename, recolor, new tab in group, ungroup, delete group, move group to new window, save group. |
| **GRP-006** | P2 | Auto-grouping suggestions (by domain, or AI-suggested topic grouping — opt-in, local first). |

### 7.5 Vertical Tabs

| ID | Pri | Requirement |
|---|---|---|
| **VT-001** | P0 | **Vertical tabs on the left are the default.** Users can switch to a horizontal tab strip, per window or globally. |
| **VT-002** | P0 | Vertical tab panel: resizable width, collapsible to icon-only rail, optional expand-on-hover. |
| **VT-003** | P0 | Pinned tabs appear as an icon grid at the top; groups appear as collapsible sections. |
| **VT-004** | P1 | When vertical tabs are active, the title bar area is reclaimed (toolbar moves up), maximizing content height. |
| **VT-005** | P3 | Tree-style tabs (child tabs nested under the opener). |
| **VT-006** | P1 | Auto-hiding sidebar (setting, off by default): the page uses the whole window and the sidebar slides in over it (no page reflow, ease-out) when the pointer rests at the window's edge, over the page too; it slides out after a hide delay, and stays while a menu, a rename, a drag, the address field or other sidebar focus keeps it. Settings: reveal delay (instant / quick / normal / relaxed), edge size, hide delay; a shortcut turns it on and off; works in OS full screen; reduced motion; never fights the traffic lights or caption buttons. |

### 7.6 Tab Memory Management (critical for RAM goals)

| ID | Pri | Requirement |
|---|---|---|
| **MEM-001** | P0 | **Tab discarding (sleeping tabs):** background tabs inactive longer than a configurable time are discarded; they reload on activation while keeping title, favicon, scroll position and back/forward history. Default timeout adapts to installed RAM: **≤ 8 GB → 15 min**, 16 GB → 30 min, ≥ 32 GB → 60 min (user override always wins). |
| **MEM-002** | P0 | Never discard tabs that are: playing audio/video, using camera/mic/screen share, have unsaved form input (where detectable), pinned (configurable), or on the "never sleep" site list. |
| **MEM-003** | P0 | Respond to OS memory-pressure signals (Windows low-memory notifications, macOS `DISPATCH_SOURCE_TYPE_MEMORYPRESSURE`) by discarding least-recently-used eligible tabs earlier. On 8 GB machines this MUST keep the system out of heavy swapping in the 20-tab corpus test (PERF-015). |
| **MEM-004** | P1 | Sleeping tabs are visually distinguishable (slightly dimmed). Manual "Sleep this tab / Sleep other tabs" commands. |
| **MEM-005** | P1 | Background tab throttling (Chromium's timer throttling) MUST remain enabled; Windows EcoQoS / efficiency mode for background renderers where Chromium supports it. |
| **MEM-006** | P0 | Session restore loads only the active tab per window; others load lazily on activation. |
| **MEM-007** | P1 | `veyra://task-manager` (Shift+Esc on Windows): per-tab/extension/process memory and CPU, with "End process" action. |
| **MEM-008** | P1 | Live usage meters: Veyra's own CPU, memory and network down / up (all its processes) with the machine's totals for context, updated once a second only while shown (Settings → Memory; optional new tab widget, off by default). No permissions, near-zero cost. |
| **MEM-009** | P1 | "Never sleep this tab" (tab menu toggle with a small mark on the row): the memory saver, the inactivity timer, memory pressure and "Sleep other tabs" leave it awake; saved with the session (pinned tabs too). |

### 7.7 Workspaces & Split View

| ID | Pri | Requirement |
|---|---|---|
| **WS-001** | P2 | **Split view:** show two tabs side by side in one window with a draggable divider; each pane has independent navigation; focus indicator on the active pane. |
| **WS-002** | P2 | **Workspaces (Spaces):** named sets of tabs/groups within a profile (e.g., "Research", "Dev"), switchable from the sidebar, each with its own icon/color; workspaces sync. |
| **WS-003** | P3 | Web panels: pin a website in the sidebar (e.g., chat or music app) in a narrow persistent panel. |

### 7.8 Page Features

| ID | Pri | Requirement |
|---|---|---|
| **PG-001** | P0 | Back, forward (with long-press/right-click history list), reload, hard reload, stop, home (optional button). |
| **PG-002** | P0 | Find in page (Ctrl/⌘+F): match count, next/previous, case sensitivity toggle, highlight all; find bar does not obscure content. |
| **PG-003** | P0 | Zoom: per-site zoom levels remembered; zoom indicator in omnibox with reset; default zoom setting; Ctrl+scroll / pinch zoom. |
| **PG-004** | P0 | Print with Chromium print preview (Chrome style) including Save as PDF. |
| **PG-005** | P0 | Save page as (HTML complete / single file MHTML), view page source, open DevTools (F12, Ctrl+Shift+I / ⌘⌥I). |
| **PG-006** | P1 | **Reader mode**: clean article view using Readability (injected in an isolated world), adjustable font, size, width, theme; text-to-speech (OS voices) P2. |
| **PG-007** | P1 | **Screenshot tool**: visible area, selected region, or full page; copy to clipboard or save PNG. |
| **PG-008** | P1 | **Picture-in-Picture** for videos via Chromium PiP; a PiP button appears on hover over playing videos. |
| **PG-009** | P1 | "Copy link to highlight" (text fragment URLs), "Copy clean link" (tracking parameters stripped). |
| **PG-010** | P1 | Page info / site panel from the omnibox icon: connection security, certificate viewer, cookies and site data, permissions, trackers blocked, Shields toggle. |
| **PG-011** | P2 | Caret browsing (F7) and "Read aloud" with OS speech engines. |
| **PG-012** | P2 | QR code for current page URL (share to phone). |

### 7.9 Context Menus

| ID | Pri | Requirement |
|---|---|---|
| **CTX-001** | P0 | Page/link/image/selection/editable context menus with standard actions (open link in new tab / window / private window / another profile, copy link, save image, copy image, search selection, inspect). |
| **CTX-002** | P0 | Spell-check suggestions in editable fields using the OS native spell checker (Windows Spell Checking API, macOS NSSpellChecker). |
| **CTX-003** | P1 | AI and translation actions on selections: "Explain", "Summarize", "Translate", "Rewrite…", "Ask AI about this". |
| **CTX-004** | P1 | Context menus are themed, consistent across OSes, keyboard-navigable, and include extension-contributed items. |

### 7.10 Drag & Drop

| ID | Pri | Requirement |
|---|---|---|
| **DND-001** | P0 | Drag links/text to the tab strip to open; drag files onto the window to open them; drag images/links out to the desktop or other apps. |
| **DND-002** | P0 | Drop files into web pages (uploads) work normally. |
| **DND-003** | P1 | Drag URLs into the bookmarks bar/sidebar to bookmark. |

---

## 8. Address Bar (Omnibox) & Search

| ID | Pri | Requirement |
|---|---|---|
| **OMN-001** | P0 | Unified address/search field: type a URL or a query; Enter navigates or searches with the default engine. |
| **OMN-002** | P0 | Inline autocomplete of URLs from history/bookmarks (respecting the typed prefix; Backspace/Delete removes the completion). |
| **OMN-003** | P0 | Suggestion dropdown with ranked, grouped sources: open tabs ("Switch to tab"), bookmarks, history, search suggestions from the engine, and commands. Each row shows type icon, title, URL. |
| **OMN-004** | P0 | Local suggestions appear within **30 ms** of a keystroke (PERF-020). Remote suggestions are merged without reordering rows under the pointer/selection. |
| **OMN-005** | P0 | Search engines: **Brave Search is the default**. The default is configurable; built-in options include Google, DuckDuckGo, Brave Search, Startpage, Kagi and Bing, plus custom engines (`%s` URL template, optional suggestion URL). |
| **OMN-006** | P0 | Keyword search shortcuts: `yt cats`, `gh veyra`, `w rust` — user-definable keywords per engine/bookmark; Tab key enters "search in X" mode. |
| **OMN-007** | P0 | Search suggestions can be disabled; they are **off in private windows** by default. |
| **OMN-008** | P0 | Security display: lock/info icon; full URL with the registrable domain emphasized; IDN homograph protection (Chromium's IDN spoof checker rules); show `https://` on focus. |
| **OMN-009** | P0 | Delete individual history suggestions (Shift+Delete). |
| **OMN-010** | P1 | Quick answers inline: calculator (`=2^10`), unit and currency-free conversions (local), timezones — all computed locally. |
| **OMN-011** | P1 | Commands from the omnibox (e.g., typing `>` switches to command-palette mode; "clear history", "settings: proxy"). |
| **OMN-012** | P1 | "Ask AI" entry: a dedicated suggestion row (or `?` prefix) sends the query to the AI panel (only when explicitly selected — never automatically). |
| **OMN-013** | P1 | Omnibox chips for permissions in use, translation availability, reader mode availability, zoom level, blocked popups, PiP, Shields count. |
| **OMN-014** | P2 | Typo correction and "Did you mean" for intranet/localhost names (e.g., `localhost:3000` and `myserver/` treated as URLs). |
| **OMN-015** | P0 | `localhost`, IP addresses, `.local`, `.test`, and `.internal` hosts are always treated as navigations, not searches. |

---

## 9. New Tab Page & Startup

| ID | Pri | Requirement |
|---|---|---|
| **NTP-001** | P0 | Fast, local New Tab Page (`veyra://newtab`) rendered within **150 ms**; no remote content, ads, news feed or sponsored tiles. |
| **NTP-002** | P0 | Focus goes to the omnibox on new tab (typing immediately works). |
| **NTP-003** | P1 | **Three NTP styles selectable in settings:** (1) **Search + shortcuts** (default) — centered search box and pinned/most-visited tiles on a plain background; (2) **Minimal** — subtle logo only, focus in the address bar; (3) **Clock + background** — large clock/greeting over a gradient or local image, plus shortcuts. Each style allows tile, background and density tweaks. |
| **NTP-004** | P1 | Optional widgets: recently closed, tabs from other devices, reading list, Shields stats (all local). |
| **NTP-005** | P2 | Option to use a custom URL as the new tab page. |
| **NTP-006** | P1 | **Live background library:** the downloadable video loops are browsed in a library opened from Customize: search by name, tags and mood (typo-tolerant), mood collections with counts, a "Downloaded" filter, a poster grid with muted hover previews (none with reduced motion), choosing downloads only that clip (with progress) and applies it once ready, the clip in use marked, full keyboard use. Smooth with 70+ clips: posters are fetched only for cards near the view, previews only on hover. |
| **NTP-007** | P1 | **Only the live backgrounds in use stay on the device:** once a newly chosen clip is ready and shown, every other downloaded video that no profile on the device uses is deleted; posters stay (small) and hover previews are a small capped cache (32 MB, least recently used out first). The library footer shows "On this device: N clips, X MB". |
| **NTP-008** | P2 | **Six more new tab layouts** besides Search, Minimal and Clock: **Focus** (big clock, today's focus and a Pomodoro timer that keeps running across tabs and restarts), **Dashboard** (clock, date and the widgets as cards in a tidy grid), **Zen** (the background and a quiet time; search and the Customize button fade in on mouse move), **Split** (time and greeting on the left, search and shortcuts on the right), **Agenda** (the day in large type, the week, most visited sites, the reading list and a quick note) and **Cinema** (the background front, one small glass bar with time and search). Local data only, no new network requests; each has a preview in Customize, its own options and background, and works with every background type in both themes. |
| **NTP-009** | P2 | **Clock styles:** digital (the original, stacked, bold condensed, flip cards with a smooth flip, terminal with a neon glow, soft rounded) and analog (minimal, numerals, Swiss railway with a sweeping red second hand, neon ring, glass skeleton), with 12/24-hour, seconds and date options. SVG/CSS only, crisp at any size, smooth (CSS transforms), next to no CPU at rest, paused while the tab is hidden, reduced motion respected. |
| **NTP-010** | P2 | **Favorite live backgrounds:** a heart on every clip in the library (and on the clip shown in Customize) marks it a favorite, downloaded or not; a "Favorites" filter with its count lists them and choosing one there downloads it. Favorites survive the clip being removed from the device, persist across restarts and sync between devices (merged per clip). |
| **STR-001** | P0 | Startup options: **continue where you left off (default, decision 2026-12-08)** / open a clean New Tab Page / open specific pages. With the New Tab Page, it shows a "Restore previous session" action for the last session (windows, tabs, groups), and pinned tabs still restore (PIN-002). |
| **STR-002** | P0 | Restoring "continue where you left off" restores windows, tabs, groups, pinned tabs, and active tab per window (SES-*). |

---

## 10. Bookmarks, History, Downloads & Reading List

### 10.1 Bookmarks

| ID | Pri | Requirement |
|---|---|---|
| **BMK-001** | P0 | Add/edit/remove bookmarks (Ctrl/⌘+D) with name, URL, folder; star in the omnibox shows bookmarked state. |
| **BMK-002** | P0 | Folders (nested), drag-and-drop reordering, bookmarks bar (show always / only on NTP / never), "Other bookmarks". |
| **BMK-003** | P0 | Bookmark manager (`veyra://bookmarks`): tree, search, multi-select, cut/copy/paste, sort, undo for delete/move. |
| **BMK-004** | P0 | Import/export in Netscape HTML format; import from Chrome, Edge, Firefox, Safari (Section 22.13). |
| **BMK-005** | P0 | Every bookmark has a stable GUID (needed for sync); deleted bookmarks go to a "Recently deleted" area recoverable for 30 days. |
| **BMK-006** | P1 | "Bookmark all tabs" into a new folder; open folder in new window / as tab group. |
| **BMK-007** | P1 | Bookmarks in the sidebar panel with search; keyboard navigation. |
| **BMK-008** | P2 | Tags and notes on bookmarks; duplicate and dead-link finder (checks run only on demand). |

### 10.2 History

| ID | Pri | Requirement |
|---|---|---|
| **HIS-001** | P0 | Record visits (URL, title, timestamp, transition type, visit count, typed count) locally in SQLite. |
| **HIS-002** | P0 | History page (`veyra://history`): grouped by day, search by title/URL, delete individual entries, delete by time range or by site. |
| **HIS-003** | P0 | "Clear browsing data" dialog: time range; categories (history, cookies & site data, cache, downloads list, autofill, passwords, site settings); option "also delete on synced devices". |
| **HIS-004** | P0 | Retention setting (e.g., 30/90/365 days/forever; default 365) with automatic pruning. |
| **HIS-005** | P1 | Full-text search over page titles and URLs is instant (< 50 ms for 200k entries) using SQLite FTS5. |
| **HIS-006** | P2 | Optional local full-text index of visited page content (opt-in, excluded sites list, encrypted at rest) to power "find that page I read about X". |
| **HIS-007** | P0 | Private windows record no history. Sites can be excluded from history ("never record"). |

### 10.3 Downloads

| ID | Pri | Requirement |
|---|---|---|
| **DL-001** | P0 | Download manager: progress, speed, pause/resume/cancel/retry, open, show in folder, remove from list. |
| **DL-002** | P0 | Settings: default folder, ask where to save each file, per-type "always open". |
| **DL-003** | P0 | Downloaded files MUST receive OS origin marking: **Mark-of-the-Web** (Zone.Identifier) on Windows and the **quarantine** attribute on macOS (verify Chromium's quarantine component is active in the CEF build). |
| **DL-004** | P0 | Dangerous file types (executables, scripts, archives with executables) show a warning before opening; insecure (HTTP) downloads on HTTPS pages are blocked or warned per Chromium behavior. |
| **DL-005** | P1 | Download bubble/toolbar indicator with recent downloads; downloads panel in sidebar. |
| **DL-006** | P1 | Taskbar (Windows) and Dock (macOS) download progress indication. |
| **DL-007** | P1 | Optional Safe Browsing download checks (SAFE-001, Section 16.4). |
| **DL-008** | P1 | Smart Downloads: every download has a category (Documents, Images, Video, Audio, Archives, Apps & installers, Code & data, Other) from its MIME type, its name and, once finished, its first bytes (file signature); `veyra://downloads` filters by category with chips that show counts. Files are never moved or renamed. |
| **DL-009** | P1 | `veyra://downloads` groups the list by date (Today, Yesterday, This week, Earlier) or by site, searches names, sites, addresses, types and categories (Arabic included) as you type, and is keyboard navigable (arrows, Home/End, Enter opens, Delete removes from the list). |
| **DL-010** | P0 | Risky downloads wait for the user before they are saved (Keep / Discard; nothing is saved until Keep), with a plain-words reason, only where detection is good: always for files Windows Explorer reads just by showing a folder (`.library-ms`, `.searchConnector-ms`, `.search-ms`, `.settingcontent-ms`, `.website`, `.url`/`.lnk`/`.scf`); for programs of the platform only when the name is a decoy (double extension, bidi controls, padding), it came over plain HTTP from the internet, from a `data:` URL or another site's `blob:` URL, or no user action is behind it. A clicked installer over HTTPS and ordinary files (zip, pdf, docx, images, video, dmg) never ask. Settings, Downloads: "Warn about risky downloads" (default on). Many automatic downloads from one page ask "Allow multiple downloads from this site?" after the first, remembered per site for the session. A download the antivirus removes shows as blocked, not done (security audit 2026-12-12 S7). |

### 10.4 Reading List

| ID | Pri | Requirement |
|---|---|---|
| **RL-001** | P1 | "Add to reading list" from omnibox, tab context menu and shortcut; mark read/unread; sidebar panel. |
| **RL-002** | P1 | Reading list syncs. |
| **RL-003** | P2 | Offline copy (reader-mode extraction saved locally) for reading without network. |

---

## 11. Profiles & Private Browsing

### 11.1 Profiles

| ID | Pri | Requirement |
|---|---|---|
| **PRF-001** | P0 | Multiple profiles, each fully isolated: cookies, cache, storage, history, bookmarks, extensions, settings, passwords, sync identity. |
| **PRF-002** | P0 | Profile picker on startup (optional) and profile switcher in the toolbar/menu; open a window for any profile at any time; windows of different profiles can be open simultaneously. |
| **PRF-003** | P0 | Each profile has a name, avatar/icon, and accent color; windows show which profile they belong to (avatar + subtle tint). |
| **PRF-004** | P1 | Per-profile taskbar identity on Windows (AppUserModelID + icon badge) and Dock menu entries on macOS. |
| **PRF-005** | P1 | "Open link in profile X" from link context menu. |
| **PRF-006** | P1 | Guest window: temporary profile, no access to other profiles' data, wiped on close. |
| **PRF-007** | P1 | Delete profile with confirmation and full data removal (including OS keychain items for that profile). |
| **PRF-008** | P2 | Per-site profile routing rules (e.g., `*.company.com` → Work profile) when opening external links. |
| **PRF-009** | P3 | Container tabs (isolated cookie jars within one profile). |

### 11.2 Private Browsing

| ID | Pri | Requirement |
|---|---|---|
| **INC-001** | P0 | Private windows use an **in-memory** request context; nothing (history, cookies, cache, form data, session) is written to disk. Verified by an automated test that diffs the profile directory before/after a private session. |
| **INC-002** | P0 | Closing the last private window destroys all private session data immediately. |
| **INC-003** | P0 | Private windows are clearly distinguishable (distinct theme tint and icon), and this styling cannot be overridden by themes to look like a normal window. |
| **INC-004** | P0 | Extensions are disabled in private windows unless individually allowed. |
| **INC-005** | P0 | Search suggestions off, AI panel excludes private tabs from other windows; private tabs never sync. |
| **INC-006** | P1 | Downloads made in private windows remain on disk (user-initiated) but are removed from the downloads list when the session ends. |
| **INC-007** | P1 | Third-party cookies always blocked in private windows; Shields at least at "standard". |
| **INC-008** | P2 | Optional lock: private windows reopened after the app is backgrounded require OS authentication (Windows Hello / Touch ID). |

---

## 12. Session Restoration & Crash Recovery

| ID | Pri | Requirement |
|---|---|---|
| **SES-001** | P0 | Session state (windows, bounds, maximized / full screen, tabs, order, groups, pinned state, names, muted state, active tab, the tab panel's visibility, per-tab navigation history and scroll position) is saved continuously: debounced writes after changes, at most **every 5 seconds**, plus on every way of quitting (Quit / Cmd+Q, closing the last window, an update restart, OS shutdown or logoff). "Continue where you left off" is the default startup mode; a profile's own choice is kept. |
| **SES-002** | P0 | Session writes are **atomic** (write-temp → fsync → rename, or SQLite transaction). A crash mid-write never corrupts the previous session. Keep the last 3 session snapshots. |
| **SES-003** | P0 | After an unclean exit (crash, power loss, forced kill), the next launch offers "Restore session" automatically (or restores silently if "continue where you left off" is on). Maximum data loss window: 5 seconds of tab changes. |
| **SES-004** | P0 | Renderer crash → "This page crashed" tab with Reload; other tabs unaffected. |
| **SES-005** | P0 | GPU process crash → Chromium fallback/restart; if repeated, offer to disable hardware acceleration. |
| **SES-006** | P0 | Hung page detection → "Page unresponsive: Wait / Close" dialog. |
| **SES-007** | P1 | **Crash-loop protection:** if Veyra crashes during startup 3 times in a row, start in **Safe Mode** (extensions disabled, default theme, session not auto-restored but offered). |
| **SES-008** | P1 | Form data restoration in restored tabs where Chromium's page state allows it. |
| **SES-009** | P1 | Named saved sessions: "Save all windows as session…" and restore later. |
| **SES-010** | P0 | Browser-process crash dumps stored locally (Crashpad); `veyra://crashes` lists them. Upload only manually or to the self-hosted collector if configured (opt-in). |
| **SES-012** | P0 | **Tabs are only removed by the user.** A run that never wrote its own session (crashed, killed or quit before its first save) never replaces the last good one: the next start restores from it. After a crash loop (SES-007) the tabs still come back, **asleep** (none loads by itself), with a new tab page in front and a quiet notice naming the page that was open each time ("Veyra closed unexpectedly 3 times in a row while opening reddit.com…") and **Load it anyway**. Pinned tabs, workspace pages (`veyra://kanban/?id=…`) included, always come back, in every startup mode. Same on macOS (Cmd+Q, last window closed, update restart, crash). |

---

## 13. PDF, Media, Codecs & DRM

| ID | Pri | Requirement |
|---|---|---|
| **MED-001** | P0 | Built-in PDF viewer (Chromium PDFium viewer): zoom, search, page navigation, print, download, form filling, annotations as supported upstream. |
| **MED-002** | P0 | HTML5 audio/video with open codecs: VP8, VP9, AV1, Opus, Vorbis, FLAC, WebM, Ogg. Hardware-accelerated decode where Chromium supports it. |
| **MED-003** | P1 | **Proprietary codecs** (H.264, AAC, MP3, MP4 container; HEVC via platform decoder where supported). Prebuilt CEF binaries do not include H.264/AAC; this requires a **custom CEF source build** with `proprietary_codecs=true ffmpeg_branding=Chrome` (ADR-006). Licensing implications documented (Section 31). |
| **MED-004** | P2 | **DRM (Widevine)** for streaming services. Status expected to be **Blocked/Experimental**: Widevine in CEF requires the CDM component and services such as Netflix additionally require **VMP (Verified Media Path) signing**, which is generally not available to individual developers. Documented fallback: open DRM sites in another installed browser via a one-click "Open in…" action. |
| **MED-005** | P0 | Autoplay policy: block autoplay with sound by default; per-site allow/block; muted autoplay allowed. |
| **MED-006** | P1 | Global media controls: toolbar media hub listing all playing tabs with play/pause/next; integration with OS media controls (Windows SMTC, macOS Now Playing) and hardware media keys. |
| **MED-007** | P1 | WebRTC (video calls), camera, microphone and screen sharing work with permission prompts and in-use indicators; screen-share picker supports screens, windows and tabs. |
| **MED-008** | P1 | Picture-in-Picture (see PG-008), including Document PiP where supported. |
| **MED-009** | P2 | Option to open PDFs externally instead of in-browser. |

### 13.1 Ambient Sounds & Music Player

A built-in, calm background player for focus: nature/ambient sounds or your own music, independent of any website.

| ID | Pri | Requirement |
|---|---|---|
| **AMB-001** | P1 | Built-in **ambient sound & music player** that is independent of web pages: it keeps playing across tab switches, closing tabs, and switching windows of the same profile. |
| **AMB-002** | P1 | **Access:** one small button in the **footer of the left (vertical tabs) sidebar** by default (toolbar button in horizontal-tab mode). Click = play/pause the last mix; expand arrow or right-click = compact mini-player popover (sounds, volumes, timer); full library and settings in the right-side panel. Button placement configurable (sidebar footer / toolbar / hidden); commands available in the palette and bindable to shortcuts. |
| **AMB-003** | P1 | **Bundled ambient library, fully offline:** rain, thunderstorm, ocean waves, forest & birds, wind, river/stream, fireplace, night crickets, café murmur, white / pink / brown noise. Seamless gapless loops, Opus-encoded, **CC0/public-domain licensed** (LIC-008), total bundled size ≤ 15 MB. More sounds downloadable on demand with integrity hashes (P2). |
| **AMB-004** | P1 | **Mixer:** layer several sounds, each with its own volume; master volume; save named mixes (e.g., "Focus", "Rainy night", "Sleep"); built-in presets. |
| **AMB-005** | P1 | **Music:** play local files and folders (MP3, AAC/M4A, FLAC, Opus/OGG, WAV) with simple playlists, shuffle/repeat, resume position. Decoding uses OS frameworks (Media Foundation / AVFoundation) or bundled open decoders, so it does not depend on Chromium's proprietary-codec build (MED-003). |
| **AMB-006** | P2 | **Internet radio / stream URLs** (HTTP/Icecast audio streams; HLS P3), fetched through Chromium's network stack (ARC-007). |
| **AMB-007** | P1 | **Sleep/focus timer:** stop after N minutes with a gentle fade-out; fade in/out on play and pause. Focus sessions (work/break cycles) are P2. |
| **AMB-008** | P1 | **Auto-ducking:** when a tab starts playing audio/video or a call (WebRTC) starts, lower the player (default to 20%) or pause it, then restore afterwards. Configurable: duck / pause / ignore. |
| **AMB-009** | P1 | Integrates with OS media controls (Windows SMTC, macOS Now Playing) and media keys when it is the active source, and appears as an entry in the media hub (MED-006). |
| **AMB-010** | P1 | **Efficiency:** playback is native in the browser process on a dedicated audio thread (e.g., `miniaudio`), with no web page or renderer process kept alive. Budgets on the M2 8 GB reference Mac: ≤ **15 MB** extra memory and ≤ **1% CPU** while playing a 3-sound mix; **zero** cost when stopped (decoders and buffers released). |
| **AMB-011** | P1 | Player settings and saved mixes sync: the player's preferences with the settings data type; saved mixes, custom YouTube sources and the default mix with their own type ("Ambient mixes", end to end encrypted, last writer wins per mix, deletes win over older edits, no duplicates on the first sync). What is playing is never synced; local music library paths are device-local and never synced. |
| **AMB-012** | P1 | Privacy: bundled sounds and local music make no network requests; nothing about listening is logged or transmitted. |
| **AMB-013** | P2 | While playing, the button shows a subtle animated level indicator (static when "reduce motion" is on). |

---

## 14. Extensions

> Extension support depends on what CEF exposes. **Compatibility MUST be verified and tracked per extension**; it is never assumed.

| ID | Pri | Requirement |
|---|---|---|
| **EXT-001** | P1 | Support Chrome **Manifest V3** extensions to the extent CEF's Chrome style supports them. Installation from the Chrome Web Store and from local unpacked folders (developer mode). |
| **EXT-002** | P1 | Extension management page (`veyra://extensions`): enable/disable, remove, details, permissions, site access ("on click", "on specific sites", "on all sites"), allow in private. |
| **EXT-003** | P1 | Extension toolbar actions and popups surfaced in Veyra's own toolbar (pin/unpin to toolbar, overflow menu). If CEF's API cannot surface this with a custom toolbar, document the fallback (ADR-002). |
| **EXT-004** | P1 | Extension permission warnings shown at install and on permission increase, in Veyra UI. |
| **EXT-005** | P1 | Maintain `docs/EXTENSIONS_COMPAT.md`: tested extensions with status (works / partial / broken) and Veyra version. **Must-have (developer's daily set, tested every release): Bitwarden, Dark Reader, Google Translate** (including toolbar pop-up, selection pop-up translation, and full-page translate). Secondary: 1Password, uBlock Origin Lite, React/Vue DevTools. |
| **EXT-010** | P0 | Veyra MUST NOT load extensions registered for other browsers (e.g., the Windows registry keys `Software\Google\Chrome\Extensions`, external extension JSON files, or policies meant for Google Chrome). Only extensions the user installs in Veyra are loaded. Found in the Phase 1 spike (ADR-002 findings). |
| **EXT-009** | P1 | Extension toolbar pop-ups and in-page pop-ups (e.g., Google Translate's selection bubble, Bitwarden's autofill menu) MUST render and position correctly in Veyra's custom UI, including with vertical tabs and the right-side panel open. |
| **EXT-006** | P1 | Extensions update automatically from their source; updates are disabled for unpacked extensions. |
| **EXT-007** | P1 | Extensions run with Chromium's extension process isolation; Veyra MUST NOT grant extensions privileges beyond what Chromium grants (no access to `veyra://` pages, the UI bridge, sync keys or AI keys). |
| **EXT-008** | — | Note: Manifest V2 is removed upstream in Chromium; full uBlock Origin (MV2) is not available. Veyra's built-in Shields (Section 16) replace it. |
| **EXT-011** | P1 | Each extension button has a menu (right-click, the context-menu key or Shift+F10): the extension's name, "Options" when it has an options page, site access (on click / on this site / on all sites) where Chromium allows it, "Manage extension" (its details page) and "Remove from Veyra…" (Chromium's own confirmation and uninstall). Keyboard accessible. |

---

## 15. Security

### 15.1 Security Invariants (non-negotiable, tested on every build)

| ID | Pri | Invariant |
|---|---|---|
| **SEC-001** | P0 | The Chromium **sandbox MUST be enabled** for renderer, GPU and utility processes in all release and test builds. `--no-sandbox` and equivalents MUST NOT be present. Automated test asserts sandbox status per process. |
| **SEC-002** | P0 | **Site isolation** (site-per-process) MUST be enabled and MUST NOT be relaxed to save memory. |
| **SEC-003** | P0 | Dangerous switches MUST NOT be used in release builds: `--disable-web-security`, `--ignore-certificate-errors`, `--allow-running-insecure-content`, `--disable-site-isolation-trials`, `--remote-debugging-port` (test builds only, bound to 127.0.0.1). A CI check scans source and launch arguments. |
| **SEC-004** | P0 | **Certificate validation** uses Chromium's verifier (Chrome Root Store, Certificate Transparency enforcement, HSTS preload list). Veyra MUST NOT auto-accept certificate errors in `OnCertificateError` or any equivalent. |
| **SEC-005** | P0 | Certificate error interstitials follow Chromium behavior: HSTS/pinned sites have **no** bypass; other errors may be bypassed only via an explicit, non-default "Advanced → Proceed" flow. |
| **SEC-006** | P0 | Web content and extensions MUST NOT be able to access the internal UI bridge, `veyra://` pages, local files outside user-granted access, secrets, or other profiles' data. |
| **SEC-007** | P0 | All internal pages are served with a strict Content Security Policy (no `unsafe-inline` scripts, no `unsafe-eval`, no remote origins). |
| **SEC-008** | P0 | No remote code execution paths: Veyra never downloads and executes code outside the signed update mechanism (filter lists are data, parsed by a hardened parser). |
| **SEC-009** | P0 | Browser-process message handlers treat every message from renderers/UI as untrusted: validate types, sizes, ranges, origins; fail closed. |

### 15.2 Secure Navigation & Web Security

| ID | Pri | Requirement |
|---|---|---|
| **SEC-020** | P0 | **HTTPS-First** by default: try HTTPS upgrade for typed/navigated HTTP URLs, fall back with a warning page. Optional **HTTPS-Only** mode (strict). Exceptions for `localhost` and private network addresses. Built (0.3.7): typed public hosts default to https:// (url_input); Chromium's HTTPS-Upgrades try https and fall back silently; the opt-in setting **"Always use secure connections"** (`security.httpsOnly`, default off; `app/features/httpsonly`, `docs/design/https-only.md`) holds every plain http:// main-frame navigation to a public host, tries its https:// address and otherwise shows the warning page `veyra://insecure-site/` ("Continue to site", remembered per host for the session, at most 24 h; "Go back"). Exempt: localhost/loopback, private and link-local addresses, 100.64.0.0/10 and `*.ts.net` (Tailscale), `.local`/`.internal`/`.test`/`.lan`/`.home.arpa` and single-label names. |
| **SEC-021** | P0 | Mixed content: block active mixed content, auto-upgrade passive mixed content (Chromium defaults). |
| **SEC-022** | P0 | **Secure DNS (DNS-over-HTTPS)** configurable: off / automatic (use provider of the OS resolver if supported) / secure with a chosen provider (Cloudflare, Quad9, Mullvad, NextDNS, custom URL). **Default: secure with Quad9** (privacy audit P7, 2026-12-13): applied once to fresh installs and to installs whose user never chose; a user's choice and policy-managed settings are never overwritten. Secure mode never falls back to plain DNS: when the provider cannot be reached (captive Wi-Fi, a network blocking DoH) or a name is only known on the local network / Tailscale, the error page says so and links to the setting. |
| **SEC-023** | P0 | Pop-up blocking (Chromium default) with an omnibox indicator and per-site exceptions. |
| **SEC-024** | P0 | External protocol handlers (e.g., `zoommtg://`, `vscode://`) prompt before launching, with "always allow for this site" option. |
| **SEC-025** | P0 | File URLs: `file://` access cannot be granted to web origins; downloads open via OS with MOTW/quarantine. |
| **SEC-026** | P1 | Address bar anti-spoofing: full-screen notifications, URL shown in popups, elision rules that always keep the registrable domain visible. |
| **SEC-027** | P1 | Private Network Access protections (Chromium) remain enabled. |

### 15.3 Per-Site Permissions & Cookie Controls

| ID | Pri | Requirement |
|---|---|---|
| **PERM-001** | P0 | Permission prompts for: camera, microphone, location, notifications, clipboard read, MIDI, USB/HID/Serial/Bluetooth, screen share, window management, local fonts, storage access, protocol handlers, automatic downloads, pop-ups, sound, idle detection. |
| **PERM-002** | P0 | Prompts are anchored to the omnibox (not modal over content), show the requesting **origin**, and are dismissible without granting. "Allow this time" / "Allow on every visit" / "Don't allow". |
| **PERM-003** | P0 | Per-site settings page (`veyra://settings/site/<origin>`) and global defaults page listing every permission; reset per site. |
| **PERM-004** | P1 | Quiet notification prompts by default (chip instead of bubble); notification permission requests blocked on sites with abusive patterns (Chromium quieter UI). |
| **PERM-005** | P1 | Auto-revoke permissions for sites not visited in 60 days (configurable), with a review list. |
| **PERM-006** | P0 | Cookie controls: block third-party cookies by default; per-site allow/block/clear-on-exit; "clear cookies and site data when closing all windows" global option with allow-list. |
| **PERM-007** | P0 | Cookie & site data viewer per site (cookies, localStorage, IndexedDB, cache size) with delete. |
| **PERM-008** | P1 | macOS TCC integration: camera/mic/screen-recording/location usage descriptions in Info.plist; if the OS permission is denied, show guidance linking to System Settings. Windows privacy settings equivalent guidance. |

### 15.4 Threat Model (summary; full version in `docs/THREAT_MODEL.md`)

| Threat actor | Examples | Primary mitigations |
|---|---|---|
| Malicious website | Exploits, phishing, UI spoofing, prompt injection into AI | Chromium sandbox & site isolation, Safe Browsing (optional), anti-spoofing UI, AI content treated as untrusted (Section 20.4) |
| Network attacker | MITM, downgrade, DNS spoofing | Chromium cert verification, HSTS, HTTPS-First, DoH, TLS 1.3 to sync server with optional pinning |
| Malicious/compromised extension | Data theft | MV3 permission model, site access controls, no access to Veyra internals |
| Compromised sync server | Read or tamper with synced data | End-to-end encryption, authenticated encryption with bound metadata, rollback detection (Section 18.4) |
| Stolen/lost device | Access to local data | OS disk encryption (recommended), secrets in OS keystore, OS re-auth to reveal passwords, remote device revocation |
| Malicious update | Code execution | Signed update manifests and packages (Ed25519) independent of TLS; OS code signing and notarization once enabled (UPD-010) |
| Supply chain | Compromised dependency | Pinned versions with hashes, SBOM, minimal dependencies, update review |

### 15.5 Secure Development

| ID | Pri | Requirement |
|---|---|---|
| **SEC-040** | P1 | Fuzz targets (libFuzzer) for: sync protocol decoding, filter-list parsing integration, UI bridge message parsing, theme file parsing, bookmark HTML import. |
| **SEC-041** | P1 | SBOM generated per release (CycloneDX or SPDX). |
| **SEC-042** | P0 | Security-sensitive changes (IPC/bridge, sync crypto, permissions, AI context, updater, password storage) require an explicit security checklist in the PR description. |
| **SEC-043** | P0 | **Chromium security updates:** track CEF releases; ship an update within **7 days** of a Chromium Stable security release that fixes High/Critical issues, and within **72 hours** for actively exploited ("in the wild") vulnerabilities. |
| **SEC-044** | P1 | Dependency vulnerability monitoring (e.g., GitHub Dependabot / OSV scanner) for all non-Chromium dependencies, including the sync server. |

---

## 16. Privacy, Anti-Tracking & Content Blocking (Shields)

### 16.1 No Telemetry & Minimal Outbound Traffic

| ID | Pri | Requirement |
|---|---|---|
| **PRIV-001** | P0 | **No analytics or telemetry.** No usage metrics, no UMA/UKM, no field trials/variations, no install pings, no unique installation identifiers. |
| **PRIV-002** | P0 | Every outbound request initiated by Veyra itself (not by a web page) MUST be listed in `docs/NETWORK_ENDPOINTS.md` with purpose, frequency, data sent, and the setting that disables it. |
| **PRIV-003** | P0 | Automated privacy test: launch a fresh profile, idle 10 minutes, open NTP and settings, close. Capture all traffic. Any request not on the allow-list fails the build. |
| **PRIV-004** | P0 | Chromium/Google background services are disabled or replaced per the table below. |

| Chromium service | Contacts | Veyra policy |
|---|---|---|
| UMA metrics, UKM, crash upload to Google | Google | **Disabled** |
| Variations / field trials | Google | **Disabled** |
| Google Translate | Google | **Disabled**, replaced by Veyra Translation |
| Spell-check dictionary download | Google | **Replaced** by OS native spell checker |
| Safe Browsing | Google | **Optional** (Section 16.4) |
| Component updater | Google | **Disabled**, except CRLSet (security) and Widevine (if enabled); each listed and toggleable. Mirroring via own server is P2. *Implemented 2026-12-13 (ADR-0017): Chromium's updater can reach nobody (`url-source` = refused loopback port); CRLSet and PKI Metadata (CT log list) come from the user's update feed (R9), Google-signed files relayed by the owner's server; Widevine stays off.* |
| Search suggestions | Chosen search engine | On (normal), off (private); toggleable |
| Network prediction / preloading | Visited sites | "Standard" preloading toggleable (default on in normal windows, off in private); "Extended" disabled |
| Privacy Sandbox (Topics, Protected Audience, Attribution Reporting, Shared Storage) | — | **Disabled** |
| Push messaging (Web Push via FCM) | Google FCM | **Not available** — known gap (no Google push keys) |
| Web Speech API recognition | Google | **Not available** — known gap |
| Media Router / Cast | Google | **Disabled** (P3 revisit) |
| Autofill server predictions, password leak check | Google | **Disabled**; optional HIBP k-anonymity check (P2) |
| Geolocation | OS location services | Allowed via OS provider, per-site permission |

### 16.2 Anti-Tracking

| ID | Pri | Requirement |
|---|---|---|
| **PRIV-010** | P0 | Block third-party cookies by default; storage partitioning and CHIPS remain enabled (Chromium). |
| **PRIV-011** | P0 | Block known trackers at the network level via tracker lists (EasyPrivacy, and similar) in the Shields engine. |
| **PRIV-012** | P0 | **Strip tracking parameters** from navigated URLs (utm_*, fbclid, gclid, msclkid, mc_eid, igshid, etc.), using a maintained list, with per-site exceptions. |
| **PRIV-013** | P0 | Send **Global Privacy Control** (`Sec-GPC: 1`, `navigator.globalPrivacyControl`) by default; configurable. |
| **PRIV-014** | P0 | Referrer policy defaults to `strict-origin-when-cross-origin` (Chromium default) — optionally stricter cross-site trimming. |
| **PRIV-015** | P0 | WebRTC IP handling: do not expose local/private IP addresses to sites by default (`default_public_interface_only` or mDNS obfuscation as supported). |
| **PRIV-016** | P1 | Bounce-tracking mitigation and redirect-tracker skipping (known tracking redirectors → direct destination) where possible. |
| **PRIV-017** | P1 | **Cookie-consent banner handling:** hide/auto-reject consent banners via filter lists (e.g., EasyList Cookie). Prefer "reject" behavior; never auto-"accept all". |
| **PRIV-018** | P2 | Fingerprinting mitigations that do not break sites (e.g., reduce entropy of rarely-needed APIs); each mitigation togglable and tested for breakage. Aggressive mode is Experimental. |
| **PRIV-019** | P1 | Privacy report (`veyra://privacy-report`): trackers/ads blocked over time, top blocked domains, per-site counts — computed and stored locally only. |
| **PRIV-020** | P1 | "Forget this site": one action removes history, cookies, storage, permissions, cache for a site. |
| **PRIV-021** | P1 | No hyperlink-auditing pings: clicking a link with a `ping` attribute sends nothing besides the navigation (`enable_a_ping` off in every profile and private windows). |
| **PRIV-022** | P1 | Chromium's own copies of browsing records (History, Top Sites, Shortcuts, Network Action Predictor, **Favicons**, Sessions and **Sessions_Encrypted**) are removed at startup, so records deleted in Veyra do not survive there. "Clear browsing data" (cookies or cache) and the history time-range deletes also remove Chromium's hidden lists of visited sites (`Network/Network Persistent State`, `Network/Reporting and NEL`, `Network/TransportSecurity`, `DIPS`, `Shared Dictionary`, ...) in full at the next start, before Chromium opens them; the dialogs say so. "Cookies" also clears site storage (Local Storage, Session Storage, IndexedDB, Cache Storage, service workers, File System, storage buckets): at once for the sites Veyra finds (open tabs and the storage indexes on disk), and website-only stores in full at the next start (stores shared with Veyra's own pages or extensions are kept); for all time. Deleting history also clears Chromium's per-site visit records in the profile preferences (site and media engagement and similar lists), in full. |
| **PRIV-023** | P1 | Web pages without camera/microphone permission never learn the names or ids of cameras, microphones and speakers (`enumerateDevices` answers like Chrome without permission: one entry per kind, empty label and ids), on every platform. |

### 16.3 Ad & Tracker Blocking Engine (Shields)

| ID | Pri | Requirement |
|---|---|---|
| **SHLD-001** | P0 | Built-in content blocker supporting **EasyList / Adblock Plus / uBlock Origin filter syntax**: network rules, exceptions, `$domain`, `$third-party`, resource types, redirect resources, and **cosmetic filtering** (element hiding). Recommended engine: `adblock-rust` (ADR-005). |
| **SHLD-002** | P0 | Default lists: EasyList, EasyPrivacy, uBlock Origin filters (subset), Peter Lowe's list, EasyList Cookie; user can add regional lists and custom URLs. |
| **SHLD-003** | P0 | Lists update automatically (default every 24 h) with ETag/If-Modified-Since; failures keep the last good version; a bundled snapshot ships with each release for first launch. |
| **SHLD-004** | P0 | **Per-site Shields toggle** in the omnibox: on/off for the site, counts of blocked items, "site broken? disable for this site" one-click. |
| **SHLD-005** | P0 | Blocking levels: Off / **Standard (default)** — ads, trackers, cookie banners, no breakage-prone rules / **Aggressive** — also first-party trackers and annoyances, switchable in settings (globally) and per site. |
| **SHLD-011** | P0 | **Custom allowlist and blocklist:** sites where Shields are always off, and domains/hosts always blocked; editable in settings, importable/exportable, synced (SHLD-010). |
| **SHLD-006** | P1 | Scriptlet injection (uBO-style scriptlets) to handle advanced ad patterns (e.g., video ads), injected into isolated worlds where possible. |
| **SHLD-007** | P1 | Custom rules editor with syntax validation; element picker ("block element") for cosmetic rules. |
| **SHLD-008** | P0 | Performance: per-request match p99 ≤ **0.5 ms**; engine memory ≤ **40 MB** with default lists; list compilation off the UI thread and cached in a serialized form to avoid recompiling at startup. |
| **SHLD-009** | P1 | Blocking hooks into requests in the most efficient available path; interception overhead measured in Phase 1 and documented (CEF resource request handler vs. alternatives). |
| **SHLD-010** | P1 | Shields exceptions and custom rules sync across devices. |

### 16.4 Safe Browsing (malware/phishing protection)

| ID | Pri | Requirement |
|---|---|---|
| **SAFE-001** | P1 | Phishing and malware protection from **local lists** (ADR-0016; Google Safe Browsing is not used, ADR-0008 superseded): Veyra downloads public lists of known phishing and malware addresses (malware-filter "phishing-filter" and "urlhaus-filter" online, every 12 h, no redirects, last good copy kept), keeps them on the computer and checks every http(s) navigation of a tab (main frame and subframes, redirects included, normal and private windows) against them locally. Nothing about the visited address ever leaves the computer. Host entries cover subdomains; address entries match only that address; big shared hosts (public suffixes, hosting roots, google.com, github.com, blogspot.com, ...) are never flagged wholesale. Never "Enhanced Protection"-style lookups. |
| **SAFE-002** | P1 | **On by default**, per profile: Settings → Privacy and security → Dangerous sites turns it off and shows the lists (name, size, last update, "Update now"). No first-run question: only two list downloads a day leave the computer (docs/NETWORK_ENDPOINTS.md R21). |
| **SAFE-003** | P1 | A listed site is never loaded: the tab shows a full-page warning (`veyra://dangerous/`, red, UI-041) "Dangerous site: <host> is on a list of phishing / malware sites" with **"Go back (recommended)"** as the main action and a small "Continue anyway" (remembered for that host for the session, in memory only). A listed subframe is blocked quietly. |
| **SAFE-004** | P1 | **Clipboard command warning** (ADR-0018; against "ClickFix" pages: a fake "verify you are human" check puts a command on the clipboard and asks the user to paste it into Win+R, Run, Terminal or PowerShell). When a web page (the active tab's page, http/https/file) puts text on the system clipboard, Veyra checks the first 8 KB on the computer. A **hidden or clearly harmful command** (shell or launcher with obfuscation, encoded commands, download-and-run from a raw or numeric address or the temp folder, LOLBins with remote targets, fake verification comments; macOS `base64 -d \| bash`, `curl \| osascript`, `xattr -c`) is **removed from the clipboard** and a red notice on that tab names the site and says never to paste a command from a website; actions "Leave this site" and "Put it back". A **plain install command** (`curl … \| sh`, `irm … \| iex`) leaves the clipboard alone with an amber notice; actions "Clear clipboard" and "Don't warn on this site" (not in private windows). Normal text, code, package-manager commands and prose get nothing. Page full screen is left first. Settings → Privacy and security → Clipboard commands: on by default, per profile, with the allowed-sites list (hidden commands are removed on every site). The text and the address are never logged or sent anywhere; clipboard sharing (SYNC) never shares text rated harmful. |

---

## 17. Passwords, Passkeys & Autofill

> Strategy (decided 2026-11-21): **v1.0 relies on password-manager extensions** (e.g., Bitwarden, 1Password). The built-in manager (PWD-002..PWD-006) is post-1.0 and ships only when its security bar can be met.

| ID | Pri | Requirement |
|---|---|---|
| **PWD-001** | P1 | Third-party password manager extensions (Bitwarden, 1Password) MUST work, including autofill popups and their desktop-app integration where applicable. |
| **PWD-002** | P2 | Built-in password manager: save/update prompts, autofill on matching origins only (exact origin / PSL-aware rules, never on HTTP for HTTPS-saved credentials), generated strong passwords. |
| **PWD-003** | P2 | Password vault encrypted with a vault key stored in the OS keystore; **OS re-authentication** (Windows Hello / Touch ID / OS password) required to view, copy or export passwords. |
| **PWD-004** | P2 | Password sync uses a **separate key hierarchy** from other sync data and can be enabled independently. |
| **PWD-005** | P2 | Import from CSV (Chrome/Edge/Firefox/Bitwarden formats); export to CSV only after OS re-auth with a clear warning. (Note: Chrome on Windows uses app-bound encryption, so direct import is not possible — CSV is the supported path.) |
| **PWD-006** | P2 | Password health: reused, weak, and optionally breached (HIBP k-anonymity range API; opt-in). |
| **PWD-007** | P1 | **WebAuthn / passkeys:** hardware security keys (USB/NFC) and Windows Hello MUST work. macOS platform passkeys and iCloud Keychain integration depend on Apple entitlements for browsers — status Experimental until verified. |
| **PWD-008** | P2 | Address autofill (Chromium autofill as available in Chrome style) with local storage. |
| **PWD-009** | P3 | Payment card autofill (requires OS re-auth before fill; CVC never stored). |
| **PWD-010** | P1 | TOTP and passkeys stored in extensions or OS remain unaffected by Veyra features. |

---

## 18. Sync — Client

### 18.1 Goals

Fast (near-real-time), reliable (no data loss, eventual convergence), offline-first, and **end-to-end encrypted** — the server never sees plaintext URLs, titles, or settings.

### 18.2 Synced Data Types

| Data type | Pri | Ownership | Merge strategy |
|---|---|---|---|
| Bookmarks | P0 | Shared | Tree with stable GUIDs; parent + fractional-index ordering; per-field LWW by HLC; delete wins but recoverable 30 days; cycle-safe concurrent moves |
| History | P0 | Shared | Grow-only set of visits keyed by visit ID; deletions as tombstone rules (single URL, site, time range) |
| Open tabs / sessions | P0 | Per-device (each device writes only its own) | Owner-only writes → no conflicts; other devices read |
| Settings & preferences | P0 | Shared, with device-local exclusions | Per-key LWW by HLC |
| Send tab to device | P1 | Message | Queue item consumed and acknowledged by target; TTL 30 days |
| Saved tab groups, workspaces | P1 | Shared | Per-field LWW; membership as set |
| Themes | P1 | Shared | Per-theme LWW |
| Search engines & keywords | P1 | Shared | Per-entry LWW |
| Shields exceptions & custom filters | P1 | Shared | Per-entry LWW |
| Reading list | P1 | Shared | Per-entry LWW |
| Ambient player mixes & settings | P1 | Shared (music library paths device-local) | Per-entry LWW |
| Passwords | P2 | Shared (separate key) | Per-entry LWW + version history |
| AI provider configuration (excluding keys by default) | P2 | Shared | Per-entry LWW; API keys syncable only under the password-vault key, opt-in |
| AI chat history | P3 | Shared, opt-in | Append-only |
| Site permissions | P2 | Device-local by default; opt-in sync | Per-entry LWW |
| Extensions list | P3 | Shared | Set with per-device enable state |

Device-local settings (never synced): window sizes, download folder path, hardware acceleration, per-device performance settings, OS integration settings, local file paths.

### 18.3 Sync Requirements

| ID | Pri | Requirement |
|---|---|---|
| **SYNC-001** | P0 | Sync is optional and per-profile; each data type can be toggled individually. |
| **SYNC-002** | P0 | Changes are written locally first (outbox in SQLite) and uploaded asynchronously; local UI never waits for the network. |
| **SYNC-003** | P0 | Near-real-time propagation: the server notifies connected clients over a persistent connection (WebSocket or SSE); fallback to polling (e.g., every 60 s, backing off when idle). |
| **SYNC-004** | P0 | **Latency targets (p95, both devices online):** ≤ 1 s on LAN, ≤ 3 s over the internet, from local change to visible on the other device. |
| **SYNC-005** | P0 | Initial sync of 10,000 bookmarks + 100,000 history visits completes in ≤ 60 s and does not block browsing. |
| **SYNC-006** | P0 | Incremental sync uses server sequence numbers (per collection); clients fetch only changes since their last acknowledged sequence. |
| **SYNC-007** | P0 | Uploads are **idempotent** (client-generated operation IDs); retried requests never duplicate data. |
| **SYNC-008** | P0 | Timestamps use **Hybrid Logical Clocks (HLC)** to tolerate clock skew between devices; ties broken deterministically by device ID. |
| **SYNC-009** | P0 | Sync status in the UI: synced / syncing / offline / paused / error, last successful sync time, and "Sync now". Errors are actionable ("Server unreachable", "Device revoked", "Key mismatch"). |
| **SYNC-010** | P0 | `veyra://sync-internals`: per-collection sequence, outbox size, last errors, conflict log, device list, re-sync and reset controls. |
| **SYNC-011** | P1 | "Tabs from other devices" view in sidebar, NTP widget, and history page; open one tab, a whole window, or a tab group. |
| **SYNC-012** | P1 | "Send tab to device" from tab/link context menu; arrival shown as a non-intrusive notification on the target. |
| **SYNC-013** | P1 | Bandwidth efficiency: batch uploads, compress payloads before encryption (zstd), and pad ciphertext to size buckets. |
| **SYNC-014** | P1 | Sync respects metered connections (Windows) / Low Data Mode (macOS): defer history bulk sync, keep tabs/bookmarks sync. |
| **SYNC-015** | P1 | Synced history retention limit separate from local retention (default 90 days synced). |
| **SYNC-018** | P1 | **Mirrored tab groups**: a tab group can be marked "Mirror on all devices"; its tabs open, close, move and navigate (and the group is renamed / recolored) on every device of the account that syncs the profile, end to end encrypted; all other tabs stay local. Remote changes never take the focus or reload the tab the user is on; remote tabs open asleep. Opt-in per group, per-type switch in Settings → Sync, never in private windows. |
| **SYNC-019** | P1 | **Universal clipboard**: text, links and images copied in Veyra can be pasted on the user's other devices within seconds, end to end encrypted (per-profile sync type, on by default when the profile syncs; optional "Also share copies from other apps while Veyra is open", off by default). Never shares copies from password fields, Veyra's password manager or private windows. Only the newest item matters: it expires after an hour and never overwrites something copied locally after it. |
| **SYNC-050** | P1 | **Pinned tabs on every device**: the pinned tabs of a profile's normal windows are the same on every device of the account that syncs the profile, in near real time, end to end encrypted (per-profile sync type "Pinned tabs", on by default when the profile syncs): pinning, unpinning, closing, reordering and navigating a pinned tab follows. Remote changes never take the focus or reload the tab the user is on; new pinned tabs open asleep in the main window. Private windows and ghost tabs never take part. The first sync merges pinned tabs of the same page (no duplicates); session restore never duplicates a synced tab. Only web (http/https) pages sync; Veyra's own pages (including the workspace pages: kanban, canvas, mind map, dashboard, pomodoro) and local files stay local. |

### 18.4 End-to-End Encryption

| ID | Pri | Requirement |
|---|---|---|
| **SYNC-020** | P0 | All synced records are encrypted on the client with **XChaCha20-Poly1305** (libsodium) before upload. The server stores only ciphertext and minimal routing metadata. |
| **SYNC-021** | P0 | Key hierarchy: a random 256-bit **Account Root Key (ARK)** generated on the first device; per-collection keys derived via a KDF (libsodium `crypto_kdf`/HKDF-BLAKE2b). |
| **SYNC-022** | P0 | The ARK is protected by: (a) the OS keystore on each enrolled device, and (b) a **recovery key/passphrase** — passphrase-derived key via **Argon2id** (moderate+ parameters) wraps the ARK; the wrapped ARK is stored on the server. The passphrase never leaves the device. |
| **SYNC-023** | P0 | Additional authenticated data binds each ciphertext to (collection, record ID, record version) to prevent record swapping or replay across records. |
| **SYNC-024** | P0 | Record IDs that would reveal content (e.g., URL-derived IDs for history deduplication) are computed as keyed hashes (HMAC/BLAKE2b keyed) so the server cannot learn URLs. |
| **SYNC-025** | P0 | **Device enrollment** by pairing: a new device is approved from an existing device by scanning a QR code or entering a short code; key exchange via X25519 with a short authentication string shown on both devices. Alternative: enter the recovery passphrase. |
| **SYNC-026** | P0 | Server authentication: each device has an **Ed25519 device key**; the server issues short-lived access tokens after a signed challenge. No passwords stored on the server. |
| **SYNC-027** | P0 | **Device revocation** from any enrolled device or the server CLI: revoked device tokens stop working immediately; optional key rotation re-encrypts collections with new keys. |
| **SYNC-028** | P1 | **Rollback/withholding detection:** clients remember the highest server sequence seen per collection and warn if the server presents an older state. |
| **SYNC-029** | P0 | A **recovery kit** (printable PDF or text with the recovery key) is offered at setup; losing all devices and the recovery key means data is unrecoverable — this is stated clearly. |
| **SYNC-030** | P1 | Crypto code is isolated in one module with test vectors, and reviewed against libsodium best practices; no custom cryptographic primitives. |

### 18.5 Offline Operation, Conflicts & Recovery

| ID | Pri | Requirement |
|---|---|---|
| **SYNC-040** | P0 | Full functionality offline; all changes queue in the outbox and sync automatically on reconnect (exponential backoff with jitter, max 5 min). |
| **SYNC-041** | P0 | Conflict resolution is **automatic and deterministic** per data type (Section 18.2); all devices converge to the same state. |
| **SYNC-042** | P0 | **Bookmarks specifics:** concurrent renames → newest HLC wins per field; concurrent moves → deterministic order, cycles prevented by rejecting the move that would create a cycle (item placed in "Recovered items"); delete vs. edit → delete wins, item recoverable from "Recently deleted"; first-sync merge deduplicates identical folders/bookmarks (same URL + same parent path). |
| **SYNC-043** | P0 | **History specifics:** visits are merged as a union; "delete history" creates tombstone rules applied on all devices, including visits that arrive later from offline devices and fall inside a deleted range. |
| **SYNC-044** | P0 | Conflict log records every non-trivial resolution (what, which devices, which value won) and is viewable in `veyra://sync-internals`. |
| **SYNC-045** | P1 | **Recovery:** "Restore bookmarks from snapshot" — clients keep daily local snapshots of bookmarks for 30 days; the server keeps versioned snapshots (Section 19). |
| **SYNC-046** | P1 | "Reset sync": wipe server data for this account and re-upload from this device (with confirmation and automatic backup). |
| **SYNC-047** | P0 | Schema evolution: records carry a schema version; clients ignore unknown fields but preserve them when re-uploading (forward compatibility); protocol version negotiated at connect time. |
| **SYNC-048** | P0 | Tombstones are retained long enough for devices offline up to **90 days**; a device offline longer performs a full resync with merge. |
| **SYNC-049** | P0 | Deterministic sync simulation tests (Section 27.3) prove convergence under partitions, reordering, duplication, clock skew and crashes. |

---

## 19. Sync — Self-Hosted Server

### 19.1 Deployment

| ID | Pri | Requirement |
|---|---|---|
| **SRV-001** | P0 | Ships as a Docker image plus `docker-compose.yml`; single command to start on the mini PC. |
| **SRV-002** | P0 | Persistent data on a named volume; server is stateless otherwise (restart-safe). |
| **SRV-003** | P0 | Encrypted transport is mandatory for all client connections. **Decided setup: Tailscale/WireGuard** private network — devices reach the mini PC from anywhere without exposing ports to the internet. The server still serves HTTPS inside the tailnet (e.g., Tailscale-issued certificates). A public reverse proxy (Caddy) remains a documented alternative, not the default. |
| **SRV-004** | P1 | Optional certificate/public-key pinning of the sync server in the client. |
| **SRV-005** | P0 | Resource budget: idle RAM ≤ **100 MB**, negligible idle CPU; handles at least 10 devices comfortably on mini-PC hardware. |
| **SRV-006** | P0 | Health endpoint (`/healthz`) and structured logs (no plaintext user data — there is none, but also no IP-to-record correlation logs beyond what is needed). |
| **SRV-007** | P0 | Admin via CLI inside the container: create setup token, list devices, revoke device, storage stats, compact, export backup, verify integrity. Admin API is not exposed on the network. |

### 19.2 Server Behavior

| ID | Pri | Requirement |
|---|---|---|
| **SRV-010** | P0 | Zero-knowledge storage: records stored as opaque ciphertext blobs with collection, record ID (keyed hash), version, server sequence, size, timestamps. |
| **SRV-011** | P0 | API (versioned `/v1`): device enrollment (setup token for first device, pairing for subsequent), challenge-response auth, per-collection `changes since` fetch, batched idempotent uploads, key-bundle storage, and a notification stream (WebSocket/SSE). |
| **SRV-012** | P0 | Optimistic concurrency: uploads include the record's expected version; conflicts are returned to the client for merge (server never merges plaintext). |
| **SRV-013** | P0 | Rate limiting and payload size limits per device; request validation; failed-auth lockout with backoff. |
| **SRV-014** | P0 | **Backups:** automatic nightly snapshots of the database (consistent SQLite online backup), retention 30 days, optional copy to another disk/NAS (e.g., restic). Restore procedure documented and tested. |
| **SRV-015** | P0 | Database migrations are versioned, automatic on start, and tested; the server refuses to start on an unknown newer schema. |
| **SRV-016** | P1 | Compaction: remove superseded record versions and expired tombstones per retention policy. |
| **SRV-017** | P2 | Optional self-hosted endpoints on the same box: crash-report collector (Crashpad minidump upload), update feed hosting, filter-list mirror. |
| **SRV-018** | P0 | Server stack (decided 2026-11-21, recorded in **ADR-003**): **Go** (single static binary, standard-library HTTP, maintained WebSocket library) with **SQLite (WAL)** storage; protobuf messages shared with the client from `proto/`. PostgreSQL is not needed at single-user scale. |

---

## 20. Built-in AI Assistant

### 20.1 Providers & Models

| ID | Pri | Requirement |
|---|---|---|
| **AI-001** | P1 | First-class providers (developer's set): **Anthropic (Claude)**, **OpenAI**, **Google Gemini**, **DeepSeek**, **OpenRouter**, and **local OpenAI-compatible endpoints** (**Ollama / LM Studio**, e.g., on the mini PC). Any other OpenAI-compatible endpoint (e.g., Mistral) can be added as a custom provider. |
| **AI-002** | P1 | Per provider: **enable/disable toggle**, API key, base URL, optional custom headers, organization/project ID, timeout, and per-model enable/disable. Disabled providers and models never appear in pickers and never receive requests. |
| **AI-009** | P1 | **Test button** per provider: sends a minimal request (or lists models) and reports success, latency, the model answering, or a clear error (invalid key, quota, unreachable host, TLS error). The test never sends page content. |
| **AI-003** | P1 | Model lists fetched from each provider's models endpoint where available; users can add custom model IDs. **Model IDs are never hardcoded in logic** — defaults live in a configuration file that can be updated without code changes. |
| **AI-004** | P1 | **Per-task model selection**: e.g., a fast/cheap model for translation and quick summaries, a strong model for analysis and multi-tab comparison; a per-chat model switcher. |
| **AI-005** | P1 | Fallback order: if a provider fails (outage, rate limit), optionally retry with the next configured provider/model, with UI notice. |
| **AI-006** | P1 | API keys stored only in the OS keystore; never in plaintext, logs, sync (unless explicitly opted-in under the vault key), or crash dumps. |
| **AI-007** | P1 | Usage & cost tracking per provider/model (tokens in/out, estimated cost from configurable price table); optional monthly budget with warning and hard stop. |
| **AI-008** | P1 | Streaming responses (SSE) with cancel; responses render Markdown (sanitized — no raw HTML execution), code blocks with copy, tables. |

### 20.2 AI Panel & Context

| ID | Pri | Requirement |
|---|---|---|
| **AI-010** | P1 | AI chat lives in the **right-side panel** by default (resizable; vertical tabs stay visible on the left), toggled by shortcut; it can also pop out to a separate window. |
| **AI-011** | P1 | **When the chat is opened, Veyra makes page context available:** the active tab's extracted content plus the list of **all open tabs** (title + URL) in the current window/profile. Full content of other tabs is included when the user selects them, `@mentions` them, or toggles "All tabs". |
| **AI-012** | P1 | **Context chips** show exactly what will be sent (each tab as a removable chip, with estimated token count) **before** sending. Nothing is sent until the user submits a message. |
| **AI-013** | P1 | Content extraction: Readability-based main-content extraction in an isolated world; fallback to visible text; selection-only mode; YouTube/video transcripts when available on the page; PDFs via the PDF viewer's text layer. |
| **AI-014** | P1 | Sleeping (discarded) tabs: use cached extracted text from the tab's last load if available (kept in memory, size-limited); otherwise offer "load tab to include it". |
| **AI-015** | P1 | Long contexts: automatic chunking and map-reduce summarization when content exceeds the model's context budget; the user is told when content was condensed. |
| **AI-016** | P1 | Answers cite their sources (tab chips / quoted passages); clicking a citation focuses the tab and highlights the passage where possible. |
| **AI-017** | P1 | Chat history stored locally per profile (encrypted at rest with a key in the OS keystore), searchable, deletable; per-chat "don't save". |
| **AI-018** | P1 | **Assistant context:** a user-editable text (typed in settings or uploaded as `.txt`/`.md`) sent as the system prompt, telling the assistant what it is, where it lives (inside the Veyra browser, with access to the context the user shares), and what is expected of it (tone, format, language, priorities). Veyra ships a sensible default. Multiple named contexts can be saved, each with an **enable/disable** toggle; one is active by default and it can be switched or turned off per chat. Contexts are stored locally and sync with the AI configuration (P2). |
| **AI-019** | P1 | Per-provider/model override of the assistant context (e.g., shorter context for small local models). |

### 20.3 AI Features

| ID | Pri | Requirement |
|---|---|---|
| **AI-020** | P1 | **Summarize page** (short / detailed / bullet key points) — one click from toolbar, omnibox chip, or context menu. |
| **AI-021** | P1 | **Summarize / compare all tabs** or selected tabs (e.g., "compare these 5 products"), with a structured table output option. |
| **AI-022** | P1 | **Ask about this page** (Q&A over page content). |
| **AI-023** | P1 | **Selection actions:** explain, summarize, translate, rewrite (tone/length), define. |
| **AI-024** | P1 | **Search help:** refine/expand a query, suggest search terms, and summarize a search results page that the user has open. |
| **AI-025** | P1 | **Fast AI translation** (integrates with Section 21) — translate page or selection with an LLM, streaming segment by segment. |
| **AI-026** | P2 | Analysis tools: extract tables/data from a page to CSV/Markdown, explain code on a page, summarize long PDFs by section. |
| **AI-027** | P2 | Prompt library: saved custom prompts/actions (e.g., "TL;DR in Arabic", "Find counterarguments") callable from the palette and context menu. |
| **AI-028** | P2 | Writing assist in text fields (rewrite/fix grammar) — only on explicit invocation, never auto-reads fields. |
| **AI-029** | P3 | AI tab grouping suggestions and history Q&A ("what was that article about X last week?") using the opt-in local index (HIS-006). |

### 20.4 AI Safety, Privacy & Prompt-Injection Defense

| ID | Pri | Requirement |
|---|---|---|
| **AI-040** | P1 | **No implicit data sending:** page content is sent to a provider only when the user submits a request. No background AI processing of pages. |
| **AI-041** | P1 | **Private windows' tabs are never included** unless the chat is opened inside that private window, and private chats are never saved. |
| **AI-042** | P1 | **Sensitive-site exclusion list** (default: banking, password managers, health portals, email — editable). Tabs from excluded sites are listed but their content is never included without an explicit per-request override. |
| **AI-043** | P1 | **Form field values, password fields, and payment fields are never extracted.** |
| **AI-044** | P1 | **Page content is untrusted:** content is wrapped and labeled as untrusted data in prompts; the assistant has **no ability to act** on pages (no clicking, typing, submitting, navigating automatically) in v1. Any suggested action (e.g., "open this link") requires a user click. |
| **AI-045** | P1 | Model output is rendered as sanitized Markdown; links in answers show their real destination; no auto-loading of remote images in answers. |
| **AI-046** | P1 | Clear indicator of which provider/model receives data, and a "local only" mode that restricts AI to local endpoints (e.g., Ollama on the mini PC). |
| **AI-047** | P1 | AI requests go through Chromium's network stack (ARC-007) and are subject to the profile's proxy settings. |
| **AI-048** | P1 | **Default answer language: Arabic** unless the user writes in or requests another language (configurable; expressed in the default assistant context, AI-018). The AI panel, selection pop-ups and translated output MUST render mixed Arabic/English text correctly (bidirectional text, right-aligned Arabic paragraphs, left-to-right code blocks) even though the UI language is English. |

---

## 21. Translation

| ID | Pri | Requirement |
|---|---|---|
| **TRN-001** | P1 | Detect page language locally (CLD3 via Chromium or equivalent on-device detection); offer translation via an omnibox chip/bar when it differs from the user's languages. |
| **TRN-002** | P1 | **Translation engines** (selectable, with fallback order): (1) **Local on-device** (Bergamot / Firefox Translations models — private, offline), (2) **LLM provider** (AI settings), (3) optional cloud translation APIs (e.g., DeepL) with user's API key. |
| **TRN-003** | P1 | **Configurations:** target language (**default: Arabic**); "always translate [language]"; "never translate [language]"; "never translate this site"; per-site engine override; auto-translate on/off; show original on hover; bilingual (side-by-side) mode. |
| **TRN-004** | P1 | Speed: translate the **visible viewport first** and continue progressively as the user scrolls; visible area translated in ≤ 2 s (LLM/cloud, network permitting) or ≤ 1 s (local, short pages). |
| **TRN-005** | P1 | DOM-preserving translation: replace text nodes in an isolated world without breaking page scripts, links, or layout; "Show original" reverts instantly. |
| **TRN-006** | P1 | **Quick translate selection:** select text → small popup with translation (no page reload); also via context menu and shortcut. |
| **TRN-007** | P1 | Translation cache per (URL, language, engine) for the session to avoid repeated cost. |
| **TRN-008** | P2 | Translate input: compose text in your language and insert the translation into a field. |
| **TRN-009** | P2 | Local model management: download language pairs on demand (from a configured source, with integrity hashes), show size, delete. |
| **TRN-010** | P1 | Translation of pages in private windows uses only local engine by default. |
| **TRN-011** | P1 | RTL languages render correctly after translation (direction attributes adjusted). |

---

## 22. Visual Design & UI/UX

### 22.1 Design Language

| ID | Pri | Requirement |
|---|---|---|
| **UI-001** | P0 | **Clean, premium, content-first** design: minimal chrome height (target ≤ 76 px total for tab strip + toolbar in horizontal mode at 100% scale; ≤ 40 px toolbar with vertical tabs). |
| **UI-002** | P0 | A **design token system** is the single source of visual truth: color roles, typography scale, spacing (4 px grid), corner radii, elevation/shadows, border widths, motion durations/easings, z-layers. Native and WebUI surfaces consume the same tokens. |
| **UI-003** | P0 | Typography: system UI fonts (**Segoe UI Variable** on Windows, **SF Pro** on macOS) with a shared type scale for identical layout metrics. *Design v2 (2026-12-01, owner decision, `docs/design/REDESIGN.md`): the UI typeface is **Inter**, bundled and served locally (SIL OFL 1.1, never from the network), for the same metrics on both platforms; the system fonts are the fallback for scripts Inter does not cover.* |
| **UI-004** | P0 | One consistent icon set (ADR: Lucide or Phosphor), consistent stroke weight, crisp at 1×/1.5×/2×, visually compatible with the straight-edged, single-angle geometry of the Fold mark. |
| **UI-005** | P0 | Clear visual hierarchy: one accent color for primary actions, subtle surfaces, no unnecessary borders; hover/pressed/focus/disabled states defined for every interactive element. |
| **UI-006** | P0 | **Consistent Windows and macOS experience:** identical layout, features, and visual style, while respecting platform conventions (macOS menu bar, ⌘ shortcuts, traffic lights left; Windows caption buttons right, Alt-key menu access). |
| **UI-007** | P1 | Optional translucent backgrounds: Windows 11 **Mica/Acrylic** and macOS **vibrancy** for the window frame/sidebar, with a solid fallback (and automatic fallback when "reduce transparency" is on or battery saver is active). |
| **UI-008** | P1 | Density options: **Compact (default)** / Default / Comfortable. Compact still meets the 24×24 px minimum hit target (A11Y-005). |
| **UI-009** | P0 | Empty states, loading states and error states are designed (no blank panels). |

### 22.2 Themes

| ID | Pri | Requirement |
|---|---|---|
| **THM-001** | P0 | **Light, Dark, and System**; **System is the default** (follows OS, switches live without restart). |
| **THM-011** | P0 | The default accent color is Veyra's brand **Indigo `#4B3FD1`** in light themes and **Iris `#A49BFF`** in dark themes (Indigo fails contrast on dark surfaces at 2.6:1), with the full OKLCH scale from `branding/BRAND.md`. A user-chosen accent changes the UI only; the app icon and logo always stay Indigo. |
| **THM-012** | P0 | App icon, `.ico` (Windows, 16–256 px incl. the simplified 16/32 px Fold variant) and `.icns` (macOS) are generated from the `branding/` SVGs in the build, never hand-edited. The approved mark must be checked in the real Windows taskbar/Explorer and macOS Dock/Finder in Phase 1. |
| **THM-002** | P1 | **Custom themes:** palette editor with color roles (background, surface, surface-raised, text-primary, text-secondary, accent, accent-text, border, tab-active, tab-inactive, toolbar, omnibox, success, warning, danger, focus ring), live preview. |
| **THM-003** | P1 | **Generate a full palette from a single accent color** (perceptual color space, e.g., OKLCH) for both light and dark variants. |
| **THM-004** | P1 | Option to follow the OS accent color (Windows accent / macOS accent). |
| **THM-005** | P1 | Contrast enforcement: the theme editor warns and auto-adjusts when text/UI contrast falls below **WCAG AA** (4.5:1 text, 3:1 UI components). |
| **THM-006** | P1 | Themes are JSON files with a published schema; import/export; per-profile theme; themes sync. |
| **THM-007** | P1 | Built-in curated themes (at least 6, e.g., Graphite, Paper, Midnight, Nord-like cool, Warm Sand, High Contrast). |
| **THM-008** | P2 | Per-tab-group and per-workspace accent influence; NTP background image can tint the theme. |
| **THM-009** | P2 | Optional "force dark mode for web contents" (Chromium auto dark mode) with per-site exceptions. |
| **THM-010** | P0 | Private windows always apply the private tint over any theme (INC-003). |
| **THM-013** | P1 | **Finish: Matte (default) / Glossy**, combined with the light/dark theme and applied live to everything Veyra draws (sidebar, native title strip / bookmarks bar / notice bar, internal pages). Matte: flat, quiet surfaces. Glossy: lit glass, sheen and depth (translucent blurred overlays, top-edge highlights, soft gradients, a glowing active tab); text contrast, focus rings, reduced transparency and forced colors respected; no idle CPU cost. Settings → Appearance with previews, palette commands. |
| **THM-014** | P1 | **Color palettes** (0.2.9): 8–12 preset sets, each with light and dark variants (some with gradients), and a custom one (accent, an optional 2–3 stop gradient with an angle for accents and/or backgrounds, a tint intensity). Every token derived in OKLCH; text on the accent meets WCAG AA, adjusted automatically and the UI says so. Works with System/Light/Dark, every finish and its sliders; applies to the sidebar, the window frame, every Veyra page, menus and popups, before the first paint, with a crossfade on change (reduced motion respected); the New Tab live backgrounds and the logo (THM-011) are untouched; syncs with the appearance settings. |

### 22.3 Layout, Toolbar & Sidebar

| ID | Pri | Requirement |
|---|---|---|
| **TB-001** | P0 | Default toolbar: back, forward, reload, omnibox, Shields, extensions menu, downloads (when active), profile, main menu. |
| **TB-002** | P1 | **Customizable toolbar:** drag-and-drop to add, remove and reorder buttons (home, bookmarks, history, reading list, AI, translate, screenshot, split view, sidebar toggle, PiP, media hub, extension actions); reset to default. |
| **TB-003** | P1 | Toolbar layouts: standard, compact (single-row with tabs), and minimal (auto-hide toolbar, reveal on hover/shortcut). |
| **TB-004** | P0 | Bookmarks bar toggle (Ctrl/⌘+Shift+B). |
| **SB-010** | P0 | **Default layout: vertical tabs in the left sidebar; tool panels in a right-side panel** — AI assistant, bookmarks, history, downloads, reading list, tabs from other devices; P2: web panels, notes. Tabs stay visible while a tool panel is open. |
| **SB-011** | P1 | **Customizable sidebars:** choose and reorder panels, swap sides or merge everything into one sidebar, auto-hide, width persisted per window, icon rail or hidden. |
| **SB-012** | P1 | Sidebar panels open via shortcuts and the command palette; Esc returns focus to page. |

### 22.4 Keyboard Shortcuts & Command Palette

| ID | Pri | Requirement |
|---|---|---|
| **KEY-001** | P0 | Chrome-compatible default shortcuts on both platforms (Ctrl on Windows, ⌘ on macOS) — see table below. |
| **KEY-002** | P1 | **Shortcut customization UI:** rebind any command, add multiple bindings, detect conflicts (with Chromium/OS reserved keys and other commands), reset to defaults; bindings sync per platform. |
| **KEY-003** | P0 | **Command palette** (default Ctrl+Shift+P / ⌘⇧P): fuzzy search over all registered commands, open tabs, bookmarks, history, settings pages, extension actions, AI prompts, themes; shows shortcut hints; recent commands first. |
| **KEY-004** | P1 | Palette supports prefixes: `>` commands, `@` tabs, `*` bookmarks, `#` history, `?` ask AI, `/` settings. |
| **KEY-005** | P1 | Full keyboard operability of all browser UI: tab strip, toolbar, sidebar, menus, dialogs (F6 cycles focus regions). |
| **KEY-006** | P2 | Optional Vim-style navigation mode (link hints, `j/k` scroll) as Experimental. |
| **KEY-007** | P1 | Shortcuts cheat sheet (`veyra://shortcuts` and `?`-style overlay from palette). |

**Default shortcut table (initial; validated against Chromium and OS reserved keys in Phase 2):**

| Action | Windows | macOS |
|---|---|---|
| New tab / window / private window | Ctrl+T / Ctrl+N / Ctrl+Shift+N | ⌘T / ⌘N / ⌘⇧N |
| Close tab / window | Ctrl+W / Ctrl+Shift+W | ⌘W / ⌘⇧W |
| Reopen closed tab | Ctrl+Shift+T | ⌘⇧T |
| Next / previous tab | Ctrl+Tab / Ctrl+Shift+Tab | ⌃Tab / ⌃⇧Tab, ⌘⌥→ / ⌘⌥← |
| Go to tab 1–8 / last tab | Ctrl+1…8 / Ctrl+9 | ⌘1…8 / ⌘9 |
| Focus address bar | Ctrl+L, Alt+D, F6 | ⌘L |
| Command palette | Ctrl+Shift+P | ⌘⇧P |
| Tab search | Ctrl+Shift+A | ⌘⇧A |
| Find in page | Ctrl+F | ⌘F |
| Reload / hard reload | F5, Ctrl+R / Ctrl+Shift+R | ⌘R / ⌘⇧R |
| Back / forward | Alt+← / Alt+→ | ⌘[ / ⌘] |
| Bookmark page / bookmarks bar | Ctrl+D / Ctrl+Shift+B | ⌘D / ⌘⇧B |
| Bookmark manager | Ctrl+Shift+O | ⌘⌥B |
| History / downloads | Ctrl+H / Ctrl+J | ⌘Y / ⌘⇧J |
| Toggle sidebar | Ctrl+Shift+E | ⌘⇧E |
| AI assistant | Ctrl+Shift+K | ⌘⇧K |
| Translate page | Ctrl+Shift+U | ⌘⇧U |
| Reader mode | F9 | ⌘⌥R |
| Zoom in / out / reset | Ctrl+= / Ctrl+- / Ctrl+0 | ⌘= / ⌘- / ⌘0 |
| Full screen | F11 | ⌃⌘F |
| DevTools | F12, Ctrl+Shift+I | ⌘⌥I |
| Task manager | Shift+Esc | (palette) |
| Settings | (palette / menu) | ⌘, |

### 22.5 Animations & Motion

| ID | Pri | Requirement |
|---|---|---|
| **ANI-001** | P1 | **Smooth, purposeful animations:** tab open/close/reorder, group collapse/expand, sidebar open/close, omnibox dropdown, panel transitions, theme switch cross-fade. |
| **ANI-002** | P1 | Motion tokens: durations 100–250 ms (micro 100, standard 180, emphasis 250), standard easing curves; no animation exceeds 300 ms. |
| **ANI-003** | P0 | Animations MUST NOT block input or delay content; they run on the compositor (transform/opacity) and hold **60 fps** (120 fps on ProMotion displays) on reference hardware. |
| **ANI-004** | P0 | Respect OS **reduce motion** settings: replace movement with fades or disable. Also an in-app "Reduce animations" toggle. |

### 22.6 Accessibility

| ID | Pri | Requirement |
|---|---|---|
| **A11Y-001** | P1 | All browser UI is exposed to assistive technologies: **Narrator/NVDA** (UI Automation) on Windows, **VoiceOver** on macOS — correct roles, names, states. |
| **A11Y-002** | P0 | Visible focus indicators on every interactive element; logical tab order. |
| **A11Y-003** | P1 | Respect OS high-contrast / increased contrast / reduce transparency settings. |
| **A11Y-004** | P1 | UI scale independent of page zoom (90–150%); text sizes scale with OS text-size settings. |
| **A11Y-005** | P1 | Minimum hit target 24×24 px (WCAG 2.2 AA target size); color is never the only signal (e.g., group colors also have names). |
| **A11Y-006** | P2 | Automated accessibility checks (axe-core) on internal pages in CI. |

### 22.7 Internationalization

| ID | Pri | Requirement |
|---|---|---|
| **I18N-001** | P1 | All UI strings externalized (no hardcoded user-visible text). **English is the only UI language at launch.** |
| **I18N-002** | P2 | Full **RTL layout** support in browser UI (mirrored layout) when an RTL UI language is selected. (RTL *web content* and translated pages are still handled correctly from day one — see TRN-011.) |
| **I18N-003** | P1 | Locale-aware dates, numbers and sorting (ICU from Chromium where accessible, or OS APIs). |
| **I18N-004** | P2 | Additional UI languages. |

### 22.8 Internal Pages

| Page | Pri | Purpose |
|---|---|---|
| `veyra://newtab` | P0 | New Tab Page |
| `veyra://settings` | P0 | Searchable settings (search field filters all settings instantly), sections: Appearance, Tabs, Startup, Search, Privacy & Security, Shields, Sync, AI, Translation, Downloads, Languages, Accessibility, System, Profiles, Shortcuts, Advanced |
| `veyra://history`, `veyra://bookmarks`, `veyra://downloads` | P0 | Data management |
| `veyra://extensions` | P1 | Extension management |
| `veyra://about` | P0 | Veyra version, CEF version, Chromium version, build date, update status, platform, feature status summary (Implemented/Experimental) |
| `veyra://sync-internals` | P0 | Sync diagnostics (SYNC-010) |
| `veyra://task-manager` | P1 | Processes, memory, CPU (MEM-007) |
| `veyra://privacy-report` | P1 | Local blocking statistics |
| `veyra://experiments` | P1 | Feature flags |
| `veyra://crashes` | P0 | Local crash dumps (SES-010) |
| `veyra://shortcuts` | P1 | Shortcut reference |
| `veyra://diagnostics` | P1 | Logs export (redacted), GPU info, network status, profile path |
| `veyra://credits` | P0 | Open-source licenses and attributions (LIC-001) |

| ID | Pri | Requirement |
|---|---|---|
| **UI-020** | P0 | Settings apply immediately (no "Save" button) except where a restart is required, which is clearly labeled. |
| **UI-021** | P1 | Settings import/export (JSON, excluding secrets). |
| **UI-022** | P1 | Every setting has a deep link (`veyra://settings/privacy#third-party-cookies`) used by the palette and AI help. |
| **UI-023** | P1 | Intent search: the Settings search box and the command palette understand plain phrases in English and Arabic ("make text bigger", "stop sites tracking me", "الوضع الليلي") and offer the best settings rows (jump and highlight) and browser actions (run). On-device only: a curated synonym index with fuzzy and stemmed ranking, built from the settings sections and the command registry; no network, no AI. |

### 22.9 Notifications, Prompts & Dialogs

| ID | Pri | Requirement |
|---|---|---|
| **UI-030** | P0 | Web notifications delivered via OS notification centers (Windows toast notifications, macOS UserNotifications) with site name, and actions to mute the site. |
| **UI-031** | P0 | Non-blocking in-browser notices use a consistent toast component (bottom/top-right), auto-dismiss, never steal focus. |
| **UI-032** | P0 | JavaScript dialogs (alert/confirm/prompt) are tab-modal, show the origin, and offer "prevent this page from creating more dialogs". |
| **UI-033** | P1 | "Do not disturb" for web notifications (and respect OS Focus modes). |

### 22.10 Error & Interstitial Pages

| ID | Pri | Requirement |
|---|---|---|
| **UI-040** | P0 | Custom, themed network error pages (offline, DNS failure, connection refused, timeout) with clear explanation and actions (retry, diagnostics). |
| **UI-041** | P0 | Security interstitials (certificate, Safe Browsing) visually distinct (red/high-severity), with safe default action, never weakened (SEC-005). |
| **UI-042** | P1 | Offline indicator in UI when the OS reports no connectivity; pages from cache are clearly labeled where applicable. |

### 22.11 Main Menu

| ID | Pri | Requirement |
|---|---|---|
| **UI-050** | P0 | Main menu (Windows: ⋯ button; macOS: full native menu bar + optional ⋯ button) with: new tab/window/private window, history, downloads, bookmarks, zoom, print, find, translate, AI, settings, help/about, exit. |
| **UI-051** | P0 | macOS menu bar has the full standard set (App, File, Edit, View, History, Bookmarks, Profiles, Tab, Window, Help) with keyboard equivalents, plus Services and standard Edit actions. |
| **UI-052** | P1 | **Submenus:** a menu item with a "›" (sidebar "New" menu: Recent, Recently deleted; tab menu: Add to group, Send to device, Close after) opens its list as an adjacent flyout menu on hover, without a click: after the pointer rests on it about 180 ms; hovering another item closes it; a safe triangle lets the pointer cross other items diagonally on its way into the flyout. Placed to the right of the menu, or to the left where there is no room, and where neither side has room (the sidebar is narrower than two menus) overlapping the menu as little as possible; level with its item, kept inside the view, scrolling when long. Click still opens it; Right / Enter / Space open it with the focus inside, Left / Esc close it back to its item. One shared behaviour (`ui/src/lib/submenu.ts`) and look (`ui/src/components/menu/Flyout.svelte`) for every menu; theme, reduced motion. |
| **UI-060** | P1 | **Quick Wheel:** holding the right mouse button on a page (default 250 ms; 250/500/700 ms, 1/1.5/2 s) opens a radial menu of up to 8 actions centred at the pointer (kept on screen); moving toward a wedge selects it by angle (centre dead zone), releasing runs it, releasing in the centre or outside cancels; optional click mode. A quick right-click keeps the normal context menu. Never during text selection, drags, page right-drags, in text fields or on pages that cancel `contextmenu`. Context-aware action sets (page, link, image, selected text, video, Veyra pages) with spatial defaults (up New tab, right Vault, down Stash, left Back); every action always keeps its direction: one that cannot run stays in its slot, dimmed and not selectable. Transparent, DPI-aware overlay following theme, finish and palette, eased open (120–160 ms) and fade, reduced motion, 60 fps. Settings: on/off, hold time, activation, labels, size, per-context lists (reorder, enable, reset), synced unless "Sync Quick Wheel settings" is off. Same on Windows and macOS. macOS trackpad (2026-12-11): two fingers resting on the trackpad without a press for the hold time also open the wheel at the pointer; sliding them selects, lifting runs (click mode: the ring stays); a scroll, pinch, swipe, press, key, a flick in progress, typing or a text field never open it, and the page never scrolls under the open ring; setting "Trackpad: hold two fingers" (on by default). |

### 22.12 Onboarding

| ID | Pri | Requirement |
|---|---|---|
| **ONB-001** | P1 | First-run flow (≤ 5 steps, skippable): theme (light/dark/system + accent), tab layout (horizontal/vertical), search engine, privacy choices (Safe Browsing, search suggestions), import, sync setup (pair with existing device / create new / skip), set as default. |
| **ONB-002** | P0 | **Set as default browser:** Windows 11 — open the correct Settings page (`ms-settings:defaultapps`) with instructions (programmatic default setting is not permitted); macOS — system prompt via Launch Services. |
| **ONB-003** | P0 | Register as handler for `http`, `https`, `.html`, `.htm`, `.pdf`, `.svg`, `.webp` (optional), and `mailto:` forwarding to a web mail site (optional). |

### 22.13 Import

| ID | Pri | Requirement |
|---|---|---|
| **IMP-001** | P1 | Import bookmarks and history from Chrome, Edge, Brave, Firefox (all platforms) and Safari (macOS; requires Full Disk Access prompt guidance). |
| **IMP-002** | P1 | Import search engines and open-tab sessions where feasible; passwords via CSV (PWD-005). |
| **IMP-003** | P1 | Import is non-destructive (merge, dedupe) and reports what was imported. |

---

## 23. Native OS Integration

### 23.1 Windows 11

| ID | Pri | Requirement |
|---|---|---|
| **OSW-001** | P0 | Dark/light title-bar and system theme detection (live). |
| **OSW-002** | P0 | Snap Layouts / Snap Groups support (WIN-003). |
| **OSW-003** | P1 | **Jump List**: new window, new private window, recently closed, frequently visited; per profile. |
| **OSW-004** | P1 | Taskbar: download progress, per-profile icons (AppUserModelID), optional per-tab thumbnails. |
| **OSW-005** | P1 | System Media Transport Controls integration (MED-006). |
| **OSW-006** | P0 | Toast notifications via Windows notification platform with app identity registered by the installer. |
| **OSW-007** | P1 | Windows Hello for OS re-authentication (passwords, private window lock). |
| **OSW-008** | P1 | Respect Windows focus assist, energy saver, and metered connection status. |
| **OSW-009** | P0 | Installer registers app capabilities (URL associations) for Default Apps; uninstaller cleanly removes app (with option to keep profile data). |
| **OSW-010** | P2 | Windows Share UI (share current page). |

### 23.2 macOS

| ID | Pri | Requirement |
|---|---|---|
| **OSM-001** | P0 | Native menu bar (UI-051), standard Edit-menu behaviors, Services menu. |
| **OSM-002** | P0 | Trackpad gestures: two-finger swipe back/forward with overscroll animation, pinch-to-zoom, smart zoom. |
| **OSM-003** | P1 | Dock menu: new window, new private window, profiles; Dock badge for downloads. |
| **OSM-004** | P1 | Touch ID for OS re-authentication via LocalAuthentication. |
| **OSM-005** | P1 | Now Playing / media keys integration (MED-006). |
| **OSM-006** | P0 | UserNotifications for web notifications, with the app's identity. |
| **OSM-007** | P1 | macOS Share menu (share page via AirDrop, Messages, etc.). |
| **OSM-008** | P1 | Respect Low Power Mode, Low Data Mode, reduce motion/transparency, increase contrast. |
| **OSM-009** | P0 | Hardened Runtime with only required entitlements. **Current decision: ad-hoc signing** (required for arm64 code to run; Gatekeeper will warn on first launch). Developer ID signing + notarization is P1, to be revisited before Phase 7 (Section 26). |
| **OSM-010** | P2 | Handoff (continue a page on another Apple device) — Experimental, evaluate feasibility. |

---

## 24. Performance & Resource Efficiency

> Reality check: Chromium's per-process baseline cannot be eliminated. Veyra's savings come from **lean browser-process code, a lightweight UI, no background services, ad/tracker blocking, and aggressive tab sleeping** — not from weakening security (site isolation stays on).

### 24.1 Reference Hardware

Budgets are measured on the developer's two **reference machines** (also recorded in `docs/PERF_REFERENCE.md`). Comparative budgets are against **Chrome Stable with the same Chromium major version**, clean profile, same test corpus.

| Machine | Specs | Role |
|---|---|---|
| **Windows reference** | Intel Core i5-8600K (6 cores / 6 threads), 32 GB RAM, NVIDIA GTX 1080 Ti, Samsung 970 NVMe, Windows 11 Pro build 26200, desktop | Startup/CPU/GPU budgets on an older (2017) CPU without SMT |
| **macOS reference** | Apple M2, **8 GB RAM** | **Binding constraint for memory budgets**; battery/energy tests (PERF-031) |

### 24.2 Budgets

| ID | Pri | Metric | Budget |
|---|---|---|---|
| **PERF-001** | P0 | Cold start → window visible and interactive (NTP) | ≤ **1.0 s** Windows, ≤ **0.8 s** Apple Silicon |
| **PERF-002** | P0 | Warm start | ≤ **0.5 s** |
| **PERF-003** | P0 | Startup with 100 restored tabs → window interactive | ≤ **2.0 s** (only active tabs load) |
| **PERF-004** | P0 | New tab (shortcut) → omnibox focused / NTP painted | ≤ **80 ms** / ≤ **150 ms** |
| **PERF-005** | P0 | Tab switch (loaded tab) → content painted | ≤ **50 ms** |
| **PERF-006** | P0 | UI frame times during animations | 60 fps sustained (no frame > 16.7 ms on 60 Hz), 120 fps target on ProMotion |
| **PERF-010** | P0 | Total memory, 1 window + NTP (all Veyra processes) | ≤ Chrome equivalent **+10%** |
| **PERF-011** | P0 | Total memory, standard 20-tab corpus (news, video, docs, web apps) after 10 min | ≤ Chrome equivalent **−15%** (blocking + sleeping) |
| **PERF-012** | P0 | Veyra-specific code overhead in browser process vs. `cefclient` baseline | ≤ **+30 MB** |
| **PERF-013** | P0 | Browser UI overhead (UI renderer(s) if WebUI) | ≤ **80 MB** first window, ≤ **15 MB** each additional window (validated in Phase 1) |
| **PERF-014** | P0 | Idle CPU (no media, all tabs idle) | ≤ **0.5%** average over 60 s; Veyra code causes ≤ 1 wakeup/s |
| **PERF-015** | P0 | 8 GB Mac, 20-tab corpus + AI panel open, 30 min | No sustained memory-pressure "red" state; swap growth ≤ 1 GB; UI stays responsive (PERF-005/006 still met) |
| **PERF-020** | P0 | Omnibox local suggestions latency | ≤ **30 ms** per keystroke |
| **PERF-021** | P1 | History search on 200k entries | ≤ **50 ms** |
| **PERF-022** | P0 | Ad-block per-request decision | p99 ≤ **0.5 ms** |
| **PERF-023** | P0 | Sync local write to outbox | ≤ **50 ms** |
| **PERF-030** | P1 | Speedometer 3 / JetStream 2 / MotionMark | Within **±3%** of Chrome equivalent (no regression from Veyra code) |
| **PERF-031** | P1 | Energy: 1-hour scripted browsing loop on the M2 Mac | Energy use ≤ Chrome equivalent |
| **PERF-032** | P0 | App install size | Track and report; no unnecessary bundled resources (e.g., only required locales packed) |

### 24.3 Efficiency Requirements

| ID | Pri | Requirement |
|---|---|---|
| **PERF-040** | P0 | No polling timers in Veyra code where event-driven alternatives exist; timers coalesced; background work deferred when on battery. |
| **PERF-041** | P0 | Lazy initialization: AI, translation models, extensions UI, sync (until enabled) and other non-critical services initialize on first use or after startup is complete. |
| **PERF-042** | P0 | Favicons and thumbnails cached efficiently (size-limited, LRU). |
| **PERF-043** | P1 | Automated performance tests in CI with thresholds; results tracked over time (`tests/perf`). A >5% regression on any budget fails the build. |
| **PERF-044** | P1 | Memory saver settings exposed: sleeping-tab timeout, aggressiveness (moderate/balanced/maximum), never-sleep list. |
| **PERF-045** | P1 | Hardware acceleration on by default with Chromium's GPU blocklist respected; toggle in settings. |

---

## 25. Reliability, Data Integrity & Diagnostics

| ID | Pri | Requirement |
|---|---|---|
| **REL-001** | P0 | **No data loss** for bookmarks, history, settings, reading list, passwords: all writes are transactional and durable before being acknowledged in UI. |
| **REL-002** | P0 | SQLite integrity check runs in the background periodically (e.g., weekly) and on unclean shutdown; on corruption, restore from the latest automatic local backup and resync. |
| **REL-003** | P0 | Automatic local backups of Veyra databases (daily, keep 7) in the profile directory. |
| **REL-004** | P0 | Graceful degradation: failure of any non-core service (sync, AI, Shields list update, translation) never prevents browsing; errors are surfaced in the relevant UI only. |
| **REL-005** | P0 | Startup MUST succeed even if a profile database is unreadable (start with that service disabled and show a recovery prompt). |
| **REL-006** | P1 | Crash-free sessions ≥ **99.5%** over a rolling 30 days, measured locally from `veyra://crashes` (no telemetry). |
| **REL-007** | P0 | Local logging: structured, rotated (max 50 MB total), levels configurable, **no URLs, page content, or secrets at default level**; "Export diagnostics" produces a redacted bundle. |
| **REL-008** | P1 | Watchdog for UI-thread hangs (> 2 s) records a diagnostic dump locally. |
| **REL-009** | P0 | Disk-full handling: writes fail gracefully with a user notice; no corrupted state. |
| **REL-012** | P0 | No browser-process crash on heavy sites: a crash sweep (about 25 heavy live sites; fast switching, hover cards, sleep and wake, close and reopen, restart) passes on Windows and macOS before a release. macOS: the FedCM API is blocked (its Alloy-style tabs have no FedCM account chooser; a page asking for a FedCM sign-in, e.g. reddit.com, crashed the browser in 0.3.1); sites fall back to their own sign-in. |
| **REL-011** | P0 | Crash notice with an exportable report: on the next start after Veyra itself crashed, a notice "Veyra closed unexpectedly" with **Save report…** (once); GPU and page crashes only listed. Settings → System lists recent crashes, each with Save report. The report is a zip saved through the native Save dialog (Downloads by default): versions, OS, time, process type, the minidump, the last ~300 log lines with URLs redacted, a few settings and the module build ids. Nothing is uploaded. |

---

## 26. Updates & Release Engineering

| ID | Pri | Requirement |
|---|---|---|
| **UPD-001** | P0 | **Automatic updates** on both platforms: background check (default every 6 h), background download, apply on restart, with "Restart to update" indicator; critical security updates prompt more prominently. |
| **UPD-002** | P0 | Update manifests and packages are **signed with Ed25519** (verification independent of TLS); packages are additionally code-signed (Authenticode / Developer ID) once OS signing is enabled (UPD-010; currently unsigned / ad-hoc). Updates with a missing or invalid Ed25519 signature are rejected. |
| **UPD-003** | P0 | macOS: **Sparkle 2** with EdDSA-signed appcasts; notarized builds once Developer ID signing is enabled (UPD-010) — verify Sparkle works with ad-hoc builds meanwhile. Windows: WinSparkle or a custom updater (ADR-004) that updates per-user installs without admin rights. |
| **UPD-004** | P0 | Updates are atomic with **rollback**: if the new version fails to start (crash loop), revert to the previous version automatically. |
| **UPD-005** | P0 | **Decided (2026-11-21): the signed update feed and packages are served from the mini PC over Tailscale** (same box as the sync server, e.g., a small static-file container in the same Docker Compose stack). Source code lives in the private GitHub repository; the client MUST NOT embed GitHub credentials. When a device is offline from the tailnet, update checks fail quietly and retry later. |
| **UPD-006** | P1 | Channels: **Stable** and **Dev** (Dev receives builds first for dogfooding). |
| **UPD-007** | P0 | Release notes per version list: changes, CEF/Chromium version, security fixes, known gaps, status changes (Experimental → Implemented). |
| **UPD-008** | P0 | Versioning: `MAJOR.MINOR.PATCH` for Veyra plus embedded CEF/Chromium version shown in `veyra://about`. |
| **UPD-009** | P0 | Release pipeline (scripted, reproducible): build → test → (when enabled, UPD-010) OS-sign → (macOS) notarize & staple → package (Windows installer + update package; macOS .dmg + Sparkle archive) → sign manifest → publish. |
| **UPD-010** | P1 | **Current decision (Q-05): builds are unsigned** on Windows and ad-hoc signed on macOS; SmartScreen/Gatekeeper warnings are accepted during development. Update integrity relies on Ed25519 signatures (UPD-002), which remain mandatory. Revisit Authenticode (e.g., Azure Trusted Signing) and Apple Developer ID before Phase 7. The updater MUST be verified to work with unsigned/ad-hoc builds on both OSes. |
| **UPD-011** | P1 | CEF upgrade process documented: new CEF branch → build → full test suite → Dev channel for ≥ 2 days (unless emergency security release) → Stable. |

---

## 27. Testing & Quality Assurance

### 27.1 Test Pyramid

| Layer | Tools | Scope |
|---|---|---|
| **Unit** | GoogleTest/GoogleMock | Services without CEF: bookmarks/history models, sync merge logic, crypto wrappers, command registry, omnibox ranking, theme generation, URL parameter stripping |
| **Integration (native)** | GoogleTest + CEF test harness | Real CEF instance: navigation, tabs, profiles, request contexts, permissions, downloads, session save/restore, storage |
| **End-to-end** | **Playwright** over CDP | Web-content behavior and (if WebUI) browser UI flows: open tabs, omnibox, settings changes, AI panel with mocked providers |
| **Native UI automation** | Windows UI Automation, macOS Accessibility/XCUITest | Native window controls, menus, accessibility tree |
| **Privacy** | mitmproxy/packet capture, profile-dir diffing | Outbound traffic allow-list, private mode no-disk-writes, tracker blocking, GPC/param stripping |
| **Security** | Local HTTPS fixtures with test CA, fuzzers, flag scanner | Cert errors, HSTS, mixed content, sandbox/site-isolation assertions, bridge access from web origins, CSP of internal pages |
| **Sync simulation** | Deterministic simulator (multiple virtual clients + in-process server) | Convergence, conflicts, fault injection |
| **Performance** | Custom harness + DevTools tracing + OS memory APIs | Budgets in Section 24 |
| **Compatibility** | Manual + scripted smoke over a top-sites list | Real-world site behavior, extensions list |

### 27.2 Test Requirements

| ID | Pri | Requirement |
|---|---|---|
| **TST-001** | P0 | Every requirement implemented has at least one automated test referencing its ID, unless documented as manual-only with a reason. |
| **TST-002** | P0 | CI runs unit + integration tests on **Windows x64 and macOS arm64** for every PR, using **GitHub Actions** in the private repository. Private-repo Actions minutes are limited and macOS/Windows runners consume minutes at a multiplier, so heavy jobs (full builds, perf tests, E2E) SHOULD run on **self-hosted runners** (the developer's Windows PC and Mac) with hosted runners as fallback. Check current GitHub plan limits when setting this up. |
| **TST-003** | P0 | Playwright connects through a remote-debugging port that exists **only in test builds** (or behind an explicit test-only flag), bound to `127.0.0.1` (SEC-003). |
| **TST-004** | P0 | Test fixtures are **local** (local HTTP/HTTPS servers with a test CA); tests do not depend on external websites, except the separate, non-blocking compatibility smoke suite. |
| **TST-005** | P0 | AI and translation tests use **mock providers** (recorded responses); no real API keys in CI. |
| **TST-006** | P0 | Security invariant tests (SEC-001..SEC-009) run on every build. |
| **TST-007** | P0 | Privacy tests PRIV-003 and INC-001 run on every PR touching networking, storage, or profiles, and nightly otherwise. |
| **TST-008** | P1 | Flaky tests are quarantined within 24 h and fixed or deleted within 7 days; flake rate tracked. |
| **TST-009** | P1 | Code coverage reported for core services (target ≥ 80% for sync, crypto, bookmarks, history, session). |
| **TST-010** | P1 | Manual release checklist (`docs/RELEASE_CHECKLIST.md`) on real hardware for both OSes: install, update, default browser, media, PDF, extensions, sync between two real devices. |

### 27.3 Sync Simulation Tests (detail)

- **SIM-001** Random operation sequences across 2–5 virtual clients with random offline periods → all clients converge to identical state (property-based, thousands of seeds; failing seeds reproducible).
- **SIM-002** Fault injection: dropped, duplicated, reordered, delayed messages; server restarts; client crash mid-upload; clock skew ±24 h.
- **SIM-003** Bookmark tree invariants after every step: no cycles, no orphans, unique GUIDs, stable ordering.
- **SIM-004** Encryption: server-side view of data contains no plaintext (scan for known plaintext markers).
- **SIM-005** Upgrade compatibility: older client + newer client syncing through the same server.

---

## 28. Roadmap & Milestones

| Phase | Name | Scope | Exit criteria |
|---|---|---|---|
| **0** | Requirements & Decisions (done 2026-11-21) | This document, ADR drafts, open questions | Section 1.3 |
| **1** | **Foundation Spike** ← *current* | Repo, CMake/Ninja, pinned CEF, minimal shell on Windows x64 + macOS arm64, UI tech prototype, security baseline checks, perf baseline, CI | Builds & runs on all targets; sandbox/site-isolation verified; ADR-001/002 decided with data |
| **2** | Core Browser (Daily-Driver MVP) | Windows/tabs/pinned/groups, vertical tabs (VT-001..003), omnibox & search, NTP, bookmarks, history, downloads, session restore & crash recovery, profiles, private windows, settings, shortcuts & palette (basic), Shields v1, light/dark themes, auto-update v1 (Ed25519-signed; OS signing per UPD-010) | Developer can use Veyra for a full workday on both OSes; every P0 requirement in this phase's scope is Tested (P0 items of later phases, e.g. sync, are exit criteria of their own phase) |
| **3** | Sync v1 | Server (Docker), E2EE, device pairing, bookmarks/history/settings/open tabs, offline reconciliation, sync-internals, simulation tests | Two real devices sync for 7 days with zero data loss; SIM suite green |
| **4** | Premium UX | Vertical-tab polish (VT-004/005), sidebar & toolbar customization, custom themes & palette editor, animations, reader mode, task manager, tab sleeping UI, ambient sound & music player, onboarding/import, accessibility pass | Visual polish review passed; A11Y P1 met |
| **5** | AI & Translation | Providers, AI panel with tab context, summarize/compare/ask, selection actions, local + LLM translation with configurations | AI & TRN P1 Tested with mocks; prompt-injection safeguards verified |
| **6** | Ecosystem & Hardening | Extensions support & compat list, passkeys, proprietary codecs build (ADR-006), media hub, Safe Browsing option, fuzzing, SBOM, security review | All P1 Tested → **v1.0** |
| **7** | v1.0 Validation | 30-day dogfooding (SC-1..SC-6) | All success criteria met |
| **8+** | Post-1.0 | P2/P3: **Linux build (PLT-010)**, built-in password manager, split view, workspaces, web panels, DRM investigation, HIS-006 local index… | — |

---

## 29. Known Technical Challenges & Mitigations

| Challenge | Risk | Mitigation |
|---|---|---|
| **Chromium/CEF build complexity & maintenance** | High | Use prebuilt CEF binaries (pinned + hashed) by default; custom source builds only for codecs (ADR-006) on a dedicated machine with scripted builds; documented upgrade procedure (UPD-011); keep Veyra code outside CEF (no patches to Chromium unless unavoidable — each patch needs an ADR). |
| **Chrome extension compatibility** | High | Use Chrome-style CEF browsers; maintain a tested compatibility list (EXT-005); build Shields natively instead of depending on blockers; rely on Bitwarden/1Password extensions early. |
| **Proprietary codecs (H.264/AAC)** | Medium | Custom CEF build with proprietary codecs (ADR-006); licensing documented (Section 31); open codecs work from day one. |
| **DRM (Netflix, etc.)** | High (likely Blocked) | Widevine CDM may load but VMP signing is generally unavailable to individuals → mark Blocked/Experimental; provide "Open in another browser" fallback (MED-004). Investigate VMP options periodically. |
| **Password management & secure autofill** | High | Phase 1–5: extensions; built-in manager only with OS keystore, OS re-auth, strict origin matching, separate sync keys (Section 17). |
| **Cross-device session sync** | Medium | Per-device owned session records (no conflicts), HLC timestamps, deterministic simulation testing (Section 27.3). |
| **Native OS integration** | Medium | Dedicated platform layer; per-OS integration checklists (Section 23); native UI automation tests. |
| **Automatic updates & security patching** | High | Signed updates with rollback (UPD-*); CEF tracking with 7-day/72-hour SLA (SEC-043); Dev channel. |
| **RAM/CPU usage** | High | Budgets enforced in CI (Section 24); tab sleeping; blocking; lazy services; lightweight UI; honest comparisons with Chrome. |
| **Code signing & notarization costs** | Medium | Decided: unsigned (Windows) / ad-hoc signed (macOS) for now, with Ed25519-signed updates. Revisit paid signing before Phase 7 if OS warnings or update friction become a problem. |
| **Google-dependent Chromium features** (Web Push, speech recognition, Safe Browsing keys, Translate) | Medium | Documented known gaps (`docs/KNOWN_GAPS.md`); local/own-key replacements where possible. |
| **Custom title bar complexity** (Snap Layouts, hit-testing, RTL, accessibility) | Medium | Prototype early in Phase 1/2; native hit-testing tests; follow platform guidance. |
| **AI prompt injection from web content** | High | Read-only assistant, explicit context chips, untrusted-content labeling, sensitive-site exclusions (Section 20.4). |
| **Sync server reachability away from home** | Medium | Tailscale/WireGuard recommended (SRV-003); offline-first client means outages never block browsing. |
| **Solo-developer maintenance load** | High | Strict scope prioritization (P0/P1 first), automation everywhere, minimal custom Chromium patches, reuse maintained libraries. |

---

## 30. Open Decisions (ADRs) & Questions

### 30.1 ADRs to Write

| ADR | Topic | Recommendation (pending validation) | Decide by |
|---|---|---|---|
| **ADR-001** | Browser-chrome UI technology | **Approach confirmed by developer:** prototype internal WebUI (TS + lightweight framework) in CEF Views; keep it if Phase 1 memory budget (PERF-013) is met, else native CEF Views | End of Phase 1 |
| **ADR-002** | CEF browser style & feature availability | Chrome-style browsers, Chrome toolbar disabled, Veyra UI; verify extensions actions/popups, PDF, print preview, permission UI, Chromium history duplication | End of Phase 1 |
| **ADR-003** | Sync server stack | **Decided:** Go + SQLite (WAL) in Docker; protobuf over HTTPS + WebSocket; reached over Tailscale | Written at start of Phase 3 |
| **ADR-004** | Updates, installer & signing | macOS Sparkle 2; Windows WinSparkle or custom updater + per-user installer; Ed25519-signed feed **served from the mini PC over Tailscale (decided)**; **unsigned / ad-hoc builds for now** | Phase 2 |
| **ADR-005** | Content-blocking engine & interception path | `adblock-rust` via `cxx`; measure interception overhead | Phase 2 |
| **ADR-006** | Proprietary codecs / custom CEF build | Scripted source build for release builds once Phase 2 is stable | Phase 6 |
| **ADR-007** | UI framework for WebUI (if ADR-001 = WebUI) | Svelte or Lit (small runtime) + Vite | Phase 1 |
| **ADR-008** | Safe Browsing mode | Superseded by ADR-016 (local phishing / malware lists, no Google) | Decided 2026-12-13 |
| **ADR-009** | C++ dependency management | vcpkg manifest mode | Phase 1 |

### 30.2 Questions for the Developer

| ID | Question | Blocking? | Status / Answer |
|---|---|---|---|
| **Q-01** | Approve the UI direction: internal WebUI vs. native CEF Views, or decide on Phase 1 measurements? | Yes | ✅ Decide by Phase 1 measurement (Section 1.5) |
| **Q-02** | Sync server language preference: Go, Rust, or C++? | Yes (before Phase 3) | ✅ Go |
| **Q-03** | How will devices reach the mini PC away from home? | Yes (before Phase 3) | ✅ Tailscale/WireGuard |
| **Q-04** | Exact reference machines (CPU, RAM, OS version) for Windows and Mac, and is an Intel Mac available for testing? | Yes (Phase 1 perf baseline) | ✅ No Intel Mac. Windows: i5-8600K / 32 GB / GTX 1080 Ti / NVMe. Mac: M2 / 8 GB (Section 24.1) |
| **Q-05** | Budget for code signing, or accept unsigned personal builds initially? | Yes (Phase 2) | ✅ Unsigned for now (ad-hoc on macOS); revisit before Phase 7 |
| **Q-06** | Default search engine and preferred UI language(s)? | Yes (Phase 2) | ✅ Brave Search default (configurable; Google, DuckDuckGo, custom available); English-only UI |
| **Q-07** | Which extensions are must-have for daily use (to prioritize compatibility testing)? | No | ✅ Bitwarden, Dark Reader, Google Translate |
| **Q-08** | Which AI providers/models do you already have API keys for, and should local models on the mini PC (Ollama) be a first-class option? | No | ✅ Anthropic, OpenAI, Gemini, DeepSeek, OpenRouter, local — with Test button, toggles, assistant context |
| **Q-09** | Is proprietary codec support (H.264/AAC) needed early, given it requires a custom CEF source build (hours of build time, large disk)? | No | ✅ Later (Phase 6) |
| **Q-10** | Should passwords be handled by an extension for v1.0, deferring the built-in manager to post-1.0? | No | ✅ Extension for v1.0 |
| **Q-11** | Hosting for the repository and update feed: GitHub (private/public) or self-hosted (e.g., Gitea on the mini PC)? | No | ✅ GitHub private repo; update feed without credentials (UPD-005) |
| **Q-12** | Is Linux support desired in the future (affects how strictly code portability is enforced)? | No | ✅ Yes — post-1.0 target (PLT-010) |

---

## 31. Licensing & Legal

| ID | Pri | Requirement |
|---|---|---|
| **LIC-001** | P0 | Comply with licenses of Chromium (BSD-3 + third-party), CEF (BSD-3) and all dependencies; ship `THIRD_PARTY_NOTICES.md` and an about-licenses page (`veyra://credits`). |
| **LIC-002** | P0 | No use of Google Chrome trademarks, logos, or the "Chrome" name in branding. Veyra has its own name, icon, and identity. |
| **LIC-003** | P1 | **Proprietary codecs:** H.264/AAC/HEVC are patent-encumbered; building with `ffmpeg_branding=Chrome` for personal use carries patent-licensing considerations. Documented in ADR-006; Veyra is not publicly distributed (Section 2.5). |
| **LIC-004** | P2 | **Widevine** requires Google's license agreement; VMP signing requires additional agreements (MED-004). |
| **LIC-005** | P0 | **Filter lists** (EasyList etc., often GPLv3 / CC BY-SA): downloaded at runtime from their sources; bundled snapshots include license attribution. |
| **LIC-006** | P1 | Translation models and icon/font sets: verify licenses before bundling. |
| **LIC-007** | P1 | AI providers' terms of service apply to data sent to them; the AI settings page links to each provider's privacy policy. |
| **LIC-008** | P1 | Bundled ambient sound recordings MUST be CC0/public domain (or a license allowing redistribution without attribution problems); source and license of each file recorded in `THIRD_PARTY_NOTICES.md`. |

---

## 32. Glossary

| Term | Meaning |
|---|---|
| **CEF** | Chromium Embedded Framework — a framework for embedding Chromium in applications. |
| **Chrome style / Alloy style** | CEF browser window styles; Chrome style exposes more Chrome features (extensions, PDF, print preview). |
| **CEF Views** | CEF's cross-platform UI toolkit for windows and controls. |
| **WebUI** | Browser UI implemented with HTML/CSS/TS served from internal `veyra://` pages. |
| **Site isolation** | Chromium's security feature placing each site in its own renderer process. |
| **Sandbox** | OS-level restriction of process privileges in Chromium's renderer/GPU/utility processes. |
| **E2EE** | End-to-end encryption — only the user's devices can decrypt synced data. |
| **ARK** | Account Root Key — root of the sync key hierarchy. |
| **HLC** | Hybrid Logical Clock — timestamps combining physical time and logical counters to order events across devices. |
| **LWW** | Last-Writer-Wins — conflict strategy where the latest (by HLC) change wins. |
| **Tombstone** | A marker that records a deletion so it propagates to all devices. |
| **Outbox** | Local queue of changes awaiting upload. |
| **VMP** | Verified Media Path — Widevine requirement for protected playback on desktop. |
| **MOTW** | Mark-of-the-Web — Windows file origin marker for downloaded files. |
| **GPC** | Global Privacy Control — a browser signal requesting no sale/sharing of personal data. |
| **Shields** | Veyra's ad, tracker and annoyance blocking system. |
| **Sleeping tab** | A discarded background tab that keeps its place and reloads on activation. |
| **ADR** | Architecture Decision Record. |
| **SBOM** | Software Bill of Materials. |
| **Daily-Driver MVP** | Phase 2 milestone: Veyra usable for a full workday on both platforms. |
| **Vault** | Veyra Vault: the account's end-to-end encrypted file store (files, notes, links, folders) on the owner's server (Section 33). Unrelated to the passwords "vault key" of PWD-004. |
| **Stash** | Veyra Stash: a temporary, account-wide inbox to move text, links, images and files between the owner's devices; the server deletes items after the Stash lifetime (Section 33). |

---

## 33. Veyra Vault & Stash

Added 2026-11-27 (owner request). Design and protocol: `docs/VAULT_SPEC.md`; decision: `docs/adr/0013-veyra-vault.md`;
bridge: `docs/bridge/vault.md`. One Vault and one Stash per sync account, shared by all its profiles and devices,
stored end-to-end encrypted by the owner's `veyra-sync` server. v1 = P1 rows below unless marked; v1.5/v2 = P2/P3.

### 33.1 Vault — client and UI

| ID | Pri | Requirement |
|---|---|---|
| **VLT-001** | P1 | One Vault per sync account, shared by every profile and device of that account; available while signed in to Veyra Sync, with a clear signed-out state. |
| **VLT-002** | P1 | End-to-end encryption: the server stores only ciphertext of contents, names, tags, notes, links and thumbnails; keys come from the account's ARK through the Vault keyring (VAULT_SPEC §4); what the server can see is documented (§14). |
| **VLT-003** | P1 | Holds any file type plus notes and links, in folders; create folders, rename, move, copy (without re-upload), delete. Names follow VAULT_SPEC §3.1 on every platform. |
| **VLT-004** | P1 | Uploads are chunked (4 MiB), parallel, resumable after a restart or network loss, checked per chunk (SHA-256, AEAD) and committed atomically with the item: no partial or unverified file is ever visible on any device. |
| **VLT-005** | P1 | Downloads verify every chunk and the whole-file hash, are written to a temporary file and renamed only when complete; a failed or tampered download never leaves a file under its real name. |
| **VLT-006** | P1 | Concurrent changes never lose data: every write is a compare-and-swap on the item's version; field changes (rename, move, tags) rebase; concurrent content or note edits keep both versions ("conflict from <device>"); names are unique per folder (server-enforced), clashes get "keep both" names. |
| **VLT-007** | P1 | Trash: deleted items can be restored for 30 days, then the server deletes them; "Delete forever" and "Empty trash" with confirmation. |
| **VLT-008** | P1 | File versions: replacing a file keeps the previous content for 30 days (max 20 versions); list, download and restore from Properties. |
| **VLT-009** | P1 | Tags added and removed from the context menu (also on a multi-selection); fast client-side search over names, tags, note text and link URLs/titles (prefix words, `#tag`, `type:`, `ext:`), with filters All / Files / Images / Videos / Documents / Links / Notes. |
| **VLT-010** | P1 | Properties: added and modified dates and times, original file date, source device, last change (device and time), size and stored size, location, tags, versions. |
| **VLT-011** | P1 | `veyra://vault` page: Home (pinned collections, recent items, tags, Stash column), All files, Stash, Collections, Recent, Trash; grid and list views; details pane; context menus; drop zone; transfers tray; storage usage ("24 GB of 586 GB"); server connection state; every state of VAULT_SPEC §12.2. |
| **VLT-012** | P1 | Keyboard and accessibility: Ctrl/Cmd+K and `/` search, arrows, Enter, Space (quick look), F2, Delete, Ctrl/Cmd+A, Alt+Enter, context-menu key; ARIA grid/list/tree roles, live announcements, visible focus, reduced motion, forced colors, 4.5:1 contrast. |
| **VLT-013** | P1 | Follows the selected theme (light/dark), accent and finish; uses only design tokens. |
| **VLT-014** | P1 | Offline: browse and search from the local index, create and change items (queued and applied later, shown as pending), clear offline and storage-full states. |
| **VLT-015** | P1 | Images, video, audio, PDF and text open in a Veyra tab through `veyra://vault-file/`, decrypted on the fly with seeking (HTTP Range); no plaintext temp files; that origin has no bridge access and only serves an allow-listed set of inert types. |
| **VLT-016** | P1 | Thumbnails are made on the client (WebP ≤ 64 KiB, ≤ 320 px) and stored encrypted. |
| **VLT-017** | P1 | Changes appear on the account's other devices within seconds (change feed + server-sent events, polling fallback); rollback of the server is detected and shown. |
| **VLT-018** | P1 | Pinned collections (folders and tags) are account-wide (same on every device), reorderable. |
| **VLT-019** | P1 | A sync key rotation re-seals the Vault keyring (new generation) without re-uploading files; a removed device cannot read data written after the rotation. |
| **VLT-020** | P2 | Share links for files and folders to people without the account (key in the URL fragment, expiry, revoke, view/download-only, optional password); needs a server reachable outside the tailnet (v1.5). |
| **VLT-021** | P1 | Local cache of encrypted chunks with a size limit (default 512 MB; 256 MB / 512 MB / 2 GB / 8 GB) and "Clear cache". |
| **VLT-022** | P1 | Vault and Stash are unavailable in private windows (no commands, no Stash button, no viewer URLs). |
| **VLT-023** | P3 | Mobile clients (share sheet to Stash, Vault browser) on the same API. |
| **VLT-024** | P1 | Drag and drop of files and whole folders from the OS, paste (Ctrl/Cmd+V: files, images, links, text), file and folder pickers; bytes are read by the browser process, not passed through the UI bridge (fallback slice path only). |
| **VLT-025** | P1 | Transfers of files over 50 MB wait on metered connections unless allowed in Settings; Sync's "Nothing on metered connections" pauses all Vault transfers. |

### 33.2 Vault — server

| ID | Pri | Requirement |
|---|---|---|
| **VLT-040** | P1 | Part of the `veyra-sync` server (same accounts, device tokens, rate limits, transport): `/v1/vault/*` and `/v1/stash/*`, advertised as feature `vault` in `/v1/info`. |
| **VLT-041** | P1 | Storage under `/mnt/data/veyra/vault/` (metadata DB, contents, uploads, DB backups) and `/mnt/data/veyra/stash/` (stash contents), clearly named, each with a README, owned by the container user (0700). |
| **VLT-042** | P1 | Durable writes: chunk data `fdatasync`ed before it is recorded; commit = fsync, DB transaction, rename, directory fsync; startup reconciliation finishes or flags interrupted commits; contents are immutable. |
| **VLT-043** | P1 | Tree integrity in one transaction per batch: parent checks, no cycles, depth ≤ 64, unique names per folder (name tags), no writes inside the trash. |
| **VLT-044** | P1 | Quotas and full disks: per-account quota (optional), a free-space reserve for other services on the disk (default 50 GB), uploads refused before they start when space is short, 507 on a full disk without partial state. |
| **VLT-045** | P1 | Background jobs: expired uploads (48 h idle), trash (30 days), versions (30 days / 20), dead contents (7-day grace for the Vault, immediate for the Stash), tombstone compaction, Stash expiry every minute. |
| **VLT-046** | P1 | Weekly throttled scrub re-hashes stored contents and flags damaged ones (shown to clients and in `admin vault stats`). |
| **VLT-047** | P1 | Daily verified snapshots of `vault.db` (30 kept). Off-disk backup of contents: owner decision (until then the server disk is the only copy of Vault files). |
| **VLT-048** | P1 | Admin CLI: `admin vault stats`, `usage`, `quota`, `gc`, `scrub`, `backup`/`backups`/`verify`, `reconcile`. |
| **VLT-049** | P1 | Deleting a sync account deletes all its Vault and Stash data (rows at once, files in the background). |
| **VLT-050** | P1 | Logs carry routes, statuses, durations and byte counts only (no IDs, names, sizes per item, tokens or addresses). |
| **VLT-051** | P1 | Resource budget: chunks are streamed (no whole-chunk buffers), concurrent chunk writes capped; the container stays within its 256 MB limit under parallel uploads; idle cost unchanged. |

### 33.3 Stash

| ID | Pri | Requirement |
|---|---|---|
| **STH-001** | P1 | Account-wide Stash to move text, links, images and files between the owner's devices. |
| **STH-002** | P1 | Stash lifetime in Settings (1 hour / 24 hours (default) / 7 days / custom 10 minutes–30 days), stored on the server for the account and applied to every item; the server deletes expired items and their files on time, even when every device is off; shortening asks first when items would be deleted. |
| **STH-003** | P1 | Sidebar footer: the profile button moves next to the logo, a Stash button (with an item count) takes its place and opens a compact popover (lazy-loaded; footer change ≤ 1.5 KB of the sidebar bundle); "Open Vault" from the popover. |
| **STH-004** | P1 | Add by drag and drop (also onto the Stash button), paste (Ctrl/Cmd+V of text, links, images, files), file picker, and a quick text field. |
| **STH-005** | P1 | Each item shows a preview or icon, title, size, date and time, the device that stashed it, and "Deletes in 52m". |
| **STH-006** | P1 | Item actions: copy, download, open, move to Vault (without re-upload), delete; "Clear all". |
| **STH-007** | P1 | Live updates on every device of the account (server-sent events). |
| **STH-008** | P1 | End-to-end encrypted like the Vault. |
| **STH-009** | P1 | Limits: item ≤ 2 GB, ≤ 1000 items, ≤ 20 GB per account, with clear messages. |
| **STH-010** | P1 | Ctrl/Cmd+Shift+S (command "Open Stash", also in the palette) opens the Stash popover. |
| **STH-011** | P1 | Not available in private windows. |

---

## 34. Workspace tabs

Added 2026-12-08 (owner request: "Right click the sidebar to show new tabs to open"). Bridge contract:
`docs/bridge/workspace.md`. Each workspace tab is one local document (`veyra://<kind>/?id=<id>`, `workspace.db`)
and behaves like any tab: pin, rename, move to another window, sleep, session restore, reopen closed, history.

| ID | Pri | Requirement |
|---|---|---|
| **WRK-001** | P1 | Workspace tabs core and the sidebar's "new" menu: right-click on the tab list's empty space (or the New tab row, or the context-menu key there) shows "New browser tab" (Ctrl/Cmd+T), a Workspace section (Kanban Board, Canvas, Mind Map, Dashboard, Pomodoro) and a Utilities section (Vault, Stash), then "Customize menu" (hide/show, reorder; a synced pref). Each kind opens a new document in a new tab. Documents live in `workspace.db` per profile (health, backups), deleted ones are kept 30 days. The five are also commands (palette, intent search). Keyboard accessible, follows theme and palette, reduced motion, RTL. A page that is not in the build shows the error page. |
| **WRK-002** | P1 | Kanban board page: an editable board name (the tab title); columns (add, rename, reorder by drag, collapse, color, optional card limit); cards (quick add with Enter, inline edit, drag and drop with smooth motion and a drop placeholder, keyboard moves with Shift+arrows); each card can take its own sticky-note color (presets or a custom color) over the theme; card sheet with description, checklist with progress, colored labels, due date (overdue hint) and priority; filter; archive and restore; undo/redo. A new board starts with To do, Doing, Done. Smooth at 300+ cards; bad stored data never breaks the page. Owner, 2026-12-10: a card's checklist expands inside the card (progress like 2/5 with a thin bar and a chevron; add, check, edit, reorder and remove items there; the cards below glide down and up with it, never overlapped; open or closed is remembered); priority shows its name (Urgent, High, Medium, Low) with a colored icon, set from the card menu or keys 0-4; colors show under every theme, finish and palette; a premium look and motion, the same on Windows and macOS (card menu, filter by priority / label / due, shortcuts sheet, due chips for overdue / today / soon). |
| **WRK-003** | P1 | Canvas (`veyra://canvas/`): an infinite whiteboard for brainstorming and diagrams. Smooth pan (hand tool, Space-drag, middle button, trackpad scroll) and zoom (Ctrl/Cmd+wheel, pinch, zoom to fit, zoom %), subtle dot grid; tools: select, hand, text, sticky note, rectangle / ellipse / diamond, arrow and line connectors that stick to shapes and follow them, freehand pen with smoothing, eraser. Select, marquee, Shift multi-select, move, resize (a text box by its side handles, also while typing in it: the text rewraps and the height follows; moving sides snap to other objects), duplicate, delete, z-order, align / distribute, snap guides, group; copy / paste inside the page, plain text pastes as a text box, pasted pictures fit the 8 MiB document. Rich text in text boxes, notes and shapes (bold, italic, underline, strikethrough, size, sans / serif / mono / handwriting fonts, H1–H3, bulleted and numbered lists (typing "- ", "* ", "• ", "1. ", "1) " or "1- " at the start of a line starts one; Enter continues it, Enter on an empty item ends it, Tab / Shift+Tab nest, one undo takes the shortcut back), text color, highlight, alignment) with a floating format bar and the usual shortcuts, stored as a sanitized JSON model (never raw HTML). Colors follow the theme and palette. Undo / redo for every change; PNG / SVG export of the selection or everything; smooth at 1,000+ objects; keyboard and screen reader basics, RTL, reduced motion; the title is the document's; `data.v` validated, never crashes on bad data. |
| **WRK-004** | P1 | Mind map page: a central topic; Tab adds a child, Shift+Enter a sibling; inline edit (Enter, F2, double-click, a click on the selected topic, or just typing; Shift+Enter a new line; long text wraps inside the topic, never outside it); a width handle per topic (the text rewraps) and a text size; delete; drag a topic (with its branch) onto another to re-parent or between siblings to reorder; fold/unfold branches; tree shapes: balanced map, tree to the right, org chart (down), upward, timeline, and free placement (positions kept; a dropped branch is nudged clear and connectors go around topics); connectors curved, elbow or straight, topics as cards, pills or underlines; no two topics overlap and no connector runs through a topic in the automatic shapes; animated transitions between shapes and styles; connectors colored per branch; pan (drag, Space+drag), zoom (wheel, pinch), fit; optional topic colors; notes on topics; arrow-key navigation; undo/redo; export as PNG and SVG. Bad stored data never breaks the page. |
| **WRK-005** | P1 | Dashboard page (owner: "a new tab with custom widgets, shortcuts and live information pulled from any website"): a responsive grid of widgets with an editable name; add from a picker with previews, drag to move, drag the corner to resize (snaps to the grid, smooth), remove with undo, per-widget settings; edit mode vs view mode; keyboard (arrows move, Shift+arrows resize, Delete, Enter), RTL, reduced motion, skeletons while loading, graceful offline; starter layouts (Morning, Work, Markets & news) on an empty dashboard. Widgets: clock with world clocks, calendar, countdown, notes, to-do list, quick links with site icons, **watch any part of a web page** (picked on a copy of the page, found by its text or a CSS selector; changed values highlighted, optional notice when it changes / drops below / rises above / contains), news feed (RSS/Atom/JSON Feed, found from a site's page; subreddit, YouTube channel, GitHub releases), a value from a JSON address, weather (Open-Meteo), currencies (ECB rates via Frankfurter), crypto spot prices (Coinbase, display only), Veyra's usage meters, the reading list. Everything from the web goes through the browser (`dashboard.fetch`): http(s) only, no cookies, Shields applies, ≤ 2 MiB, 15 s timeout, ≤ 5 redirects (none from a public site to a local address), answers reused ≥ 1 min, ≤ 30 requests a minute per dashboard; only addresses the user gave and the three fixed services are contacted. `docs/bridge/dashboard.md`. |
| **WRK-007** | P1 | Workspace documents never vanish: closing a document's tab never deletes the document. The sidebar's "new" menu has **Recent** (documents of every kind, last changed first; one opens in its tab if it is open, else in a new tab) and **Recently deleted** (deleted in the last 30 days, newest first; choosing one restores it and opens it). |
| **WRK-006** | P1 | Pomodoro page: big timer with a progress ring; start/pause/skip/reset; focus, short and long breaks with set lengths and "long break every N"; auto-start options; a task label; today's sessions on a day strip with totals; generated chimes (start, break, end) with volume, or a local sound file (≤ 2 MB); optional ticking, off by default; rings on time when the tab is in the background; the tab title shows "12:34 · Focus" while running; color moods; state kept across reloads and restarts; keyboard (Space start/pause); the tab never sleeps while the timer runs. |


## 35. Veyra Agent Connector (Claude)

Added 2026-12-11 (owner request: let Claude use Veyra). Bridge contract and tool authoring: `docs/bridge/agent.md`;
threat model: ADR-0014.

| ID | Pri | Requirement |
|---|---|---|
| **AGT-001** | P1 | A local MCP server inside Veyra, off by default, per profile: HTTP on 127.0.0.1 only (port 47615, changeable), MCP Streamable HTTP for both the initialize-based protocol (2025-11-25 and older) and the stateless 2026-07-28 protocol (`server/discover`); `veyra --mcp-stdio` relays stdio clients (Claude desktop) to the running Veyra. Server instructions tell the agent how to use Veyra safely. |
| **AGT-002** | P1 | Access: a 256-bit token in the OS keystore, sent as `Authorization: Bearer`; 401 without it. Any `Origin` → 403, `Host` other than 127.0.0.1/localhost:<port> → 403 (DNS rebinding), JSON only (415), POST only (405), body ≤ 1 MiB (413), ≤ 16 connections, about 20 calls/s. New key from Settings signs every client out. |
| **AGT-003** | P1 | Settings → Claude & agents (lazy section): on/off and status, connected clients, Stop; the Claude Code command `claude mcp add --scope user --transport http veyra http://127.0.0.1:<port>/mcp --header "Authorization: Bearer <key>"` (Copy; key hidden until Show) with the hint "run /mcp in Claude Code; veyra should show connected"; the Claude desktop JSON (`--mcp-stdio`); access key show / new; port; where Claude browses; per-class policy; activity log. Theme, finish and palette live; keyboard; RTL. |
| **AGT-004** | P1 | Approval cards in the sidebar for calls that need the owner's yes: what exactly will happen (names, site), Allow once / Allow for this session / Deny; no answer within 2 minutes = Deny; a denied call is not retried silently. |
| **AGT-005** | P1 | Visible use: Claude's window says "Claude ·" in its title, its sidebar shows an accent glow and a "Claude is using Veyra" pill with Stop while a session is active; tabs Claude opened are marked; reduced motion respected. |
| **AGT-006** | P1 | Policy per class: read, act (small, undoable), sensitive (forms with data, sign-ins, payments, downloads, deleting, closing several tabs, settings, anything reaching other devices). Default: read and act allowed, sensitive asks. The agent can never change the connector's own settings, answer cards or reach passwords, profiles, extensions or keys. |
| **AGT-007** | P1 | Stop (pill or Settings) ends every session, cancels calls in flight and pending cards, and turns the connector off until the owner turns it on. |
| **AGT-008** | P1 | Activity log: the last 500 calls (time, client, tool, short arguments without typed text, outcome) in Settings, with Clear. |
| **AGT-009** | P1 | Where Claude browses: "Its own window" (default; a window of the same profile opened behind the owner's window without taking the focus, reused, recreated after it is closed; page tools without tab_id act there) or "My current window" (background tabs in the owner's active window, marked). Tools `get_agent_settings`, `set_browsing_mode`. Explicit tab ids reach all normal tabs. |
| **AGT-010** | P1 | Private windows are invisible to agents: never listed, read, counted or changed. |
| **AGT-011** | P1 | Page tools through DevTools only (isolated world, CDP input), never OS input: navigate, back/forward, reload, read_page, page_snapshot (refs), find, find_in_page, get_page_info, click, hover, type, press_key, scroll, select_option, wait_for, screenshot. Only http(s) pages; never Veyra's own pages or files. |
| **AGT-012** | P1 | Page safety: page content is marked untrusted; password, card and one-time-code fields are never filled or shown; keys into frames from other sites refused; clicks / Enter that submit sign-ins, POST forms or payments, downloads and non-web links ask or are refused; browser shortcuts, paste and copy unavailable. |
| **AGT-013** | P1 | Tab and window tools: list_tabs, list_windows, open_tab, close_tabs (several = sensitive), activate_tab, move_tab, pin_tab, rename_tab, mute_tab, sleep_tab, wake_tab, set_never_sleep, duplicate_tab, reopen_closed_tab, group_tabs, ungroup_tabs, set_group, new_window. |
| **AGT-014** | P1 | Tests: Node e2e with the official MCP TypeScript SDKs (1.x and 2.x) on Windows and macOS (`tests/agent/`), unit tests of the CEF-free core; no Claude account or credits needed. |

### 35b. Agent Connector: Veyra-feature tools

Added 2026-12-11 (spec item 5: tools for every Veyra feature an agent can use through the connector). Contract:
`docs/bridge/agent.md` ("Veyra-feature tools"). IDs AGT-030..AGT-034 (AGT-001..029 are the connector core's).

| ID | Pri | Requirement |
|---|---|---|
| **AGT-030** | P1 | Favorites (list, tree, search, lookup, add from an address or a tab, folders, rename, move, delete to Recently deleted, restore, open), history (search, recent, top sites, delete by visit, address, site or time range), downloads (list, pause, resume, cancel, remove, retry) and reading list (list, add, mark read, open, remove) tools. Deletes, retrying a download and removing from the reading list are sensitive and their approval card names the items. Private windows and their downloads are never shown. |
| **AGT-031** | P1 | Vault and Stash tools: status, list, search, folders, item details with note text, save a page, a link, a note or the user's selected text, create folder, rename, move, tag, delete to the Vault Trash (sensitive, card names the items), restore, open; Stash list, add page / link / text / selection, open, keep in the Vault, remove (sensitive). Never keys. Signed out: every call tells the user to sign in to Sync in Veyra. Selected text is marked untrusted page content. Reading content (note text, Stash text, searching note text) follows its own setting "Reading Vault and Stash content", Ask by default (security audit S6): an approval card names the note; while it asks, lists and searches show names and metadata only. |
| **AGT-032** | P1 | Workspace tools: list documents of every kind (and recently deleted), read a document as structured JSON (Kanban, mind map, dashboard, Pomodoro, Canvas texts), open, create, delete (sensitive), restore; Kanban add / update / move / archive a card, checklist items, priority, due date, labels; mind map add a topic; dashboard add a widget (notes, to-dos, quick links, countdown, others unconfigured); Pomodoro status and start / pause / toggle / skip / reset through the documented route. Edits are the pages' own (limits, ids) and an open page shows them. |
| **AGT-033** | P1 | Settings tools: get every user-facing setting (key, section, label, description, current value, allowed values, synced or not, read-only reason), search settings by words, change one (sensitive; validated like the Settings page and written through the same bridge command; the card shows current and new value and warns when a protection goes down). Never secrets, never the connector's own settings; password settings read-only. |
| **AGT-034** | P1 | Shields (tab status and counts, settings and lists, per-site on/off and level: sensitive, a filter list off: sensitive), sync and devices (status without keys or sign-in flow data, devices, other devices' tabs, send a tab: sensitive), translation (translate / show original, state), reader view, ambient sounds (status, play a preset or mix with a sleep timer, pause), the Quick Wheel's configuration, and an allow-list of command palette commands. |

## 36. Built-in VPN (Veyra only)

Added 2026-12-12 (owner request: Veyra's browsing through his own WireGuard VPN; it left the non-goals). Decision and
threat model: ADR-0015; contracts: `docs/bridge/vpn.md` (browser side and UI), `docs/bridge/vpn_engine.md` (engine).

| ID | Pri | Requirement |
|---|---|---|
| **VPN-001** | P1 | Import WireGuard `.conf` files (several at once, drag and drop, paste, `.zip` archives) into the profile's locations; clear errors with line numbers; scripts and routing keys are read past and listed. The keys go only into the OS keystore (never logged, synced, shown again, sent to a page); the rest is stored in the profile. Replace a location's file; remove a location (its keys deleted). |
| **VPN-002** | P1 | Country and city from the file name (Mullvad, Proton VPN incl. Secure Core, IVPN, AirVPN, Windscribe), else `# Country:` / `# City:` / `# Name:` comments, else the endpoint name; else the owner picks. Names, country, city editable; favorites. |
| **VPN-003** | P1 | The tunnel runs in a separate engine program (`veyra-vpn`) started by Veyra, offering SOCKS5 on 127.0.0.1 to that Veyra only; nothing of the system changes (no driver, adapter, route, admin right, registry). The engine is restarted with a backoff when it dies; a tunnel outage recovers by itself. |
| **VPN-004** | P1 | Kill switch, always on: while the VPN is on for a window and its tunnel is not up, nothing of it loads outside the VPN; the tab shows "VPN is reconnecting…" (or why it can't connect) and reloads by itself when connected. |
| **VPN-005** | P1 | Scope per profile: normal windows (default), private windows, or both; private windows may use their own location. Private windows of every profile follow the Default profile. |
| **VPN-006** | P1 | No leaks: names resolved only inside the tunnel; WebRTC only through the proxy (`disable_non_proxied_udp`) while on; no QUIC outside it; IPv6 only through the tunnel (or not at all); connections opened before a switch are closed; prefetch off; extensions, service workers and downloads of covered windows use it too. |
| **VPN-007** | P1 | Always direct: this device, the local network (RFC 1918, link-local, ULA, `.local`, `.home.arpa`, plain host names), Tailscale (100.64.0.0/10, `*.ts.net`), plus the owner's own sites and ranges (up to 50). |
| **VPN-008** | P1 | Agents (ADR-0014) cannot use, read or change the VPN: `vpn.*` forbidden, prefs outside the settings schema. |
| **VPN-009** | P1 | Sidebar: a badge at the end of the address field (flag and country code with a state dot; a quiet shield when off; red when it can't connect) opening a popover with on/off, the state and latency, and a location picker (favorites, recent, all by country, search). Lazy chunks only. |
| **VPN-010** | P1 | Settings → VPN (lazy section): on/off with the state, traffic and time connected; locations (import, edit, replace, remove); where it is used; always-direct list; locally drawn flags. Theme, finish and palette live; keyboard; RTL; reduced motion. |
| **VPN-011** | P2 | Performance: at least 300 Mbit/s through the tunnel on the reference PC, under 3 % page-load overhead beyond the tunnel's own latency, pages flowing within 1 s of the handshake. |
| **VPN-012** | P1 | Tests: unit tests of the parser, location guess, bypass rules, store and engine protocol; e2e on Windows and macOS with a stub engine and with the real engine and its test peer (pages through the tunnel, DNS in the tunnel, WebRTC, kill switch, bypass, private windows). |

---

*End of document. Changes to scope are made here first, then reflected in ADRs, `docs/STATUS.md`, and code.*
