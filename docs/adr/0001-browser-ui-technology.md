# ADR-0001: Browser-chrome UI technology

- **Status:** **Accepted for Windows (2026-11-21)**: internal WebUI sidebar (see Decision). macOS confirmation on the 8 GB M2 still pending.
- **Date:** 2026-11-21 (created)
- **Deciders:** developer (owner)
- **Related requirements:** PERF-013, PERF-012, PERF-001, PERF-006, ARC-003, ARC-004, ARC-005, SEC-006, SEC-007, SEC-009, UI-002, UI-006, ANI-001, ANI-003, A11Y-001, KEY-005, BLD-011, VT-001, SB-010
- **Related ADRs:** ADR-0002 (browser style), ADR-0007 (WebUI framework, only if this ADR selects WebUI)

## Context

Veyra draws its own browser chrome (vertical tab sidebar, toolbar, omnibox, right-side tool panels, menus). It must be consistent on Windows and macOS (UI-006), animate smoothly on the compositor (ANI-003, PERF-006), be fully keyboard- and screen-reader-accessible (KEY-005, A11Y-001), and never let web content draw over or impersonate it (ARC-003).

The binding constraint is memory on the **M2 / 8 GB** reference Mac. PERF-013 caps browser-UI overhead at **≤ 80 MB for the first window and ≤ 15 MB for each additional window**. A WebUI approach costs at least one extra renderer process; whether that fits is unknown until measured with the pinned CEF (`158.0.3+g8c29be2+chromium-158.0.8127.18`).

The developer decided (2026-11-21, Q-01): prototype WebUI in Phase 1, keep it only if PERF-013 is met, otherwise use native CEF Views.

## Options

### Option A — Internal WebUI hosted in CEF Views (recommended, conditional)
HTML/CSS/TypeScript served from `veyra://` (bundled resources only, ARC-004), rendered in CEF Views browser views. Target: one shared UI renderer process per profile.
- **Pros:** one implementation for both OSes; design tokens shared with internal pages (UI-002); fast iteration on theming and animation; rich text/bidi handling for free.
- **Cons:** renderer process memory; IPC hop for every UI action (latency, attack surface on the bridge — SEC-006/SEC-009); accessibility of a web-rendered chrome must be verified on Narrator/NVDA and VoiceOver; need to keep the UI renderer separate from web-content renderers.

### Option B — Native CEF Views controls
`CefLabelButton`, `CefTextfield`, `CefPanel`, etc., drawn by Chromium's views toolkit.
- **Pros:** no extra renderer; native accessibility via Chromium views; lowest memory.
- **Cons:** limited widget set and styling; custom animations and complex lists (vertical tabs with groups, drag-and-drop) are laborious; theming is code-only.

### Option C — Separate native UIs per OS (Win32/AppKit)
- **Pros:** best platform fidelity and memory.
- **Cons:** two UIs to build and keep in parity (violates the spirit of UI-006 for a solo developer); Linux later would need a third.

## Decision

**Accepted for Windows (2026-11-21): Option A — internal WebUI sidebar** (`veyra://ui`, Svelte, Alloy-style BrowserView). Confirmation on the binding M2 8 GB Mac is still required (decision rule below); if it fails there, revisit with the hybrid option.

Evidence (Windows reference machine): UI renderer ≈ 19 MB private (Veyra 3 renderers 51.8 MB vs. cefsimple 2 renderers 32.9 MB at idle) against a ≤ 80 MB budget; browser process 33.6 MB vs. cefsimple 39.3 MB; warm start 0.3–0.9 s; web pages cannot reach the bridge and cannot load `veyra://ui`. Total idle memory is 29 % below Chrome 158.

### Phase 1 prototype (what is being built)

- One internal page `veyra://ui/index.html` rendered in a CEF Views browser view as the **left sidebar**: back/forward/reload buttons, address field, vertical tab list.
- Web content in **separate** browser views to the right of the sidebar (one per tab).
- Bridge: CEF message router (`window.cefQuery` / `CefMessageRouterBrowserSide`) carrying JSON messages, validated in the browser process (type, size, origin `veyra://ui`, profile) per ARC-005/SEC-009. The schema is versioned from day one even in the prototype.

## Phase 1 validation checklist

Fill in results with raw numbers. Methodology: [`docs/PERF_REFERENCE.md`](../PERF_REFERENCE.md). Measure on **both** reference machines; the M2 8 GB result is binding.

