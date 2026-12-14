# ADR-0002: CEF browser style & feature availability

- **Status:** **Accepted for Windows (2026-11-21)**: Chrome-style tabs as native child windows (see Decision). macOS to be verified.
- **Date:** 2026-11-21 (created)
- **Deciders:** developer (owner)
- **Related requirements:** ARC-001, ARC-002, ARC-021, EXT-001, EXT-003, EXT-007, EXT-009, MED-001, PG-004, PG-005, PERM-001, PERM-002, PWD-001, PWD-008, DL-003, PRIV-004, SEC-001, SEC-002
- **Related ADRs:** ADR-0001 (UI technology), ADR-0005 (interception path)

## Context

Current CEF uses the Chrome bootstrap and offers two browser styles:

- **Chrome style** — Chrome's own browser UI components and features (extensions, PDF viewer, print preview, permission bubbles, autofill, downloads UI) running inside CEF. A Chrome toolbar may be shown or hidden.
- **Alloy style** — the classic minimal CEF browser; most Chrome features absent; the embedder implements them.

Veyra needs MV3 extensions (EXT-001; must-haves Bitwarden, Dark Reader, Google Translate — EXT-005), the PDF viewer (MED-001), print preview (PG-004), DevTools (PG-005) and Chromium permission prompts (PERM-001/002), while supplying its own browser chrome (ADR-0001). Pinned CEF: `158.0.3+g8c29be2+chromium-158.0.8127.18`. Feature availability per style changes between CEF versions and must be **verified, not assumed** (requirements 0.6 rule 2).

Open questions:
- How are extension toolbar actions and popups surfaced when the Chrome toolbar is hidden (EXT-003)?
- Does Chrome style also run Chromium's own History / Bookmarks services, duplicating Veyra's SQLite stores (ARC-021)?
- Which Google-contacting Chrome services come along with Chrome style and how are they disabled (PRIV-004)?
- Where do permission bubbles anchor when there is no Chrome omnibox (PERM-002)?

## Options

### Option A — Chrome style for web content, Chrome toolbar hidden, Veyra UI (recommended)
- **Pros:** extensions, PDF, print preview, permission UI, autofill as upstream; least custom code (requirements 0.6 rule 3).
- **Cons:** more Chrome internals present (background services to disable, possible duplicate storage); some UI (bubbles, extension popups) anchors to Chrome's assumed toolbar.

### Option B — Alloy style
- **Pros:** minimal, full control, smaller surface.
- **Cons:** no Chrome Web Store extensions, no Chrome PDF/print preview UI, permission UI to be built — unacceptable for EXT-001/MED-001/PG-004.

### Option C — Mixed: Chrome style for web content, Alloy style for internal UI views
- Candidate if the WebUI sidebar (ADR-0001) benefits from Alloy's lighter footprint. To be measured.

## Decision

**Accepted for Windows (2026-11-21); macOS to be verified.** Web content tabs are **Chrome-style browsers hosted as native child windows** (`CefBrowserHost::CreateBrowser` + `CefWindowInfo::SetAsChild(container_hwnd, rect)` + `runtime_style = CEF_RUNTIME_STYLE_CHROME`) inside Veyra's CEF Views window. The `veyra://ui` sidebar stays an **Alloy-style BrowserView** in the Views layout; an empty `CefPanel` placeholder reserves the tab area and a Win32 container HWND follows its bounds. Only the active tab's HWND is visible.

Why: CEF allows only one Chrome-style *BrowserView* per window for its whole lifetime (swap model crashes), but no such limit exists for Chrome-style browsers created as child windows. Spike results (`D:\VeyraCacheepro`, repro.cc native mode): 3 Chrome-style tabs + Alloy sidebar in one window; switching keeps page + history; resize works; closing one tab leaves the others; Chrome PDF viewer, `chrome://extensions`, Chrome permission bubbles and print preview all appear; memory within noise of Alloy BrowserViews.

