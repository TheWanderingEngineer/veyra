# ADR-0007: UI framework for WebUI

- **Status:** Proposed, **in use in practice**: the UI is built with Svelte 5 + Vite (ui/package.json, lockfile committed) since Phase 1. The comparison measurements below were never recorded; accept or revisit with them.
- **Date:** 2026-11-21 (created)
- **Deciders:** developer (owner)
- **Related requirements:** BLD-011, PERF-013, PERF-001, ANI-001..ANI-004, UI-002, A11Y-001, A11Y-002, SEC-007, I18N-001, AI-048
- **Related ADRs:** ADR-0001

## Context

If the browser chrome and internal pages are WebUI, they need a **compile-time-light** framework (small runtime, fast startup, low memory) bundled with **Vite** into app resources, with **no runtime CDN or remote code** (BLD-011) and a strict CSP: no `unsafe-inline`, no `unsafe-eval` (SEC-007). UI memory is capped by PERF-013. Design tokens are shared with native surfaces (UI-002). Text must handle mixed Arabic/English (AI-048).

The Phase 1 prototype (`veyra://ui/index.html`) may start framework-free (plain TypeScript) to measure the floor; the framework's added cost is then measured on top.

## Options

| Option | Runtime size (approx.) | Pros | Cons |
|---|---|---|---|
| **Svelte (5)** | very small, compiled | Compile-time reactivity, tiny output, built-in transitions | Compiler-specific syntax |
| **Lit** | small (~5–6 KB) | Web Components standard, no VDOM, good encapsulation | Reactivity more manual; shadow DOM a11y/focus nuances |
| Preact | small (~4 KB) | React-like, familiar | VDOM overhead; JSX tooling |
| Vanilla TS | 0 | Lowest cost | Manual DOM state management grows quickly |
| React/Vue/Angular | larger | Ecosystem | Runtime/memory cost contradicts PERF-013 goals |

All candidates must work under a CSP without `unsafe-eval` and without inline scripts (verify each build's output, e.g., no `new Function`).

## Decision

**Not yet decided.** Recommendation from requirements 30.1: **Svelte or Lit + Vite**. Choose by measuring the same sidebar implemented (minimally) in each, or by measuring the plain-TS prototype and adding the leading candidate.

## Validation (Phase 1, only if ADR-0001 proceeds with WebUI)

| # | Measurement | Target | Svelte | Lit | Vanilla TS |
|---|---|---|---|---|---|
| 1 | UI renderer memory delta vs. vanilla prototype (same features) | record; whole UI must stay ≤ 80 MB | | | 0 (baseline) |
| 2 | Bundle size (gzip) | record | | | |
| 3 | Time to first paint of `veyra://ui/index.html` | record | | | |
| 4 | Works under strict CSP (no unsafe-inline/eval) | pass | | | |
| 5 | 20-tab list reorder animation, frame times | no frame > 16.7 ms | | | |

## Consequences

- The chosen framework is pinned (npm lockfile committed), license-checked, and listed in `THIRD_PARTY_NOTICES.md`.
- Node 20 is the build-time dependency (dev machine has Node 20); no Node at runtime.
- If ADR-0001 selects native Views, this ADR is marked **Superseded/Not applicable** for the chrome, but may still apply to internal pages (`veyra://settings`, `veyra://history`, …).
