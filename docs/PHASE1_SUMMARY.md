# Phase 1 — Foundation Spike: summary (Windows)

**Date:** 2026-11-21 · **Platform done:** Windows 11 x64 · **macOS:** deferred by decision ("Windows first"); code and CMake written, never compiled.

## Exit criteria (requirements 28)

| Criterion | Windows | macOS |
|---|---|---|
| Builds & runs | ✅ `tools/build.ps1`, pinned + SHA-256-verified CEF 158.0.3 | ⏳ not compiled |
| Sandbox / site isolation verified | ✅ automated (`tests/security/check_sandbox.ps1`): renderers Untrusted, GPU Low; network service Medium (WARN, matches CEF default) | ⏳ |
| ADR-001 (UI technology) decided with data | ✅ WebUI sidebar accepted for Windows (≈ 19 MB) | ⏳ M2 confirmation |
| ADR-002 (CEF style) decided with data | ✅ Chrome-style tabs as native child windows | ⏳ `SetAsChild` with `NSView` to verify |

## What exists now

- **Window:** Alloy-style CEF Views window; left sidebar = `veyra://ui` (Svelte); tabs = Chrome-style browsers in native child windows (any number per window).
- **Browsing:** address field (Brave search default, localhost/https rules, unit-tested), tabs (open/close/switch/popups-as-tabs), keyboard shortcuts, DevTools, PDF viewer, downloads (with Mark-of-the-Web), Chrome permission bubbles, print preview.
- **Extensions:** install from the Chrome Web Store with Chrome's permission prompt; sidebar extension buttons open popups; extension-opened tabs become Veyra tabs. Tested: Bitwarden, Dark Reader, Google Translate. **Known limit:** popups can't fully act on the active tab (see `EXTENSIONS_COMPAT.md`).
- **Privacy:** zero contacts to Google during a 120 s idle capture (component updater, network time, AI-Mode check, search preconnect, Privacy Sandbox, segmentation platform, external-extension registry all disabled); Chromium's own session restore disabled.
- **Branding:** Fold icon on exe/window/taskbar.
- **Tests:** unit tests (url input), `--veyra-self-test` (tabs + DevTools), sandbox check, forbidden-switch scan, idle NetLog privacy check, perf baseline + Chrome/cefsimple comparison, CI workflow (not yet run — repository not pushed).

## Key numbers (Windows reference, warm)

| | Veyra | Chrome 158 |
|---|---|---|
| Idle memory, 1 window, blank tab | 202 MB | 286 MB |
| Browser process | 34 MB | 61 MB |
| Idle CPU | 0.07 % | 0.12 % |
| Window visible after launch | 0.3–0.9 s | 0.4–0.9 s |

## Open items carried into Phase 2

1. Push the repository so the CI workflow runs (needs the developer).
2. macOS: compile, `NSView` child-window tabs, sandbox check, M2 memory confirmation.
3. Cold-start measurement (needs a reboot).
4. Extension popups + active tab (accepted limitation; revisit).
5. `content-autofill.googleapis.com` request when visiting google.com (Autofill server predictions; PRIV-004).
6. Real-keyboard focus traversal between sidebar and tab; DPI scaling > 100 %.
7. Graceful shutdown occasionally slow (seen once in perf runs).
