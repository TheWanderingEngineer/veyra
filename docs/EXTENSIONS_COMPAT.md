# Extension compatibility (EXT-005)

Tested in Veyra's Chrome-style tabs (ADR-0002). Status values: **works** / **partial** / **broken** / **untested**.

| Extension | Version | Veyra build | Date | Install | Runs | Notes |
|---|---|---|---|---|---|---|
| Bitwarden Password Manager (`nngceckbapebfimnlniiiahkandclblb`) | 2026.11.0 (MV3) | Phase 1, Windows | 2026-11-21 | **works** — from the Chrome Web Store via "Add to Chrome" + Chrome's "Add extension" permission prompt | **partial** | Persists across restarts. Its welcome page opens as a Veyra tab (stray-browser adoption). Its popup UI works when opened as a page (`chrome-extension://…/popup/index.html`). **No toolbar button yet** (EXT-003), so the popup can't be opened the normal way; keyboard commands and in-page autofill menu not tested; login not tested. |
| Dark Reader | — | — | — | untested | untested | |
| Google Translate | — | — | — | untested | untested | |

## Known behaviour

- The Chrome Web Store shows a "Switch to Chrome to install extensions" banner and popup (it detects a non-Google build). Installing still works.
- Tabs that extensions open (`chrome.tabs.create`) arrive in a plain Chromium window; Veyra cancels that browser and reopens the page as a Veyra tab. Chromium's own New Tab page (Google NTP) that comes with it is closed, not adopted.
