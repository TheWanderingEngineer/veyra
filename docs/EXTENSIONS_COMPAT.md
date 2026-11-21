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
- **Open issue — extension popups don't see the active tab.** The popup runs in its own Chrome-style window, which Chromium treats as the "current window", so `chrome.tabs.query({active: true, currentWindow: true})` returns the popup instead of the page you're on. Affects page-specific popup features of Dark Reader, Google Translate and likely Bitwarden. Next step: open the popup without stealing focus from the tab (so the tab stays the last-focused window), or another way to attach the popup to the tab's window.