Implementation rules learned from the spike:
- Re-assert tab visibility after creation (CEF re-shows a just-created hidden child once).
- Window close with asynchronous tab closes (e.g. PDF tab): call `window->Close()` again from `OnBeforeClose` while quitting, or the window never closes.
- Ignore `ERR_ABORTED` load errors from the internal PDF extension frame.
- Merge, never replace, `--disable-features`/`--enable-features` (root cause of the earlier crash).
- Still to verify: real keyboard focus/traversal between sidebar and tab, DPI scaling ≠ 100 %, extension installation and toolbar popups, Views-drawn overlays over the tab area, macOS equivalent (`SetAsChild` with an `NSView`).

## Phase 1 findings (2026-11-21, Windows, CEF 158.0.3)

1. **Hard limit found in the CEF headers** (`include/internal/cef_types_runtime.h`): *"Alloy style Windows with the Views framework can host only Alloy style BrowserViews but Chrome style Windows can host both style BrowserViews. Additionally, a Chrome style Window can host at most one Chrome style BrowserView but potentially multiple Alloy style BrowserViews."* Option A as originally written (one Chrome-style BrowserView per tab inside one window) is therefore **not possible**. Remaining candidates:
   - **A1** — one Chrome-style BrowserView per window and swap the active tab's browser in and out. Unverified whether a Chrome-style browser survives being detached from the window. Next spike.
   - **A2** — Alloy-style tabs (what the Phase 1 shell uses now; works). Must verify what Alloy loses in practice: Chrome Web Store extensions (likely), PDF viewer, print preview, permission UI.
   - **A3** — Chrome-style default windows with Chrome's own tab strip. Rejected: no custom UI.
2. The Phase 1 shell runs the `veyra://ui` sidebar and all tabs as **Alloy-style** BrowserViews in an Alloy-style window. Navigation, multiple tabs, popups-as-tabs, DevTools key bindings and the UI bridge work.
   **A1 spike results (switch `--veyra-chrome-style-tabs`, Chrome-style window, tabs as Chrome-style BrowserViews, only the active one attached):**

   | Variant | Result |
   |---|---|
   | Alloy sidebar view added first, then one Chrome-style tab view | CEF refuses the tab: `browser_view_impl.cc:322 Cannot add multiple Chrome style BrowserViews` (even for the first tab); tabs never load |
   | Chrome-style tab added before the Alloy sidebar | `libcef.dll` access violation (0xC0000005) at startup, reproducible |
   | No sidebar, tab inside a `CefPanel` | `libcef.dll` access violation |
   | No sidebar, tab added directly to the window (cefsimple-style) | `libcef.dll` access violation |

   **Isolation tests (same day):**
   - CEF's own `cefsimple` (built from the same distribution, Views + default Chrome style) **runs fine**, also with all of Veyra's command-line switches added → Chrome style itself works on this machine; the crash is triggered by something in Veyra's integration.
   - Ruled out: Veyra's command-line switches; the custom `cache_path` (`<root>\Default`); focusing the view before the window is shown.
   - Remaining suspects: one object acting as window delegate + browser-view delegate + client; the never-attached sidebar BrowserView created in the same window; handlers Veyra implements that cefsimple does not (request/keyboard handlers, message router).

   Conclusion for Phase 1: **Chrome-style browser views do not yet work in Veyra's window**; the cause is in Veyra's code path, not CEF in general. Next steps before deciding ADR-002: (1) symbolized crash stack (CEF 158.0.3 release symbols + cdb), or bisect by porting cefsimple's structure step by step (separate window delegate / view delegate / client); (2) re-test the one-attached-view swap once a single Chrome-style tab works; (3) check what Alloy style still supports (PDF, print preview, permission prompts, extensions — CEF removed most Alloy extension support in recent versions, so EXT-001 is at risk). Until then the shell stays on **Alloy** (works, sandboxed, site-isolated).
   **Root causes found (minimal repro in `D:\VeyraCache
epro`, 2026-11-21):**
   - **Crash = Veyra bug, now fixed.** CEF puts its own `--disable-features=GlicActorUi,AutofillActorMode,LensOverlay,KillOnInvalidNavigationHeaders` on the command line before `OnBeforeCommandLineProcessing`; Veyra appended a second `--disable-features`, which *replaced* CEF's list. Re-enabling `GlicActorUi` crashes Chrome-style browser creation inside `AddChildView` (libcef+0x16480b4). It also silently re-enabled the other three features in Alloy builds. Fix: merge with the existing value (`app/core/veyra_app.cc`). The same rule applies to `--enable-features` if Veyra ever sets it.
   - **"Cannot add multiple Chrome style BrowserViews" = ordering rule.** In a Chrome-style window the Chrome-style BrowserView must be the first BrowserView ever added; the Alloy sidebar is now inserted after it (`AddChildViewAt(ui_view_, 0)`). Verified in Veyra: Chrome-style tab (PDF viewer) + Alloy sidebar render together and the window closes cleanly.
   - **A1 swap model rejected.** After the Chrome-style view is detached, the window refuses any *new* Chrome-style view for its lifetime; re-attaching the same view works but logs `NOTREACHED … Observers can only be added once!`; calling `GoBack()` on a detached view crashes the browser process; closing the window while a view is detached aborts. → One Chrome-style BrowserView per window, period.
   - **Next candidate (spike running):** each tab as a Chrome-style browser in a *native child window* (`CefWindowInfo::SetAsChild` + `runtime_style = CEF_RUNTIME_STYLE_CHROME`) inside the Views window, which CEF documents without a one-per-window limit.

