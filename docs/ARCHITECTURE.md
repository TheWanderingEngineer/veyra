# Veyra Architecture (living overview)

Short orientation for contributors. Requirements: [`requirements.md`](../requirements.md) (Sections 5â€“6). Decisions: [`docs/adr/`](adr/README.md). Status: [`docs/STATUS.md`](STATUS.md). Last updated 2026-11-21 (Phase 1 start â€” nothing below is implemented yet; it describes the target and the Phase 1 prototype).

## Process model

Veyra is a C++20 application embedding Chromium via **CEF** (pinned `158.0.3+g8c29be2+chromium-158.0.8127.18`, standard binary distributions `windows64` / `macosarm64`). Chromium's multi-process model is preserved unchanged (ARC-002, SEC-001, SEC-002):

| Process | Runs | Trust |
|---|---|---|
| **Browser process** | Veyra app core, services, CEF client handlers, CEF Views windows, platform layer | Trusted |
| **UI renderer** | `veyra://ui/â€¦` internal WebUI (if ADR-0001 keeps WebUI); target one per profile | Semi-trusted: Veyra code, but its messages are validated like any renderer's (SEC-009) |
| **Web renderers** | Web pages, sandboxed, site-per-process | Untrusted |
| **GPU, network service, utility** (audio, storage, â€¦) | Chromium services, sandboxed where Chromium sandboxes them | Chromium-managed |
| **Extension processes** | MV3 extensions (Chrome style, ADR-0002) | Untrusted |

On macOS the helper processes are the standard CEF helper app bundles inside `Veyra.app`. Veyra's own HTTP (sync, updates, AI, filter lists) runs in the browser process but goes through Chromium's network service (ARC-007).

## Window layout (ADR-0002, Windows implemented)

```
â”Œâ”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€ Veyra window (CEF Views, Alloy) â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”
â”‚ â”Œâ”€â”€ sidebar: Alloy BrowserView â”€â”€â”€â”€â”€â”€â”€â” â”Œâ”€â”€ tab area: empty CefPanel (placeholder) â”€â”€â”€â”€â”€â”€â”€â”€â”€â” â”‚
â”‚ â”‚ veyra://ui/index.html               â”‚ â”‚ â”Œâ”€â”€ native TabContainer (Win32 child HWND) â”€â”€â”€â”€â”€â” â”‚ â”‚
â”‚ â”‚  [â†] [â†’] [âŸ³]                        â”‚ â”‚ â”‚ Chrome-style browser per tab, each a native   â”‚ â”‚ â”‚
â”‚ â”‚  [ address field              ]     â”‚ â”‚ â”‚ child window (CreateBrowser + SetAsChild);    â”‚ â”‚ â”‚
â”‚ â”‚  â–¸ Tab 1 (active)                   â”‚ â”‚ â”‚ only the active tab's window is shown         â”‚ â”‚ â”‚
â”‚ â”‚  â–¸ Tab 2                            â”‚ â”‚ â””â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”˜ â”‚ â”‚
â”‚ â”‚  [+ new tab]                        â”‚ â”‚  container follows the panel's bounds (DIPâ†’px)     â”‚ â”‚
â”‚ â””â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”˜ â””â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”˜ â”‚
â””â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”˜
        â–²  window.cefQuery(JSON)                â–² CefClient handlers (VeyraWindow)
        â””â”€â”€â”€â”€â”€â”€â”€â”€ CefMessageRouter â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”´â”€â”€â–º browser process
```