| # | Check / measurement | Method | Target | Result (Win) | Result (Mac) | Date / CEF |
|---|---|---|---|---|---|---|
| 1 | UI renderer private memory, first window, idle 60 s after NTP | PERF_REFERENCE §PERF-013 | ≤ 80 MB | ≈ 19 MB (renderer delta vs cefsimple, 30 s idle) | | |
| 2 | Additional UI memory per extra window (2nd and 3rd window) | same | ≤ 15 MB each | | | |
| 3 | Does a second window share the UI renderer process? (process count delta) | Task Manager / Activity Monitor | 0 new UI processes | | | |
| 4 | Browser-process overhead vs. `cefclient` | PERF_REFERENCE §PERF-012 | ≤ +30 MB | 33.6 MB vs cefsimple 39.3 MB → pass | | |
| 5 | Cold start to interactive with WebUI sidebar | PERF_REFERENCE §PERF-001 | ≤ 1.0 s Win / ≤ 0.8 s Mac | warm 0.3–0.9 s; cold not measured yet | | |
| 6 | Cold start delta WebUI vs. same shell with native Views sidebar | A/B build | record (informs decision) | | | |
| 7 | Bridge round-trip latency (UI click → browser handler → UI ack), p50/p95 | timestamped log, 1000 iterations | p95 ≤ 8 ms | | | |
| 8 | Tab list animation frame times (open/close/reorder 20 tabs) | DevTools performance trace on UI view | no frame > 16.7 ms | | | |
| 9 | Web content cannot call `cefQuery` / reach bridge (page at https:// and file://) | security test | rejected, logged | pass: `cefQuery` undefined in a web page; navigation to veyra://ui blocked + logged | | |
| 10 | Internal page CSP blocks inline script and remote origins | security test | blocked | | | |
| 11 | UI view keeps working after a web-content renderer crash (and vice versa) | kill renderer process | isolated | | | |
| 12 | Screen reader reads sidebar buttons and tab list (Narrator, VoiceOver) | manual | roles/names correct | | | |
| 13 | Keyboard: focus moves between sidebar and content (F6 cycle feasible) | manual | works | | | |
| 14 | Extension popups / permission bubbles position correctly next to the WebUI sidebar | manual, with ADR-0002 checks | correct | extension popups open as their own window next to the sidebar (correct position); permission bubbles appear over the tab area | | |
| 15 | Native Views fallback sidebar memory (same features) for comparison | same as #1 | record | | | |

**Decision rule:** Accept Option A if #1, #2, #4, #5 meet targets on the M2 and #9–#11 pass. Otherwise Option B (or hybrid with written justification).

## Bookmarks bar (2026-11-22)

The bookmarks bar (TB-004) sits between the title strip and the page. Tabs are native child windows, so the
sidebar's HTML cannot draw there; the options were a second, small Alloy browser view per window with its own
internal page, or native CEF Views. A browser view brings a renderer process per window (13-30 MB private each in
measurements of the same build, against PERF-013's 15 MB per extra window); Views label/menu buttons cost no
process and about 1.5 MB of browser-process private memory in a quick one-run comparison (bar with 17 items:
52.6 MB vs 51.0 MB without, within run-to-run noise; 8 processes either way). **Decision: native Views**
(`app/core/bookmarks_bar_view.h`): label buttons with favicons or drawn glyphs, folders and the overflow as
`CefMenuModel` menus, colors and font from the window chrome (same as the title strip). Views buttons only report
left clicks, so middle/right clicks come through the window frame's window procedure
(`WindowFrameDelegate::OnClientMouseUp`). Trade-offs: no drag-to-reorder and no icons inside the dropdown menus
(`CefMenuModel` has none).

## Consequences

- **If WebUI:** ADR-0007 must pick the framework; BLD-011 applies (TypeScript + Vite, packed into resources); the `veyra://` bridge becomes the main attack surface for the chrome and needs fuzzing (SEC-040) and capability scoping per page (ARC-005). Playwright E2E can drive the UI (Section 27.1) — but only through the test-only debugging port (TST-003).
- **If native Views:** BLD-011 and ADR-0007 are dropped for the chrome (internal pages like `veyra://settings` may still be WebUI); UI-002 tokens must be consumable from C++; animation work moves to Views.
- Either way, the sidebar/content split from the prototype (tabs left, panels right — VT-001, SB-010) carries forward.
- Revisit if a CEF upgrade changes renderer memory significantly (> 10 MB) or if PERF-013 regresses in CI (PERF-043).
