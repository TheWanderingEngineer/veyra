# Extension compatibility (EXT-005)

Tested in Veyra's Chrome-style tabs (ADR-0002). Status values: **works** / **partial** / **broken** / **untested**.

| Extension | Version | Veyra build | Date | Install | Runs | Notes |
|---|---|---|---|---|---|---|
| Bitwarden Password Manager (`nngceckbapebfimnlniiiahkandclblb`) | 2026.11.0 (MV3) | Phase 1, Windows | 2026-11-21 | **works** — from the Chrome Web Store via "Add to Chrome" + Chrome's "Add extension" permission prompt | **partial** | Persists across restarts. Its welcome page opens as a Veyra tab (stray-browser adoption). Its popup opens from the **sidebar extension button** in a 380×600 panel next to the sidebar and renders correctly. On first open Bitwarden itself opens its "default password manager" page as a tab (adopted into Veyra). Keyboard commands, in-page autofill menu and login not tested. |
| Dark Reader (`eimadpbcbfnmbkopoojfekhnkhdbieeh`) | current CWS | Phase 1, Windows | 2026-11-21 | **works** (Web Store + permission prompt) | **partial** | Popup opens from the sidebar and renders fully; global On/Off, Dark/Light, brightness/contrast controls present. **Popup can't see the active tab** — shows "about: — This page is protected by browser", so per-site controls don't apply to the page you're on. Help page opened as a Veyra tab. Effect on pages not yet verified. |
| Google Translate (`aapbdbdomjkkjkaonfhkkikfgjllcleb`) | current CWS | Phase 1, Windows | 2026-11-21 | **works** (Web Store + permission prompt) | **partial** | Popup opens from the sidebar (translate-text box works visually). **"Translate this page" missing** — same active-tab problem. Selection bubble / right-click translate not tested yet. |

## Known behaviour

- The Chrome Web Store shows a "Switch to Chrome to install extensions" banner and popup (it detects a non-Google build). Installing still works.
- Tabs that extensions open (`chrome.tabs.create`) arrive in a plain Chromium window; Veyra cancels that browser and reopens the page as a Veyra tab. Chromium's own New Tab page (Google NTP) that comes with it is closed, not adopted.
- Extension popups are shown at a fixed 380×600 (Chromium's auto-resize keeps Chrome-style popup pages at the tiny width they first measure). Extensions whose action has no popup (`chrome.action.onClicked`) can't be triggered from Veyra yet.
- **Open issue — extension popups don't see the active tab (investigated 2026-11-21).** Findings:
  - In Chromium's extension model every Veyra tab is its own `popup`-type window with one tab, and the action popup is another window (the focused one). So "active tab of the current/last-focused window" resolves to the popup.
  - CEF's browser id is **not** the extension `tabId` in Chrome style (e.g. 7 vs 1050050301), despite the CEF header comment.
  - Veyra now injects a small shim into popup pages that answers `chrome.tabs.query({active, currentWindow|lastFocusedWindow})` and `chrome.windows.getCurrent/getLastFocused` with the tab the popup was opened for (matched by URL). Verified: Google Translate's popup query is intercepted.
  - **Not solved:** (a) extensions that ask from their background service worker (Dark Reader, Bitwarden) — the shim can't reach service workers; (b) extensions that rely on the **activeTab** grant Chrome gives when you click the toolbar button (Google Translate's "translate this page": without the grant it can't even see the page URL). Both need Chrome's own action/toolbar plumbing, which CEF only exposes for Chrome-style BrowserViews (one per window).
  - Options to revisit: CEF upstream support for extension actions in custom UIs; a small CEF/Chromium patch to attach popups to the owner tab and grant activeTab; or per-window Chrome toolbars if a future CEF lifts the one-BrowserView limit.
- Fixed while investigating: Chromium's own session restore re-created every previous tab browser as hidden windows (they showed up as duplicate tabs and in the extension window list). Veyra now discards Chromium's `Sessions` folder at startup; Veyra will do its own session restore (SES-001).