- Why native child windows: CEF allows only one Chrome-style *BrowserView* per window, but Chrome style is what brings extensions, the Chrome PDF viewer, permission bubbles and print preview (ADR-0002).
- Code: `app/core/veyra_window.cc` (tab model, lifecycle, bridge), `app/platform/tab_host.h` + `app/platform/win/tab_host_win.cc` (container, show/hide, resize, destroy). macOS (`app/platform/mac/tab_host_mac.mm`): the container is an `NSView` over the tab area and tabs are CEF browsers inside it, but CEF makes every browser with a native parent view **Alloy** style, so macOS tabs are Alloy tabs (`platform::TabWindowsCanBeChromeStyle()`; `docs/MAC_BUILD.md`, KNOWN_GAPS #14).
- Tab browsers are created one at a time (OnAfterCreated is matched to the requesting tab); closing one tab destroys its own native window (returning false from DoClose would close the whole window); a window close re-requests itself from OnBeforeClose because asynchronously closing tabs (e.g. PDF) don't re-trigger CanClose.
- **Extensions (EXT-003):** `app/core/extension_registry.cc` reads installed extensions from the profile (`Secure Preferences` + manifests, on a file thread); the sidebar shows them under the address field; `app/core/extension_popup.cc` shows an action popup in its own frameless Chrome-style window (one Chrome-style BrowserView per window is allowed), owned by the browser window and placed next to the clicked button (the sidebar sends the button rect with `extensions.open`; the native side pushes `extensions.popup` {id, open} so the button shows pressed). The window follows the page's preferred size (CEF auto-resize, Chrome's 25x25..800x600) and stays a single pixel until the page has loaded and reported its size (Chromium sizes only pages it considers visible, so the window is never hidden or transparent before that), then fades in; its rounded corners, theme border and shadow come from `app/platform/popup_window.h` (Windows: DWM attributes + a click-through shadow window). `--veyra-extpopup-test` (`tests/extensions/extension_popup_e2e.ps1`) checks it with the unpacked fixture extension. Browsers Chromium opens by itself (e.g. `chrome.tabs.create`) are adopted as Veyra tabs (`AdoptingClient` in `veyra_app.cc`).
- **Profiles (PRF-001..003, ADR-0011):** `app/core/profile_hub.{h,cc}` keeps one `BrowserProfile` per profile of the process-wide list (`app/services/profiles/`, `<root>/Veyra/profiles.db`). A profile is loaded when its first window opens: its own `CefRequestContext` (the global one for Default, `<root>/Profile-<slug>` for the others), its own prefs store and its own `FeatureRegistry` (one instance of every feature) with a `FeatureHost` scoped to its windows; it is unloaded (features shut down, context released) when its last window closes. Every `VeyraWindow` belongs to one profile; tabs, extension popups and adopted stray browsers use that profile's context. Private windows stay off-the-record of the global context and use the opening profile's features. `profiles.*` bridge commands are handled by the core (`docs/bridge/profiles.md`); the optional startup picker (`app/core/profile_picker.cc`) shows `veyra://profiles/`. `--veyra-profile=<name or dir>` opens a given profile; `--veyra-profile-test` checks isolation end to end.
- **Commands, shortcuts and the command palette (ARC-006, KEY-001, KEY-003, TAB-009):** one registry per window
  (`app/services/commands/`, CEF-free, unit tested) holds every user action: the window's own commands (the table in
  `VeyraWindow::WindowCommands()`, `app/core/veyra_window_commands.cc`) plus every feature's `Feature::Commands()`
  (ids prefixed with the feature's name; window commands win a shortcut conflict). Each command has an id, title,
  category, palette keywords and default shortcuts per platform (`Mod` = Ctrl on Windows, Cmd on macOS).
  `OnPreKeyEvent` matches the key against the registry and runs the command before the page sees it; commands marked
  `page_first` (find, print, zoom, Esc to leave full screen) let the page handle the key first and run from
  `OnKeyEvent` when it did not, like Chrome's non-reserved accelerators. The sidebar's main menu runs commands by id
  (`commands.run`) and opens the palette (`palette.open`). The palette (`app/core/palette_window.cc`,
  `veyra://palette/`, bridge `docs/bridge/palette.md`) is a frameless Alloy window owned by, and centred near the top
  of, the browser window that opened it: tabs are native child windows, so an overlay inside the sidebar could not
  cover the page. It closes on Esc, on focus loss and after running something, and everything it runs acts in its
  opener. The page exists only in that window (tabs refuse `veyra://palette/`, `IsOverlayOnlyPage`). Ranking happens
  in the page (`ui/src/lib/fuzzy.ts`, tested by `npm test`); recently run commands are kept per profile in the prefs
  (`palette.recentCommands`, never written from private windows). `--veyra-palette-test` checks registry conflicts on
  both platforms, key routing, the palette and tab search end to end.
- **Sleeping tabs (MEM-001..004):** the memory feature (`app/features/memory/`, per profile) decides when a background
  tab sleeps: after a timeout chosen by installed RAM or the user, earlier under OS memory pressure
  (`app/platform/memory_pressure.h`: Windows low-memory notification / macOS dispatch source, event-driven), never
  for exempt tabs; the rules are CEF-free in `app/core/tabs/tab_sleep.h`. The window does the work
  (`FeatureHost::SleepTab`, `app/core/veyra_window_memory.cc`): a page check over the DevTools protocol in an
  isolated world (media, live streams, edited forms, beforeunload, scroll), then the browser closes and the tab
  becomes the same placeholder as a lazily restored tab (MEM-006), which reloads on activation and scrolls back.
  Discarding was chosen over Chromium's freezing by measurement (`docs/PERF_REFERENCE.md`); history is lost
  (`docs/KNOWN_GAPS.md` #9). Bridge: `docs/bridge/memory.md`; tests: `tests/memory/`.
- **Window chrome (WIN-002/003/004, VT-002, OSW-001; ADR-0012):** no OS title bar. The window layout is
  `sidebar | (title strip / tab area)`: a 32 DIP title strip above the page (page title, drag area, minimize /
  maximize / close as Views label buttons with drawn glyphs) is Veyra's caption; on Windows the native frame stays
  (Windows 11 corners, shadow, resize borders, Aero Snap) and `app/platform/win/window_frame_win.cc` subclasses the
  HWND: `WM_NCCALCSIZE` removes the caption, `WM_NCHITTEST` answers `HTCAPTION` for the strip and the sidebar's
  `-webkit-app-region: drag` regions, `HTMINBUTTON` / `HTMAXBUTTON` (Snap Layouts) / `HTCLOSE` for the buttons and
  `HTTOP*` for the top band; non-client button clicks run `window.minimize` / `window.maximize` / `window.close`.
  macOS (`app/platform/mac/window_frame_mac.mm`): frameless with the traffic lights in a 44 DIP titlebar, centered on the sidebar's top row; an `NSEvent` monitor sends presses on the same drag areas (`FrameHitTest`) to `performWindowDragWithEvent:` and runs the user's title-bar double-click action; the sidebar's nav row becomes two rows (`ui/src/styles/mac.css`). The strip's colors come from the sidebar (`frame.colors`, live with
  the theme, private and profile tints). Placement: every normal window reports its normal bounds and
  maximized/full-screen state (`Feature::OnWindowPlacementChanged`); the session saves it (schema v3) and restored
  windows reopen there; new windows cascade from the last active window, else open where the profile's last window
  closed (`window.lastPlacement` pref); bounds off every monitor are moved onto one (`window::FitOnScreen`). The
  tab panel (sidebar) is resizable (200–480 DIP, right-edge handle), collapsible to a 52 DIP icon rail and can peek
  over the page while collapsed (hover if enabled, or the address field focused) without resizing the page: the tab
  window is shifted under the sidebar instead (`SetTabWindowVisible` x offset). Width, collapsed and expand-on-hover
  are per-profile prefs (`window.sidebar*`). Ctrl+Shift+E still hides the whole sidebar; Ctrl+Shift+, collapses /
  expands it (`tabPanel.toggle`). All geometry for native windows is client-relative pixels at the window's own
  scale (PLT-007). CEF-free math: `app/core/window_layout.{h,cc}`; the rest: `app/core/veyra_window_frame.cc`;
  `--veyra-window-test` + `tests/window/window_e2e.ps1` check it end to end. Page (HTML element) full screen
  (`CefDisplayHandler::OnFullscreenModeChange`, WIN-005): the window goes full screen on its monitor with the sidebar,
  strip, bookmarks and notice bars hidden; Esc, F11, another tab or the address field leave it and the window state
  comes back. Chromium takes a Chrome-style tab's own window "full screen" as if it were top-level (monitor rectangle
  on entry, its old screen rectangle on exit, both read as container coordinates), so the window puts the tab window
  back in place after every change (`RelayoutTabWindowsSoon`). While minimized the tab area is not laid out (Views
  gives it 0 x 0): the page keeps its size. `--veyra-fullscreen-test` (run by `window_e2e.ps1`) checks both.
- **Page basics (CTX-001/002, DND-001/002, UI-032):** tabs show Chromium's own native context menu, JavaScript
  dialogs (tab-modal, inside the tab), file choosers, spell checking (Windows Spell Checking API) and drop handling.
  Because tabs are CEF browsers in native child windows rather than tabs of a Chrome window, Veyra edits the menu
  (`app/core/page_basics.{h,cc}`, CEF-free: Google / Chrome-UI items out, engine search, view source, "Open link in
  profile") and routes every link Chromium would open elsewhere (`OnOpenURLFromTab`: new tab, new window, private
  window) to a Veyra window of the right kind — without it Chromium opened stray Chrome windows. Links and files dropped
  onto the sidebar open tabs natively, plain text through `ui/src/lib/sidebarBasics.ts` (lazy). "Block dialogs from
  this page" (page menu, `page.toggleDialogs`) suppresses a page's dialogs while the tab stays on its origin. Glue:
  `app/core/veyra_window_page.cc`; `--veyra-basics-test` + `tests/basics/basics_e2e.ps1` check it end to end.
- **Hidden helper browsers (AMB-006):** a feature may own a browser that is no tab. The ambient player's YouTube
  sources play in one (`app/features/ambient/youtube_host.{h,cc}`): Alloy style, a native child of a window that is
  never shown (`youtube_host_window.cc` on Windows, `youtube_host_window_mac.mm` on macOS), its own in-memory request context, every popup / navigation / download / permission refused. Two core
  hooks serve such browsers: `FeatureHost::RequestHandlers()` (the profile's chained resource request handlers, so
  Shields and the referrer cap apply to it as to tabs) and `BackgroundBrowserOpened/Closed` (`app/core/veyra_app.h`:
  the app quits only after it has closed, with a 4 s limit). Details: `docs/bridge/ambient.md`.
- **UI sound effects (SFX-001..006):** off by default. The sounds feature (`app/features/sounds/`, per profile)
  hears tab events, `FeatureHost::Cue` from other features (`download`, `error`, `bookmark`; every feature gets
  `Feature::OnCue`) and the sidebar's `sounds.play` (clicks, menus via `ui/src/lib/dismiss.ts`, error toasts), decides
  and rate limits them on the UI thread (CEF-free `core/sfx_model`, `core/sfx_gate`) and synthesizes them natively
  (`core/sfx_synth`, the ambient player's DSP blocks) on an audio thread with its own low-latency WASAPI stream and
  audio session (`core/sfx_player`, `core/sfx_output_*`), separate from the ambient player's. On macOS both players
  use a CoreAudio AUHAL output unit through `app/services/audio/coreaudio_output.h` (a lock-free ring between the
  player's thread and the device callback, `app/services/audio/stereo_ring.h`). Details:
  `docs/bridge/sounds.md`; tests: `tests/unit/sounds_*`, `tests/sounds/sounds_e2e.ps1`.
- `--veyra-alloy-tabs` switches tabs to Alloy style (test builds only; permission requests are then auto-denied).
- macOS tabs are Alloy style by default; with `--veyra-chrome-tabs` (release builds too, opt-in until the hand checks) they are Chrome style in their own windows: a frameless Chrome-style `CefWindow` with one `BrowserView` per tab, an `NSWindow` child window of the browser window kept over the tab container (`app/core/tab_browser.h`, `platform::TabsAreOwnWindows()`, ADR-0002 "macOS"); CEF refuses Chrome style for a browser with a native parent view on macOS.
- **Test code (SEC-003, audit F7):** the self-tests (`*_selftest.cc`), the loopback fixture server (`app/core/test_fixtures.cc`), synthetic input (`app/platform/*/page_test_*`, `WindowFrame::*ForTest`) and every `--veyra-*-test` / test helper switch are compiled only with `VEYRA_TEST_HOOKS` (`win-x64-dev`, `*-debug`); release builds contain none of them (`tests/security/check_test_code.ps1`).
- `--veyra-self-test` (test builds) runs a scripted open/switch/close/resize, DevTools/zoom, error page (UI-040) and crashed-tab, then quit sequence and logs `SELFTEST â€¦ PASS|FAIL` lines.
- Vertical tabs on the **left** (VT-001); right-side tool panels (SB-010) come later.
- **Bridge:** CEF message router (`window.cefQuery` â†” `CefMessageRouterBrowserSide`) carrying versioned JSON messages, e.g. `{"v":1,"type":"tab.activate","id":â€¦}`. The browser process validates origin (`veyra://ui` main frame), type, size and profile before acting (ARC-005, SEC-009); results/events flow back to the UI.
- Web content can never reach the bridge or draw over the sidebar (ARC-003, SEC-006).
- Whether the WebUI sidebar survives depends on the **PERF-013** measurement (â‰¤ 80 MB first window, â‰¤ 15 MB per extra window) â€” ADR-0001. Fallback: the same layout with native CEF Views controls.

## Module map (requirements 6.3)

| Path | Contents |
|---|---|
| `app/core/` | AppController, WindowManager, TabModel, ProfileManager, CommandRegistry (ARC-006), SessionService, SettingsService |
| `app/services/` | bookmarks, history, downloads, reading_list, shields, sync_client, ai, translate, updater, passwords, themes, permissions â€” behind interfaces, testable without CEF (ARC-011) |
| `app/services/shields/` (+ `rust/`), `app/features/shields/` | Shields (ADR-0005, as built): CEF-free engine service over Brave's adblock-rust (Rust crate with a C ABI, built by `cmake/Rust.cmake`), list catalog / preprocessor / update policy; the `shields` feature (request handler, cosmetic injection, list updater, per-site settings, bridge `docs/bridge/shields.md`) |
| `app/features/safebrowsing/` | Dangerous-site warnings from local lists (SAFE-001..003, ADR-0016): CEF-free list parser and matcher (`core/safe_lists.h`), the process-wide list service (download with Shields' `list_download.h`, 12 h updates), the feature that cancels listed navigations (`InterceptMainFrameNavigation`, asked before HTTPS-only; frames in `OnNavigationStarting`) and shows `veyra://dangerous/` (served from the error page bundle); bridge `docs/bridge/safebrowsing.md` |
| `resources/shields/` | Bundled filter-list snapshot (`lists/*.txt`, `snapshot.json`), copied next to the binaries (`<exe dir>/resources/shields`, macOS `Contents/Resources/shields`) |
| `app/ui_host/` | CEF Views windows, browser views, UI bridge (message router handlers) |
| `app/platform/win/`, `app/platform/mac/` | OS-specific code behind interfaces with stubs (PLT-008); Objective-C++ only in `mac/` (BLD-001). `platform/linux/` later (PLT-010) |
| `app/resources/` | Icons (generated from `branding/`, THM-012), packed UI bundle, default filter-list snapshot |
| `ui/` | Internal WebUI source (TypeScript + Vite; framework per ADR-0007) â€” only if ADR-0001 = WebUI |
| `server/veyra-sync/` | Go + SQLite sync server, Dockerfile, `docker-compose.yml`, reference client and test vectors (ADR-0003, `docs/SYNC_PROTOCOL.md`); deployed on the mini PC since 2026-11-26 |
| `server/veyra-feed/` | nginx config of the update feed on the mini PC (ADR-0004) |
| `proto/` | Protobuf schemas shared by client and server (`veyra/sync/v1` since 2026-11-26) |
| `tests/` | `unit/`, `integration/`, `e2e/` (Playwright), `privacy/`, `security/`, `perf/`, `sync-sim/` |
| `tools/` | Fetch CEF (pinned + SHA-256), package, sign, release scripts |
| `cmake/` | CMake modules, `cef_version.cmake` (BLD-004) |
| `docs/` | ADRs, STATUS, ARCHITECTURE, THREAT_MODEL, KNOWN_GAPS, NETWORK_ENDPOINTS, PERF_REFERENCE |

Build: CMake â‰¥ 3.28 + Ninja with presets `win-x64-{debug,release}`, `mac-arm64-{debug,release,dev}` + `asan` variants (BLD-002). macOS setup and state: `docs/MAC_BUILD.md`. Windows dev toolchain: VS Build Tools 2026 (MSVC 14.51) with bundled CMake/Ninja; Node 20 (WebUI build only); Python 3.13 (tooling). C++ dependencies per ADR-0009 (vcpkg manifest mode recommended).

## Data locations (requirements 5.4)

| Data | Storage | Windows | macOS |
|---|---|---|---|
| Cookies, cache, IndexedDB, localStorage, service workers, permissions | Chromium-managed | `%LOCALAPPDATA%\Veyra\User Data\<Profile>` | `~/Library/Application Support/Veyra/<Profile>` (caches: `~/Library/Caches/Veyra/<Profile>`) |
| Bookmarks, history, downloads list, reading list, sessions, settings, sync metadata, AI chat history | Veyra SQLite, WAL, one DB per domain per profile (ARC-020) | profile directory | profile directory |
| Secrets (sync keys, AI API keys, vault key) | OS keystore (ARC-022, `app/services/crypto/crypto.h`); the password vault key is the item `passwords.vault.<profile dir>` (deleted with the profile, PRF-007) | DPAPI files under `<User Data>\Keystore` | Keychain |
| Saved passwords (PWD-002/003) | `<profile>/Veyra/passwords.db` (SQLite on a DbWorker): origin, username, timestamps in clear columns; password, notes and previous passwords sealed with XChaCha20-Poly1305 under the vault key (AAD = entry ID, field, origin, username); tombstones 90 days; "never save" sites (`app/features/passwords/core/vault_store.h`). Chromium's own "Login Data" stays empty (its manager is switched off) | profile directory | profile directory |
| Sync account and sync state (account/device IDs, server, username, epoch, HLC; per collection last/max seen seq; per record version and hash; outbox; profile switches; recent sync log) | One SQLite file per install (one account per install, SYNC_ACCOUNTS_SPEC A), `app/features/sync/core/sync_store.h`; per-profile state keyed by profile directory and wire collection `<type>_<sync id>` | `<User Data>\Veyra\sync.db` | `<base dir>/Veyra/sync.db` |
| Sync keys (device Ed25519 + X25519 secret keys, ARK with its epoch, vault key, a not yet confirmed recovery key) | OS keystore via `app/services/crypto/crypto.h` (items `sync.device-sign`, `sync.device-box`, `sync.ark`, `sync.vault`, `sync.recovery-pending`); deleted on sign out / removal | DPAPI-protected files (current user, entropy bound to the item name) `<User Data>\Keystore\item-<name>.dpapi` | Keychain generic passwords, service "Veyra", this device only |
| Collection adapter state (merged records, local shadows) | Per profile, owned by `app/features/sync/collections` | profile directory | profile directory |
| Logs, crash dumps | Rotated local files (REL-007, SES-010) | `%LOCALAPPDATA%\Veyra\Logs`, `â€¦\Veyra\Crashpad` | under `~/Library/â€¦/Veyra/Logs`, `â€¦/Veyra/Crashpad` (exact base dir TBD in Phase 1) |
| Private windows | In-memory request context, nothing on disk (ARC-008, INC-001) | â€” | â€” |
| Shields engine cache and downloaded filter lists | Process-wide, shared by every profile (SHLD-008) | `<User Data>\Shields\` (`engine-*.dat`, `lists\`, `state.tsv`) | `<base dir>/Shields/` |
| App install | Per-user, no admin (PLT-006) | `%LOCALAPPDATA%\â€¦\Veyra` (exact path per ADR-0004) | `/Applications/Veyra.app` or `~/Applications` |

Each profile has its own `CefRequestContext` (ARC-008): the Default profile is the global context in `<root>/Default`, other profiles live in `<root>/Profile-<slug>`, and the profile list is `<root>/Veyra/profiles.db` (ADR-0011). Sync server data lives on a named Docker volume on the mini PC (SRV-002), reachable only over Tailscale (SRV-003); the signed update feed is served from the same box (UPD-005).
