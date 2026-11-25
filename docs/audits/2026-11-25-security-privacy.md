# Security and privacy audit, 2026-11-25 (Phase 2 rounds 6-9, local CEF build)

Scope: what changed since about 2026-11-20 (tab speaker media watch and the `veyra.audio` process message,
ambient sounds, Matte/Glossy, new tab scenes and the custom wallpaper upload, the Settings redesign, extension
popups, pinned-tab menus, favorites, autoplay policy, GPU crash handling, toasts), today's engine change (locally
built CEF with proprietary codecs, `VEYRA_CEF_ROOT` in `cmake/FetchCEF.cmake`), the locale pack rewriter
(`tools/brand_paks.cc`, `app/services/branding/`), and the merged sidebar menu / Back-Forward history menu /
recently-closed removal change (main `5838539`: `app/core/veyra_window_nav.cc`, `app/core/tabs/nav_history.*`,
`app/platform/win/window_frame_win.cc`, `app/features/session/`).

Builds: `win-x64-dev` (test hooks on) and `win-x64-release` (test hooks off, `-DVEYRA_CRASH_REPORTS=OFF`), both on
the local CEF `158.0.3+g8c29be2+chromium-158.0.8127.18` in `E:\cef`, Windows 11 x64. Every run used a fresh
`--veyra-user-data-dir`. macOS was not compiled.

Severity: **High** (exploitable by a web page or extension for code execution / data theft), **Medium**
(privacy or security weakening reachable from the web, or a supply-chain gap), **Low** (needs local access or an
unusual setup, or defence in depth), **Info** (checked, nothing to change). Status: **fixed** (in this branch, with
a test), **open** (proposal below), **ok** (not an issue).

## Findings

