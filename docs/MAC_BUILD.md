# Building and running Veyra on macOS (Apple Silicon)

Status (2026-11-25, phase 1 of the macOS port): Veyra builds on macOS arm64 with the `mac-arm64-dev` and
`mac-arm64-release` presets, its unit tests pass, and `Veyra.app` opens a window with the sidebar and browses
(tabs open, navigate, switch and close; `--veyra-self-test` passes). Checked on an Apple M2 with 8 GB RAM,
macOS 26.5, Xcode 26.6, on the prebuilt CEF `158.0.3+g8c29be2+chromium-158.0.8127.18` (`macosarm64`).
Since 2026-11-26 the window behaves like a Mac window (dragging, title-bar double-click, traffic lights, full
screen, menu bar, clean quit with exit code 0) and pages receive mouse presses; see
[What works](#what-works-on-macos-checked-2026-11-25). What is missing is listed under
[Not done yet](#not-done-yet).

## Prerequisites

| Tool | Version used | Notes |
|---|---|---|
| Xcode | 26.6 | Full Xcode used on the build Mac (its licence must be accepted once, `sudo xcodebuild -license`, needs the owner). Since 2026-11-26 there is no nib any more (the menu bar is built in `main_mac.mm`), so `ibtool` is not needed; a Command Line Tools-only build was not tried. |
| CMake | 4.x (>= 3.28) | Homebrew: `brew install cmake ninja` |
| Ninja | any recent | |
| Node.js | 20+ (26 used) | Only to build the sidebar UI (`ui/`). `brew install node` |
| Rust | exactly the version in `app/services/shields/rust/rust-toolchain.toml` (1.100.0) | `brew install rustup`, then `rustup toolchain install 1.100.0`. `cmake/Rust.cmake` checks the version and never installs anything itself. |
| Disk | ~3 GB | CEF distribution (~300 MB packed, downloaded and SHA-256 checked by `cmake/FetchCEF.cmake`) plus one build folder |

Shell setup used on the build Mac (Homebrew in `/opt/homebrew`, rustup from Homebrew):

```sh
eval "$(/opt/homebrew/bin/brew shellenv)"
export PATH=/opt/homebrew/opt/rustup/bin:$HOME/.cargo/bin:$PATH
```

## Build

```sh
git clone <repo> veyra && cd veyra
(cd ui && npm ci && npm run build)          # sidebar + internal pages -> ui/dist
cmake --preset mac-arm64-dev                # or mac-arm64-release
cmake --build out/mac-arm64-dev
ctest --test-dir out/mac-arm64-dev --output-on-failure
```

Presets (`CMakePresets.json`):

| Preset | Build type | Test hooks (`VEYRA_TEST_HOOKS`) | Use |
|---|---|---|---|
| `mac-arm64-dev` | Release | on (self-tests, loopback DevTools port for tests) | development and tests; mirrors `win-x64-dev` |
| `mac-arm64-debug` | Debug | on | debugging (CEF's Debug framework is much larger and slower) |
| `mac-arm64-release` | Release | off | what a user would get |

The output is `out/<preset>/app/Release/Veyra.app` (about 400 MB, most of it the CEF framework). A full build of
the Veyra code takes about 10 minutes on an M2; the CEF download happens once per checkout (`third_party/cef`).

Build layout (`app/CMakeLists.txt`, macOS section): the core, features, services and the macOS platform layer are
compiled once into the object library `veyra_core_objects` and linked into `Veyra.app` (`main_mac.mm`) and into the
five CEF helper bundles (`process_helper_mac.cc`: `Veyra Helper`, `(GPU)`, `(Renderer)`, `(Plugin)`, `(Alerts)`),
which CEF requires next to the framework in `Contents/Frameworks`. The helpers need the core for the renderer side
of the UI bridge (`VeyraApp`). The UI bundle and the Shields filter lists are copied to `Contents/Resources/ui` and
`Contents/Resources/shields`.

Compiler policy (`cmake/VeyraHardening.cmake`): CEF's clang flags (`-Wall -Wextra -Werror`, `-fno-exceptions`,
`-fno-rtti`) stay; for Veyra's own targets `-fstack-protector-strong`, `-fthreadsafe-statics` (CEF turns
thread-safe statics off; Veyra relies on them as it gets them from MSVC on Windows) and `-fmacro-prefix-map`
(source-relative `__FILE__`, the counterpart of `/d1trimfile`, REL-007) are added. No warning is suppressed.
Paths go from UTF-8 strings to `std::filesystem::path` through `app/services/util/utf8_path.h` on both platforms
(`std::filesystem::u8path` is deprecated in C++20).

Signing: the linker gives every binary an ad-hoc signature (`codesign -dv` shows `adhoc,linker-signed`), which is
enough to run a locally built bundle on Apple Silicon; Gatekeeper does not quarantine files the machine built
itself. Hardened Runtime, a Developer ID signature and notarization belong to the release process (`docs/RELEASE.md`,
not done for macOS).

## Run

```sh
open -n out/mac-arm64-dev/app/Release/Veyra.app --args \
  --veyra-user-data-dir=/tmp/veyra-test-1 --use-mock-keychain
```

- `--veyra-user-data-dir` keeps test runs away from the real profile (`~/Library/Application Support/Veyra`).
  The log is `<user data dir>/veyra_debug.log`.
- `--use-mock-keychain` (Chromium switch) keeps test runs out of the login keychain. Without it Chromium creates
  its "Safe Storage" key there, and because every rebuild has a new ad-hoc signature, macOS asks for the keychain
  password the next time a rebuild reads that key: a dialog only the owner can answer.
- Test builds only: `--veyra-test-remote-debugging-port=<port>` opens Chromium's DevTools endpoint on 127.0.0.1
  (the sidebar is the `veyra://ui/index.html` target; its `window.cefQuery` takes the bridge messages of
  `ui/BRIDGE.md`), and `--veyra-self-test` runs the scripted tab sequence and quits (`SELFTEST ... PASS|FAIL`
  lines in the log).
- Quit with Cmd+Q (menu bar), the sidebar's "Exit Veyra" (`app.quit`), by closing the last window or with SIGTERM:
  every Veyra process ends and the exit code is 0 (checked 2026-11-26 for all four). Before that fix every quit
  ended in SIGTRAP (exit 133): objects autoreleased into `main`'s pool while Chromium ran were released after
  `CefShutdown`; `main` now drains them in an inner pool first.
- Test builds only: `--veyra-test-keys=<ms>:<keys>;...` posts key presses (`cmd+q`, `cmd+comma`, `ctrl+cmd+f`,
  letters) or `click:<x>,<y>` (window points, top-left origin) to the app's own event queue, never as global input.
  Synthetic mouse clicks reach AppKit's routing and Veyra's monitors but Chromium's content views do not act on
  them (keys work). `--veyra-test-network-interface=<wifi|wired|cellular|loopback>` makes the offline indicator
  watch one interface type (cellular on a Mac without it: offline). `--veyra-test-external-answer=cancel` answers
  the mailto/news confirmation sheet after a second.
- Screenshots: `screencapture` and `CGWindowListCreateImage` need the Screen Recording permission (even for the
  app's own window on macOS 26), which the build Mac does not grant to ssh sessions; use CDP
  (`Page.captureScreenshot`) for web content and the window test's geometry lines for the native parts.

## What works on macOS (checked 2026-11-25)

- Startup: helpers start sandboxed (`CefScopedSandboxContext`), the sidebar (`veyra://ui`) loads, Shields compiles
  its engine from the bundled lists, every feature initialises; quitting closes every process.
- Tabs (`app/platform/mac/tab_host_mac.mm`): each tab is a CEF browser inside a container `NSView` over the tab
  area of the Views window; only the active tab's view is shown; new tab, navigate (address field), back/forward,
  switch, close, window resize, DevTools, zoom, the error page and a crashed tab's page all work
  (`--veyra-self-test`: every step PASS, `find` reports info only).
- Unit tests: all 632 pass (`ctest`, 2026-11-26).
- Ambient sounds and UI sound effects (2026-11-26): both play through CoreAudio (`app/services/audio/coreaudio_output.h`,
  an AUHAL output unit per player, started only while it plays); the YouTube sources play in a hidden `NSWindow`
  (`app/features/ambient/youtube_host_window_mac.mm`). Settings shows both as available. Details and measurements:
  `docs/bridge/ambient.md`, `docs/bridge/sounds.md`. Not tried by hand: switching the output device while playing.
  Sound effects ignore `quietWhenBusy` on macOS (no busy detection yet).
- Window frame (2026-11-26, `app/platform/mac/window_frame_mac.mm`, ADR-0012): frameless window with the traffic
  lights in a 44 DIP titlebar, centered on the sidebar's top row (22 DIP; on macOS 26 AppKit puts them at 20, 43
  and 66 pt, so `SystemButtonsInset()` is measured from the live zoom button: 92). The sidebar's nav row becomes two
  rows on macOS (`ui/src/styles/mac.css`): the title bar row (the lights' corner as a drag area, Shields /
  downloads / bookmark star / main menu on the right), then Back / Forward / Reload; one 264 px row cannot hold the
  lights and all buttons (the main menu was pushed off the sidebar). The private label moves below it; the
  collapsed rail keeps a 44 px block for the lights and the title strip leaves room for the part of the lights
  that sticks out past the rail. Dragging: an `NSEvent` local monitor sends presses on the title strip and the
  sidebar's drag regions to `-[NSWindow performWindowDragWithEvent:]`; a double-click there runs the user's
  "double-click a window's title bar" setting (`AppleActionOnDoubleClick`: zoom, minimize or nothing). The green
  button gives macOS full screen (own space; the sidebar stays, the strip hides, the page moves up, the nav row
  drops the lights' room); Ctrl+Cmd+F / View > Full Screen is Veyra's full screen (sidebar hidden too). Placement
  is saved and restored (cascade, zoomed, full screen, an off-screen window brought back). The window's
  `NSAppearance` follows Veyra's theme (inactive lights, sheets). Checked by `--veyra-window-test=setup|restore|last`
  (all phases exit 0: traffic-light hit codes and alignment, drag areas, green button, double-click zoom/unzoom,
  yellow button, red button closes, themes, Glossy/Matte, private tint, placement) and by CDP screenshots of the
  sidebar in light and dark with all six finishes. One display (Retina, scale 2) only: multiple monitors not tried.
- Pages get mouse presses: the tab container is a sibling above the Views content view
  (`tab_host_mac.mm`); as a child of Chromium's `BridgedContentView`, `-hitTest:` returned the content view itself
  for every point of the page, so presses went to Views instead of the page.
- Sidebar menus close on outside presses (`WatchOutsidePresses`: a mouse-down monitor while a menu is open; page,
  strip, traffic lights and other windows count, the palette and extension popups do not), on deactivation and when
  the window moves: `--veyra-sidebarnav-test=setup|verify` exit 0 (history menus, press-and-hold, Esc, dismissal
  reasons press / escape / deactivate / bounds). The test's own press cannot make the page change its title on
  macOS (synthetic clicks, see Run); the log shows AppKit routing it to the tab's `RenderWidgetHostViewCocoa`.
- Menu bar (`main_mac.mm`): Veyra (About Veyra with the bundle icon, Settings… Cmd+,, Services, Hide, Quit Cmd+Q),
  File (new tab/window/private window, close tab/window, print), Edit (undo/redo, cut/copy/paste, select all, find),
  View (reload, zoom, sidebar, developer tools, full screen), Window (minimize, zoom, window list). Checked with
  posted keys: Cmd+, opens Settings, typing then Cmd+A selects all and Cmd+Z undoes in a page's text field, Cmd+Q
  and Cmd+Shift+W (last window) quit with exit 0. Copy/paste were not exercised (the build Mac's clipboard is the
  owner's).
- App icon: `app/mac/veyra.icns` built from the Fold PNGs (`branding/png`, 16-1024 px, `iconutil`).
- Offline indicator (UI-042): `nw_path_monitor`; `network.status` reports `{online: true, known: true}`, and
  `{online: false}` with the sidebar's "Offline" pill when only an absent interface type is watched.
- External-app confirmation (mailto/news): an `NSAlert` sheet on the front window ("Cancel" is the default), the
  system's handler opens the link on "Open". Checked: `location.href = "mailto:…"` in a tab shows it and the
  automatic Cancel logs "declined"; "Open" was not tried (it would start Mail on the build Mac).
- Extension popups: rounded 10 pt panel, 1 px theme border, AppKit shadow, `alphaValue` fade; the cursor position
  for the popup's toggle logic (`CursorScreenPointPx`). Not tried with a real extension (Alloy tabs, KNOWN_GAPS #14).
- Smaller platform pieces: memory-pressure notifications (dispatch source), system dark mode for the "system"
  theme, reduced motion, key-window and mouse-button queries, the Chromium singleton check that keeps a second
  instance from cleaning files under a running one (`SingletonLock`).

## Audio tests on macOS

The `.ps1` wrappers are Windows-only; the in-app self-tests and the CDP script run directly (fresh profile each time,
`--veyra-user-data-dir=/tmp/<new folder> --use-mock-keychain`; results are the `AMBTEST` / `AMBYTTEST` lines of
`veyra_debug.log`):

| Check | Switches / command |
|---|---|
| Ambient player, silent | `--veyra-ambient-test --veyra-ambient-null-sink --autoplay-policy=no-user-gesture-required --disable-backgrounding-occluded-windows` |
| Ambient on the real device, fed silence (CPU, memory) | `--veyra-ambient-test=measure --veyra-ambient-silent-device` |
| YouTube sources (network) | `--veyra-ambient-yt-test --veyra-ambient-null-sink --veyra-test-remote-debugging-port=<port>`; add `--disable-audio-output` (Chromium) to keep the video silent |
| Sound effects | `--veyra-test-remote-debugging-port=<port> --veyra-sounds-null-sink --veyra-ambient-null-sink --disable-backgrounding-occluded-windows --veyra-start-url=veyra://settings/#sounds`, then `node tests/sounds/sounds_cdp.mjs <port> ""` |

`--veyra-sounds-silent-device` / `--veyra-ambient-silent-device` use the real output fed only silence.

## Not done yet

| Area | State on macOS | Notes / next step |
|---|---|---|
| **Tab style** | Tabs are **Alloy** style | CEF always creates Alloy browsers for a native parent view (`cef_types_mac.h`, `runtime_style`); `platform::TabWindowsCanBeChromeStyle()` is false, so the window treats them as `--veyra-alloy-tabs` does: permission requests are denied (no permission UI), no Chrome find bar or print preview, and Chrome-style features such as extension support in tabs are not expected to work (not tried). Options: a Chrome-style BrowserView per window (ADR-0002 A1) or a CEF patch for Chrome-style child views. `docs/KNOWN_GAPS.md` #14 |
| Moving a live tab to another window (TAB-002) | Tab is reopened by URL | `CanReparentTabWindows()` false |
| Window frame: what automation cannot show | Implemented and self-tested (see above) | Not tried with a real mouse: the drag itself (a posted press would start a system drag, so tests check where presses go and the double-click action, not the move), tiling by dragging to the screen edge, a second monitor (only one display on the build Mac), the look of the traffic lights over the sidebar (no Screen Recording permission for screenshots) |
| Updates (UPD-003) | Off (`UpdaterSupported()` false) | Sparkle 2, ADR-0004 |
| Default browser (ONB-002/003) | Reports "not supported" | Launch Services |
| Codecs | Prebuilt CEF (no H.264/AAC) | Custom CEF build for macOS (ADR-0006) |
| Test helpers (`page_test_mac.mm`) | Stubs | Self-tests that need them skip those checks; synthetic mouse clicks do not reach Chromium content views (see Run) |
| Offline pill in the footer | Overlaps the "veyra" lockup at the default 264 px width (seen on macOS; the footer is shared UI, so Windows likely too) | Footer layout |
| Copy / paste in the Edit menu | Wired to the standard actions; not exercised (the build Mac's clipboard is the owner's) | |