3. The Chrome bootstrap reads extensions that are registered for **Google Chrome** in the Windows registry (`Software\Google\Chrome\Extensions\…`, seen in the debug log). Veyra must not inherit another browser's external extensions → new requirement **EXT-010**.
4. Chrome sign-in machinery is present ("Desktop Identity Consistency cannot be enabled as no OAuth client ID…" warning). Harmless, but part of the PRIV-004 inventory.

## Phase 1 validation checklist

Record per platform with the pinned CEF version.

| # | Verification | Method | Pass criterion | Result (Win) | Result (Mac) | Notes |
|---|---|---|---|---|---|---|
| 1 | Chrome-style browser view embedded in a Veyra CEF Views window with Chrome toolbar hidden | prototype | renders, navigates | **Blocked as designed:** max one Chrome-style view per window (see findings). Alloy-style tabs work. | | |
| 2 | PDF viewer opens a local and remote PDF; search, zoom, print, download | manual | all work | **Alloy: Pass (2026-11-21)** — remote PDF opens in the PDFium viewer with thumbnails, zoom, rotate, annotate, download and print buttons. Search/print not exercised. | | MED-001 |
| 3 | Print preview opens, Save as PDF works | manual | works | | | PG-004 |
| 4 | DevTools opens (F12, docked + undocked) | manual | works | | | PG-005 |
| 5 | Install one MV3 extension from Chrome Web Store (Bitwarden) | manual | installs, runs | | | EXT-001 |
| 6 | Install unpacked MV3 extension (developer mode) | manual | loads | | | EXT-001 |
| 7 | Extension action/popup can be triggered and positioned from Veyra UI (API available?) | prototype | popup opens anchored to Veyra button | | | EXT-003; document fallback if not |
| 8 | Extension in-page popups (Bitwarden autofill menu, Translate selection bubble) render correctly beside the sidebar | manual | correct position | | | EXT-009 |
| 9 | Permission prompts (camera, mic, location, notifications) appear, show origin, are dismissible; where do they anchor? | local test page | prompt shown, origin visible | **Alloy: no prompt UI.** Without a handler, geolocation/notification/mic requests hang (page stuck loading). Veyra now denies all requests immediately (`CefPermissionHandler`) until its own prompts exist (PERM-001/002). | | PERM-001/002 |
| 10 | Chromium History/Bookmarks services active? Files created in profile dir (`History`, `Bookmarks`)? | profile dir inspection after browsing | documented; disable/avoid if duplicate | | | ARC-021 |
| 11 | Downloads get Mark-of-the-Web (Win) / quarantine xattr (Mac) | download test file, inspect | present | **Alloy, Windows: Pass** — internet download gets `Zone.Identifier` (ZoneId=3 + HostUrl). A `localhost` download gets none (Windows zone rules). | | DL-003 |
| 12 | Sandbox active for renderer/GPU/utility; site-per-process on | automated check | enabled | **Pass (Alloy, 2026-11-21):** renderers + storage service run at Untrusted integrity, GPU at Low; no `--no-sandbox`; `chrome://process-internals` reports "Site Per Process". Network service runs at Medium — compare with Chrome 158 on the same machine. | | SEC-001/002 |
| 13 | Outbound Google traffic at idle with Chrome style (variations, component updater, UMA, safe browsing, GCM) | mitmproxy capture 10 min | list every host; record switches/prefs that disable each | | | PRIV-003/004; feeds NETWORK_ENDPOINTS.md |
| 14 | Memory: Chrome-style vs Alloy-style browser view, blank page | PERF_REFERENCE | record delta | | | informs Option C |
| 15 | Request interception hook available for Shields in Chrome style (`CefResourceRequestHandler`) and overhead | prototype | works; overhead recorded | | | ADR-0005, SHLD-009 |