| ID | Severity | Area | Finding | Status | Fix / proposal |
|---|---|---|---|---|---|
| F1 | Medium | Build / engine (B9) | The local CEF build (ADR-0006) is accepted by its version string only: `cmake/FetchCEF.cmake` checks `include/cef_version.h`, not the binaries and not the GN args; the environment variable `VEYRA_CEF_ROOT` silently switches the engine of any configure (also the release preset). A Debug, DCHECK or differently configured build, or a tampered folder, would be shipped without notice | open | A committed manifest (e.g. `cmake/cef_local_build.cmake`): SHA-256 of `libcef.dll`, `chrome_elf.dll`, `icudtl.dat` and of the `args.gn` text, checked at configure time; ignore the environment variable for `*-release` presets unless `-DVEYRA_CEF_ROOT` is given; print the libcef hash in the build log. THREAT_MODEL R15 |
| F2 | Medium | `veyra://` scheme (B2, PRIV) | Any web page could load `veyra://` resources as subresources: `<link rel=stylesheet href="veyra://newtab/glossy.css">` (now `finish.css`) and the sidebar bundle's CSS and JS (`veyra://ui/assets/index-*.css/js`) loaded (`onload` fired; probe page on 127.0.0.1). Every site could tell that the visitor uses Veyra and which build (hashed asset names): a cross-site fingerprint. The threat model said "isolated", but the scheme was only standard + secure | **fixed** | A tab's `veyra://` request that is not a document (main/sub frame) and whose initiator is not a `veyra://` origin is cancelled (`BlockForeignInternalLoad` in `VeyraWindow::GetResourceRequestHandler`, rule `IsForeignInternalSubresource` in `app/core/internal_pages.cc`, unit test `InternalPages.ForeignSubresourcesAreRefused`). `CEF_SCHEME_OPTION_DISPLAY_ISOLATED` (Chromium's choice for `chrome://`) was tried first and rejected: the error pages are reached by `location.replace()` from Chromium's error document, which it refuses (4 error-page self-test steps failed). Test: `tests/security/scheme_isolation_e2e.ps1` (before: FAIL, glossy/uicss/uijs = load; after: PASS, all refused, no `cefQuery`, the page's own CSS loads, `location.href = 'veyra://settings/'` refused). Not covered: extension popups' subresources (an extension knows the browser anyway) |
| F3 | Low | Extension popups (B3) | `ExtensionPopup` had no `OnBeforeBrowse`: an extension popup could navigate itself to `veyra://settings/` (shown inside the popup; its bridge would not answer: popups have no message router) | **fixed** | `ExtensionPopup::OnBeforeBrowse` refuses every `veyra://` URL (browser side, holds for a compromised extension renderer); `tests/extensions/extension_popup_e2e.ps1` still passes |
| F4 | Low | Logs / binaries (REL-007) | Every Veyra `LOG` line and the shipped `veyra.dll` contained the absolute source path of the build machine through `__FILE__`, e.g. `C:\Users\<developer>\Desktop\Veyra Browser\.claude\worktrees\...\app\core\veyra_window.cc` (the developer's Windows user name and folder layout in every user's `veyra_debug.log`) | **fixed** (C++), open (Rust) | `/d1trimfile:<source dir>\` for every target using `veyra_target_options` (`cmake/VeyraHardening.cmake`): `veyra.dll` now has `app\core\veyra_window.cc`. Left: adblock-rust's panic locations still contain `C:\Users\<developer>\.cargo\registry\...` (28 strings); proposal: `--remap-path-prefix` for `CARGO_HOME` and the crate dir via `cargo --config` in `cmake/Rust.cmake`. The CEF wrapper's `__FILE__` is the CEF folder (`E:\cef` here; `third_party\cef` with the prebuilt download) |
| F5 | Low | Extension popups / logs | Any extension popup could write lines into `veyra_debug.log` at WARNING (console messages starting `VEYRA_POPUP_TEST`) and grow an in-memory buffer without limit while its popup is open | **fixed** | Only with `--veyra-extpopup-test`, at most 4 KB per line (`app/core/extension_popup.cc`) |
| F6 | Low | Crash reports (SES-010, R14) | `resources/crash_reporter.cfg` said "Veyra also removes the upload URL environment variables at startup"; nothing did. Crashpad reads `CEF_CRASH_REPORTER_SERVER_URL` / `CHROME_CRASHPAD_SERVER_URL` before Veyra code runs | **fixed** (installed copies) | The launcher (`app/launcher/launcher_win.cc`, the installed `veyra.exe`) removes both before it starts the browser; comment and `docs/DIAGNOSTICS.md` corrected. A build-folder `veyra.exe` started directly still inherits them (no Veyra code runs before Crashpad). Not run end to end (needs an installed copy) |
| F7 | Low | Release builds (SEC-003) | Self-tests and test helpers are in release builds and run on a switch: loopback fixture server (`--veyra-test-fixtures`, `--veyra-self-test`...), the sidebar test's synthetic page clicks (`WindowFrame::PostPressForTest`, posts `WM_LBUTTONDOWN` to the page: real user activation), `--veyra-download-dir`, `--veyra-log-urls`, `--veyra-alloy-tabs`. Remote debugging is correctly compiled out (`VEYRA_TEST_HOOKS`), and Default Apps launches use `--single-argument`, so links and files cannot add switches | open | Build `*_selftest.cc`, `test_fixtures.cc` and the test switches only with `VEYRA_TEST_HOOKS` (or a new `VEYRA_SELF_TESTS`), so a release build has none of them. THREAT_MODEL R16 |
| F8 | Low | `nav.history` (merged branch) | The reply carries each entry's full URL (15 entries) with no length limit: a tab whose history holds large `data:` URLs (MBs each) sends MBs to the sidebar per menu open. Titles are already cut at 512 | fixed | URLs in the menu are cut to 8192 characters (`tabs::kNavMaxUrl`, the limit `nav.goToOffset` already had); the jump compares entries by the same cut URL (`tests/unit/nav_history_test.cc` LongUrlsAreCutAndStillJump) |
| F9 | Info | `nav.goToOffset` (merged branch) | One step: `GoBack`/`GoForward`; more: `history.go(N)` in the page's main world (a page may replace it; it can navigate itself anyway, no privilege gained; `N` is a validated integer; CEF's `ExecuteJavaScript` grants no user activation); DevTools `Page.navigateToHistoryEntry` only as fallback. The fallback attaches CEF's DevTools client to the tab for its lifetime, so Chromium's "page not responding" notice (SES-006) is off for that tab afterwards (documented in the file) | ok / note | Consider counting fallback uses (log) to see how often it happens; nothing to fix |
| F10 | Info | Outside-press hook (merged branch) | `WH_GETMESSAGE` hook on the UI thread only (`SetWindowsHookExW(..., nullptr, GetCurrentThreadId())`), installed only while a sidebar menu is open, reads mouse-press messages only, never keys, calls `CallNextHookEx` | ok | — |
| F11 | Info | `session.removeClosed` (merged branch) | Allowed from the sidebar and `veyra://newtab`, refused in private windows (the feature's private gate), id validated; removed entries kept in memory (8) for undo. Older copies stay in the session database's daily backups (`Backups/`, 7 days) until they rotate out | ok / note | Acceptable (a recently-closed list, not history); if removal is meant as "forget this page", also drop it from the backups like history deletion does |
| F12 | Info | Engine GN args (`E:\cef\...\out\Release_GN_x64\args.gn`) | `is_official_build=true`, `proprietary_codecs=true`, `ffmpeg_branding="Chrome"`, `symbol_level=1`, `disable_fieldtrial_testing_config=true`, `enable_background_mode=false`, `enable_downgrade_processing=false`; `enable_widevine`, `enable_cdm_host_verification`, `enable_cdm_storage_id`, `enable_rlz` and CEF's public `alternate_cdm_storage_id_key` are CEF's **required** args (`cef/tools/gn_args.py`), identical in the prebuilt CEF. No `dcheck_always_on`, no Google API keys, no sandbox or site-isolation change. RLZ pings only for branded (non-organic) installs and Widevine is downloaded only by the component updater, which Veyra disables (`--disable-component-update`); the NetLogs below show neither | ok | — |
| F13 | Info | Network (PRIV-003) | Release build on the local CEF, fresh profile: new tab page 180 s idle: no host contacted. Wikipedia and GitHub runs (150 s each): only the sites' own hosts. Details in `docs/NETWORK_ENDPOINTS.md` (2026-11-25 captures) | ok | — |
| F14 | Info | Bridge origin checks (B2) | Renderer: `cefQuery` only in main frames on `veyra://ui/` or a known internal page (`IsBridgeUrl`). Browser (`VeyraWindow::OnQuery`): sidebar main frame on `veyra://ui/` = full access; a tab's main frame on a known internal page = that page's allow-list (`AllowCommandFromPage` of each feature, `ProfileHub::AllowCommandFromPage`), overlay-only pages refused in tabs; 64 KB limit, JSON object, `v:1`, typed args. Palette and profile picker answer only their own page. Extension popups and adopted stray browsers have no router. Every feature list reviewed (ambient, bookmarks, downloads, history, newtab, privacy, reliability, search, session, settings, shields): settings-only or page-specific, private windows refused where they would write the profile | ok | — |
| F15 | Info | `veyra.audio` (B1) | Browser side: only from `PID_RENDERER`, exactly one bool, frame id taken from the browser's own `CefFrame`, at most 64 frames / 128-char ids per tab (`tabs::TabAudioReports`), unknown browsers ignored. A compromised renderer can only show a speaker on its own tab, keep that tab from sleeping and duck ambient sound. The renderer watch uses captured originals in the main world, so pages cannot fake it | ok | — |
| F16 | Info | Wallpaper upload (NTP-003) | No file path at all: the page sends base64 chunks (`newtab.setWallpaper`), validated token/part/size (48 K chars per chunk, 96 parts, 3 MB decoded), the type taken from the file signature (JPEG/PNG/WebP), re-validated when read back, stored in `newtab.db` with bound parameters, refused in private windows; served back as a `data:` URL (CSP `img-src 'self' data:`) | ok | — |
| F17 | Info | Other file inputs | `reliability.restore` (database name must be `[A-Za-z0-9_-]{1,61}.db`, joined to the profile folder, so no separators or `..`; backup name parsed and matched against the listed backups), `reliability.openFolder` (fixed names), downloads open/show (paths from the download records, dangerous files need `confirmDangerous`), Shields import/export (text, no paths): no path from a page reaches the filesystem | ok | — |
| F18 | Info | `veyra://` responses | CSP `default-src 'self'; script-src 'self'; style-src 'self'; img-src 'self' data:; connect-src 'none'; object-src 'none'; base-uri 'none'; frame-ancestors 'none'; form-action 'none'`, `X-Content-Type-Options: nosniff`, `Cache-Control: no-store`, exact MIME types; paths limited to `[A-Za-z0-9._/-]`, no `..`, per-host files only (`InternalPageFile`); only static bundle files plus the private/glossy markers are served, no data. UI renders page-derived strings as text (no `{@html}`; the two `innerHTML` uses are constants) | ok | — |
| F19 | Info | SQLite | Every statement uses bound parameters; the string concatenations found (`history_store.cc` frecency, `INDEXED BY`, `bookmark_store.cc` search `WHERE`) join compile-time constants only | ok | — |
| F20 | Info | Remote debugging / test hooks | Chromium's `--remote-debugging-*` switches are stripped in every build; `--veyra-test-remote-debugging-port` exists only with `VEYRA_TEST_HOOKS` and binds 127.0.0.1 with a loopback origin; release presets cannot enable test hooks (`scan_forbidden_switches.ps1`) | ok | — |
| F21 | Info | Locale pack rewriter | Build-time only, input is CEF's own packs; `ParsePak` checks header, table and alias bounds; compressed entries skipped; atomic write. Nothing at runtime | ok | — |
| F22 | Info | Private windows | `tests/privacy/selftest_offline.ps1` (private test: snapshot diff, token scan of every file, empty store in a new private window) on the fixed build: see "Tests". Ambient plays without writing; wallpaper, session, history, downloads refuse or skip private callers | ok | — |
| F23 | Info | Logs | New log lines since round 8 print ids, counts and fixed texts; URLs still go through `RedactUrl`; the only page-controlled text was F5 | ok | — |

## Open items for the owner

1. **F1 / R15**: pin the local CEF build (hash manifest + args check) and decide whether the environment variable
   may select the engine for release builds. Also R5: when to ship a prebuilt-CEF security build without codecs.
2. **F7 / R16**: compile self-tests and test switches out of release builds (a CMake switch and moving the
   `*_selftest.cc` files behind it; touches many files, so not done in this audit).
3. **F8**: cut URLs in `nav.history` replies (owner of the history menu change).
4. **F4 (Rust)**: `--remap-path-prefix` for the adblock-rust build.
5. The ambient YouTube player (in progress elsewhere) will be the first Veyra-initiated contact with a third party
   outside R1-R4: it needs a `docs/NETWORK_ENDPOINTS.md` row and allow-list entries, should start only on a user
   action (never at idle, never restored silently at startup), use a private window's own context there (no
   normal-profile cookies); if it is hosted in a `veyra://` page, keep `frame-src` limited to
   `https://www.youtube-nocookie.com` and do not give that frame the bridge.
6. Shutdown: in two of three NetLog runs the window did not close within the test script's wait after visiting
   a site (forced close; the NetLog was complete). Not a security issue; worth a look in the reliability work.

## Tests run (fixed `win-x64-dev` build merged with main `6c7653e`, unless noted)

- Unit tests (`veyra_unit_tests`, includes the new `InternalPages.ForeignSubresourcesAreRefused` and the
  `PrivateBrowsing.LocalStateKeys` additions): pass.
- `tests/security/scheme_isolation_e2e.ps1` (new): FAIL on the unfixed build (glossy/uicss/uijs = load), PASS on
  the fixed build.
- `tests/privacy/selftest_offline.ps1` (self, profile, private, palette; offline, log redaction, no external
  host): pass. Along the way: (a) the first fix attempt (display-isolated scheme) broke 4 error-page steps,
  hence the request check instead; (b) the request check first also cancelled the Forward navigation to the
  error page (CEF reports it with `is_navigation` false), fixed by treating main/sub-frame requests as
  documents; (c) the private disk check flagged `Local State` key `password_manager.os_password_last_changed`
  (Chromium's delayed startup task reading the OS password age, nothing from a window), added to the allowed
  idle writes (`app/core/private_browsing.cc`); (d) one `script-ran` timing failure of the private test did not
  repeat.
- `tests/extensions/extension_popup_e2e.ps1`: pass (one earlier run failed "its button opens it after an outside
  click" by a timeout; the rerun passed).
- `tests/settings/settings_e2e.ps1`: pass on the final build. Before the last main merge it failed "deep link
  #system-gpu opens system", as did a main build without these changes (`E:\veyra_wt\main_dev`).
- `tests/security/scan_forbidden_switches.ps1`: pass. `tests/security/check_hardening.ps1`: pass (ASLR, DEP, CFG,
  GS, CET on veyra.exe, veyra.dll, launcher, release tool). `tests/security/check_remote_debugging.ps1 -TestHooks
  Off` on the release build: pass. `tools/format_check.ps1 -Base main`: pass.
- `tests/privacy/netlog_idle.ps1` on the release build (local CEF): see F13 and `docs/NETWORK_ENDPOINTS.md`.
- Binary check: `veyra.dll` contains no `...\Veyra Browser\...` path any more; adblock-rust's cargo registry
  paths remain (F4).
- Not run: the launcher change (F6) end to end (needs an installed copy); macOS.

## Docs updated

`docs/THREAT_MODEL.md` (B1 process messages, B2 bridge as built, `veyra://` loads, extension popups, B7 crash
upload, B9 local CEF build, R5, R14, new R15 and R16), `docs/NETWORK_ENDPOINTS.md` (2026-11-25 captures, B10 in
use, autofill item closed), `docs/DIAGNOSTICS.md` and `resources/crash_reporter.cfg` (environment variables).
`docs/KNOWN_GAPS.md` needed no change for these findings.