## macOS result (2026-11-25, CEF 158.0.3 macosarm64)

The native-child approach builds and browses on macOS (`app/platform/mac/tab_host_mac.mm`: a container `NSView` over the tab area, tabs created with `SetAsChild(container_view, rect)`), but CEF creates every browser with a `parent_view` as **Alloy** style (`include/internal/cef_types_mac.h`, `runtime_style`: "Alloy style will always be used if ... |parent_view| is provided"). macOS tabs are therefore Alloy tabs (`platform::TabWindowsCanBeChromeStyle()` is false; the window behaves as with `--veyra-alloy-tabs`). Chrome-style tabs on macOS need A1 (one Chrome-style BrowserView per window, active tab swapped in) or a CEF change; tracked in `docs/KNOWN_GAPS.md` #14 and `docs/MAC_BUILD.md`.

## macOS: Chrome-style tabs in their own windows (2026-12-14, CEF 158.0.3 macosarm64, M2, macOS 26.5)

**Decision: with `--veyra-chrome-tabs` (an opt-in, release builds too; Alloy stays the default until the open items
below and the owner's hand checks are done), each macOS tab is its own frameless Chrome-style `CefWindow` holding one
Chrome-style `BrowserView`, a Views child widget of the browser window** (`CefWindowDelegate::GetParentWindow`: an `NSWindow` child window, which
AppKit moves with its parent and Views keeps above it). This is what CEF does itself for `SetAsChild` on Windows
(`chrome_child_window.cc`: one Views widget per child browser, `params.parent_widget`), done by Veyra on macOS where
CEF refuses it (`browser_host_create.cc` forces Alloy for a `parent_view`, issue #3294; `GetParentWidget` is null on
Mac). Code: `app/core/tab_browser.{h,cc}` (creation), `app/platform/mac/tab_host_mac.mm` ("own tab windows": kept
over the tab container, rounded corners, no shadow, not in the Window menu, hover, keys, re-hidden / re-attached
when Chromium orders them itself), `platform::TabsAreOwnWindows()` (`ChromeTabsChosen()`). Without the switch tabs are the Alloy tabs in the
container view, as up to 0.3.8.

Spike: `tools/spikes/mac_chrome_tabs/` (standalone cefsimple-based app, `setup.sh`, CDP driver `driver.mjs`; NSEvents
posted to the app's own queue only). Screen unlocked during all runs.

| Candidate | Result | Details |
|---|---|---|
| (a) own frameless Chrome-style CefWindow per tab, child window of the browser window | **23/24 pass, chosen** | Chrome style; click + typing into the page; the main window keeps its key look while the tab window is key; sidebar takes and gives back the keys; follows move/resize/minimize/restore/full screen; Chrome permission bubble (a child window of the tab window), print preview (`chrome://print`), PDF viewer (`mhjfbmdgcfjbbpaeojofohoefgiehjai`), `chrome://extensions`, unpacked MV3 extension registered and running; quits cleanly. Fail: hover while the sidebar has the keys (Chromium ignores mouse moves unless its window is key or main) — fixed in Veyra by the existing `shouldIgnoreMouseEvent:` swizzle. The first click into the page was swallowed until `AcceptsFirstMouse` returned `STATE_ENABLED`; a child window misplaced after deminiaturize is moved back. |
| (b) parentless Chrome-style browser, its NSView reparented into the container | rejected (12/18) | With the source window shown, clicks hit it; ordered out, the page reports `visibilityState` "hidden", input fails and its permission bubble is invisible (no parent). |
| (c) other CEF 158 hostings | nothing new | Overlay views resolve to the host window's `CefWidget` (same one-Chrome-BrowserView-per-window limit, `browser_view_impl.cc` "Cannot add multiple Chrome style BrowserViews"); A1 (swap) was already rejected above. |
| Alloy reference (spike) | 4/13 | Alloy style, PDF viewer only; no bubble, no print preview, no `chrome://extensions`, extension not registered. |

Memory, 10 tabs (RSS of the process tree): spike 1943 MB own windows vs 1898 MB Alloy (+~4.5 MB per tab); Veyra
(`tests/window/mac_chrome_tabs_e2e_mac.sh`, 10 tabs + the first, 18 processes each): 2211 vs 2149 MB, 2231 vs 2161 MB, 1912 vs 1936 MB, 2214 vs 2182 MB (Chrome style vs `--veyra-alloy-tabs`, four runs): the same within noise.

Veyra results (`tests/window/mac_chrome_tabs_e2e_mac.sh`, Veyra's own test hooks, posted NSEvents, CDP on a test
port): 26/26 in three runs on the final build with the app not in front (the key/hover checks then skip as INFO); with the app in front, run 1 passed every input check (typing, key look, hover, click back) and a later run lost the first click into the page (see KNOWN_GAPS #14). Full Mac suite (`tools/test/run_all_mac.sh`, screen locked at the start) against the same day's Alloy baseline: equal or better everywhere except page full screen in a normal window (fullscreen, layout, clipguard: open, KNOWN_GAPS #14) and tabsplus's two-tab drag; FedCM now works with Chrome-style tabs (`tests/stability/fedcm_e2e_mac.sh`: the request reaches the identity provider, no crash; still blocked for Alloy tabs).

Follow-up (2026-12-14, evening; the Mac screen stayed locked throughout, so Veyra could never become the active app):
page full screen in a normal window was the blocker. Chromium makes the browser's own window full screen for a page
(`BrowserView::ProcessFullscreen` on the tab window's widget, then a posted `-toggleFullScreen:`), which AppKit refuses
for a child window, and Chromium gave the page's full screen up. The tab windows now answer that toggle themselves
(`KeepTabWindowsOutOfFullScreen`: AppKit's will/did delegate calls, the window stays where it is) while Veyra takes the
browser window to full screen as for Alloy tabs; not seen working yet, since with the screen locked no window can
enter full screen at all (`fullscreen_e2e_mac.sh`: even the system full screen case fails). So **Alloy stays the
default and Chrome-style tabs are an opt-in, `--veyra-chrome-tabs`** (release builds too). With the opt-in:
`mac_chrome_tabs_e2e_mac.sh` 26/26 (memory 2213 vs 2183 MB), `fedcm_e2e_mac.sh` 11/11, `tabsplus` 10/10 after main's
`tabDrag.ts` lazy-module fix (the two-tab drag failure was that race). Default (Alloy) full Mac suite: 40 of 43 suites
pass; clipguard and fullscreen need the app in front, wheel fails the same 2 trackpad checks as main.

Learned on the way: Chromium shows a background tab's hidden window by itself when that tab asks for a permission,
without attaching it to the parent (it appeared over the active page and did not follow the window); the platform now
hides it again and re-attaches shown ones (`ReconcileOwnWindow`). Child windows lose their `parentWindow` while
ordered out (Views re-attaches them on show). Not checked by a test (human checks): Mission Control / Spaces with
several windows (child windows have the Transient collection behavior, hidden in Mission Control's window list),
a real trackpad (scroll, pinch, swipe back), a real camera/microphone prompt, a Chrome Web Store install, IME.

## Consequences

- Chrome style brings Chrome background services; each must be disabled or listed in `docs/NETWORK_ENDPOINTS.md` (PRIV-002/004).
- If ARC-021 shows duplicate history/bookmark storage that cannot be disabled, Veyra may need to treat Chromium's store as write-only noise and exclude it from sync and "Clear browsing data" semantics must cover both — record the outcome here.
- If EXT-003 cannot be satisfied with a hidden Chrome toolbar, the documented fallback (e.g., a minimal extensions menu using whatever CEF exposes) is recorded here and in `docs/KNOWN_GAPS.md`.
- Re-verify the checklist on every CEF major upgrade (UPD-011).
