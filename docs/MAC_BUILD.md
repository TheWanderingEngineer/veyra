# Building and running Veyra on macOS (Apple Silicon)

Status (2026-11-25, phase 1 of the macOS port): Veyra builds on macOS arm64 with the `mac-arm64-dev` and
`mac-arm64-release` presets, its unit tests pass, and `Veyra.app` opens a window with the sidebar and browses
(tabs open, navigate, switch and close; `--veyra-self-test` passes). Checked on an Apple M2 with 8 GB RAM,
macOS 26.5, Xcode 26.6, on the prebuilt CEF `158.0.3+g8c29be2+chromium-158.0.8127.18` (`macosarm64`).
Since 2026-11-26 the window behaves like a Mac window (dragging, title-bar double-click, traffic lights, full
screen, menu bar, clean quit with exit code 0) and pages receive mouse presses; see
[What works](#what-works-on-macos-checked-2026-11-25). Since 2026-11-26 (round 12) main's sync client, sync
collections and built-in password manager build and run on macOS too: unit tests, the password manager end-to-end
check and Veyra Sync between this Mac and a Windows install pass (see
[Sync and passwords tests](#sync-and-password-tests-on-macos)). What is missing is listed under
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
| libsodium 1.0.22, zstd 1.5.7 | pinned | Nothing to install: `cmake/FetchSodium.cmake` and `cmake/FetchZstd.cmake` download (SHA-256 checked) and compile them at configure/build time; libsodium uses the macOS defines of its `build.zig` |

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
  --veyra-user-data-dir=/tmp/veyra-test-1 --use-mock-keychain --veyra-test-file-keystore
```

- `--veyra-user-data-dir` keeps test runs away from the real profile (`~/Library/Application Support/Veyra`).
  The log is `<user data dir>/veyra_debug.log`.
- **Keychain: pass both switches to every test run.** `--use-mock-keychain` (Chromium switch) keeps Chromium's
  "Safe Storage" key out of the login keychain. Since round 12 Veyra has its own keystore items too
  (`app/services/crypto/keystore_mac.mm`: the password vault key `passwords.vault.<profile>`, created at every start,
  and the sync account keys `sync.*`), generic-password items of service "Veyra" in the login keychain. Because every
  rebuild has a new ad-hoc signature, macOS asks for the keychain password the next time a rebuild reads an item
  made by an earlier build: a dialog only the owner can answer. In test builds (`VEYRA_TEST_HOOKS`)
  `--veyra-test-file-keystore` keeps those items as plain files in `<user data dir>/TestKeystore/item-<name>.bin`
  (mode 0600) instead; `--use-mock-keychain` alone turns that test keystore on as well, so older command lines stay
  safe. Release builds have neither (`tests/security/check_test_code.ps1` on the Mac binary). Both switches also make
  password re-authentication (LocalAuthentication, `os_auth_mac.mm`) fail at once instead of showing the system
  prompt, so "show / copy / edit / export password" answers 401 in such runs (`--veyra-passwords-test` skips
  re-authentication altogether). Check that a run left nothing behind: `security find-generic-password -s Veyra`
  (exit 44 = no item; it reads no secret, so no dialog). The Keychain unit test runs only with
  `VEYRA_TEST_KEYCHAIN=1`; leave it off on the owner's Mac.
- Test builds only: `--veyra-test-remote-debugging-port=<port>` opens Chromium's DevTools endpoint on 127.0.0.1
  (the sidebar is the `veyra://ui/index.html` target; its `window.cefQuery` takes the bridge messages of
  `ui/BRIDGE.md`), and `--veyra-self-test` runs the scripted tab sequence and quits (`SELFTEST ... PASS|FAIL`
  lines in the log).
- Quit with Cmd+Q (menu bar), the sidebar's "Exit Veyra" (`app.quit`), by closing the last window or with SIGTERM:
  every Veyra process ends and the exit code is 0 (checked 2026-11-26 for all four). Before that fix every quit
  ended in SIGTRAP (exit 133): objects autoreleased into `main`'s pool while Chromium ran were released after
  `CefShutdown`; `main` now drains them in an inner pool first.
- Closing the last tab of a window (or its last unpinned tab: pinned tabs alone do not keep a window open, they stay
  in the session) closes the window, and closing the last window quits Veyra (like on Windows;
  the owner's choice, not the usual Mac convention). Settings › On startup › "Keep Veyra running when its last
  window closes" (off by default, macOS only, `profiles.setKeepRunning`) keeps the app in the Dock without a window
  instead; a Dock click or File › New Window opens one, Cmd+Q quits. `tests/window/lasttab_e2e_mac.sh` checks both
  (2026-11-26: PASS, exit 0.1–0.2 s after the last tab / Quit).
- Test builds only: `--veyra-test-keys=<ms>:<keys>;...` posts key presses (`cmd+q`, `cmd+comma`, `ctrl+cmd+f`,
  letters) or `click:<x>,<y>` (window points, top-left origin) to the app's own event queue, never as global input.
  Since 2026-11-26 posted clicks reach pages and the sidebar like real ones (they used to be dropped by the pages,
  like real clicks; see Input below). `--veyra-mac-input-test` checks clicks and typing end to end
  (`tests/window/mac_input_e2e_mac.sh`, see Input). `--veyra-test-network-interface=<wifi|wired|cellular|loopback>` makes the offline indicator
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
- Unit tests: 741 of 742 pass, 1 skipped (the Keychain round trip, `VEYRA_TEST_KEYCHAIN=1` only), in both the dev
  and the release build (`ctest`, 2026-11-26, round 12; 632 before the sync client and password manager).
- Veyra Sync and the built-in password manager (round 12, 2026-11-26): see
  [Sync and password tests](#sync-and-password-tests-on-macos). Settings → Sync and Settings → Passwords render
  (CDP screenshots), the sidebar's key button shows in the title-bar row.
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
- Input (fixed 2026-11-26 after the owner's first real-mouse try, where clicks into pages, typing into the address
  field and typing into pages did nothing while scrolling and sidebar clicks worked; CDP input had hidden it):
  - Clicks into pages: the tab container is a sibling above the Views content view (`tab_host_mac.mm`; as a child of
    Chromium's `BridgedContentView` its `-hitTest:` answered for every point of the page). AppKit delivered presses
    to the page's `RenderWidgetHostViewCocoa`, but that view checks every press, release and move again in
    `-shouldIgnoreMouseEvent:` with `[window.contentView hitTest:]`, which never names a view outside the content
    view, so it dropped them all (scroll events skip that check). `KeepPageMouseEventsInTabs` gives that check a
    second opinion for page views inside a tab container only: an event Chromium would drop is kept when the frame
    view's hit test (what AppKit routes by) lands on that page view first; inactive-window moves stay ignored.
    (Overriding the content view's `-hitTest:` instead made AppKit's `cursorUpdate:` forwarding recurse until the
    stack overflowed.)
  - Typing into the sidebar: every sidebar press calls `ui.focus` → `FocusSidebar` → `FocusNativeWindow`, which
    made the content view first responder. Views still counted the sidebar as focused, so it did not focus it again
    and the keys went nowhere. `FocusNativeWindow` now leaves a first responder inside the content view alone, and
    otherwise has Views restore its focused view natively (content view becomes first responder, resigns, becomes it
    again: Views stores the view on resign and focuses it for real on restore).
  - A page keeps the keys when the window becomes key again: Views restores the focus it stored (the sidebar) on
    `windowDidBecomeKey`; the container observes key status after Views and gives the keys back to the page that had
    them. The sidebar no longer claims the keys (`ui.focus`) for the focus event of its own field that Blink sends
    when the sidebar document gets the OS focus back (`ui/src/main.ts`); that claim took them from the page again.
  - `--veyra-mac-input-test` (`app/core/mac_input_selftest.cc`, runner `tests/window/mac_input_e2e_mac.sh`, a window
    in front for about 40 s): NSEvents posted to Veyra's own queue only (never global input), values read back with
    page JavaScript. Button and link clicks in a local page, typing into a page `<input>`, clicking the address field
    and typing there (not into the page), Return opens `veyra://settings`, a click on a Settings section link,
    typing into the Settings search, Cmd+L then typing, Cmd+T then typing into the new tab's address field, a click
    back into the page takes the keys, and the page keeps them while another window takes key status and gives it
    back. Before the fix 15 of 17 checks failed (everything but Cmd+L/Cmd+T focusing the field and the tab count);
    after it 17 of 17 pass. If macOS refuses to activate Veyra (another app frontmost), the posted events still
    arrive but the key-window check is reported as skipped.
- Context menus in pages (2026-11-29): a right click reached the page and CEF showed its menu, but Alloy-style
  tabs get CEF's own default menu (Back, Forward, Print, View Page Source, the same on links and videos), and
  `page_basics::AdjustContextMenu` only edits Chromium's menu of Chrome-style tabs. `VeyraWindow::OnBeforeContextMenu`
  now builds the menu for Alloy-style browsers (`app/core/alloy_menu.h`): links (Open Link in New Tab / New Window /
  Private Window / Profile, Save Link As, Copy Link Address), images and videos with an http(s) source, selected text
  (Copy, Search), the page (Back, Forward, Reload, Print, View Page Source) and Inspect. `--veyra-mac-input-test=menu`
  (`MODE=menu tests/window/mac_input_e2e_mac.sh`, ~30 s, opened in the background, never activated) posts right
  clicks to the window and records both the model and the NSMenu AppKit really showed; before the fix the page menu
  had no Reload and the link menu no link items, after it all checks pass, including "Open Link in New Tab" picked
  from the real menu.
- Find in page (2026-12-01, PG-002): Alloy-style tabs have no Chrome find bar, so Cmd+F did nothing. Veyra's own
  bar (`app/core/find_bar.h`, `app/core/veyra_window_find.cc`, page `veyra://findbar/`) is a small Alloy browser
  created on the first Cmd+F as a native child of an overlay view right above the tab container
  (`platform::PageOverlay`, `tab_host_mac.mm`; registered as a container, so it gets the tabs' mouse fix and key
  restore). The window stays key the whole time (a CEF Views overlay or a popup window would be a second NSWindow
  taking key status). Each tab keeps its own text and open state; Enter / Shift+Enter, Cmd+G / Cmd+Shift+G (Edit
  menu: Find Next / Find Previous), the arrow and close buttons, Esc (keeps the match selected, the page gets the
  keys); the bar moves to the top left while the active match is under it; a new page clears the count. CEF's
  `Find(..., findNext)` is Chromium's `find_match`: always true, or nothing is made active ("0/5").
  `MODE=find tests/window/mac_input_e2e_mac.sh` (~35 s, Veyra in front): 26 checks through posted NSEvents. Key
  equivalents with a main-menu item (Cmd+F, Cmd+G) reach the menu before the page on the Mac.
- Media items in that menu (2026-12-01): videos get Chrome's Loop / Show Controls / Picture in Picture (from
  `CefContextMenuParams::GetMediaStateFlags`, also on blob: videos like YouTube's), audio gets Loop, images get Copy
  Image. CEF has no media-player API, so `app/core/media_commands.h` runs a small script on the element at the click
  point through DevTools `Runtime.evaluate` with `userGesture` (Picture in Picture needs one), and Copy Image fetches
  the image with `CefBrowserHost::DownloadImage` and writes PNG + TIFF to NSPasteboard. The menu e2e picks each item
  from the real NSMenu on a MediaSource video and an image.
- Graphics (2026-11-29): Veyra's `--disable-features=SkiaGraphite` (a Windows start-up optimisation) left macOS with
  no hardware GPU at all: Chromium 158 has no Ganesh path on the Mac, so the browser never started a hardware GPU
  process (chrome://gpu: `gl=disabled`, "GPU access is disabled due to frequent crashes", WebGL off, software
  compositing and video decoding). The switch is now Windows-only (`app/core/veyra_app.cc`); chrome://gpu shows
  `gl=egl-angle,angle=metal`, WebGL and hardware compositing on. This is why the new tab's animated backgrounds
  showed only their dark poster and why video was choppy in 0.2.3. Measured 2026-11-29 on the M2 (live YouTube,
  Big Buck Bunny 60 fps, muted, 20 s, idle Mac; "before" = the same build with `--disable-features=SkiaGraphite`):

  | Quality | Codec YouTube picked | Before: dropped / rVFC / rAF | After: dropped / rVFC / rAF | After: decoder |
  |---|---|---|---|---|
  | 1080p60 | AV1 | 68.9 % / 19.3 / 19.4 fps | 0 % / 58.7 / 60 fps | Dav1d (software; the M2 has no AV1 hardware) |
  | 1440p60 | VP9 | 69.3 % / 18.5 / 18.6 fps | 0.1 % / 56.9 / 59.9 fps | VideoToolbox (hardware) |
  | 2160p60 | VP9 | 75.9 % / 12.9 / 13.4 fps | 0 % / 59.3 / 60 fps | VideoToolbox (hardware) |

  `navigator.mediaCapabilities.decodingInfo` (60 fps, 1080p-2160p) after the fix: VP9 supported, smooth and power
  efficient; AV1 supported and smooth but not power efficient (as Chrome reports on an M2); H.264 unsupported (stock
  CEF, no proprietary codecs). YouTube still picks AV1 up to 1080p, which plays without drops but decodes on the CPU.
- Sidebar menus close on outside presses (`WatchOutsidePresses`: a mouse-down monitor while a menu is open; page,
  strip, traffic lights and other windows count, the palette and extension popups do not), on deactivation and when
  the window moves: `--veyra-sidebarnav-test=setup|verify` exit 0 (history menus, press-and-hold, Esc, dismissal
  reasons press / escape / deactivate / bounds). Since the input fix the test's press also reaches the page
  (`page-press-reaches-page`, as on Windows).
- Menu bar (0.4.0, `app/features/menubar/`, `docs/bridge/menubar.md`): Veyra, File, Edit, View, History, Bookmarks,
  Profiles, Tab, Window and Help, built from one model (`core/menu_model.cc`), enabled and checked from the key
  Veyra window's state, the same with Alloy and `--veyra-chrome-tabs`. `tests/mac/menubar_e2e_mac.sh` (both tab
  styles, 44 checks each through `--veyra-menubar-test`): every item's validation, no duplicates, invoking items,
  key equivalents firing once. The test Mac cannot bring Veyra to the front, so keys are dispatched to the window
  and the main menu as AppKit would, not posted to the app's queue. Earlier checks (posted keys): Cmd+, opens
  Settings, typing then Cmd+A selects all and Cmd+Z undoes in a page's text field, Cmd+Q and Cmd+Shift+W (last
  window) quit with exit 0. Copy/paste were not exercised (the build Mac's clipboard is the owner's).
- Swipe between pages (0.4.0, `app/features/gestures/`, `docs/bridge/gestures.md`): two-finger sideways swipe over the
  page goes Back / Forward with an arrow that follows the fingers; `tests/mac/gestures_e2e_mac.sh` (15 checks, posted
  scroll events with phases through `--veyra-gestures-test`). Task manager `tests/taskmanager/taskmanager_e2e_mac.sh`
  (40 checks, numbers against footprint / ps); Touch ID re-authentication policy `tests/passwords/reauth_e2e_mac.sh`
  (the real prompt needs a person).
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

## Sync and password tests on macOS

Checked 2026-11-26 (round 12) with `mac-arm64-dev` on the build Mac. Every run: fresh profile under `/tmp`,
`--use-mock-keychain --veyra-test-file-keystore` (see Run); `security find-generic-password -s Veyra` found no item
afterwards.

| Check | How | Result |
|---|---|---|
| Password manager end to end (save offer after sign-in, update offer, fill only after a pick, cross-site frame refused, no plaintext in `passwords.db`, vault key in the keystore, Chromium's "Login Data" empty) | `tests/passwords/passwords_e2e_mac.sh [Veyra.app] [--keep]` (the shell counterpart of `passwords_e2e.ps1`: starts `passwords_server.js` with Homebrew's `node` and runs `--veyra-passwords-test=<port>`) | PASS, 17 in-app checks; a window shows for ~15 s |
| Tabs | `--veyra-self-test` | PASS (unchanged) |
| Re-authentication never prompts in test runs | `passwords.reveal` over CDP in a run with the switches above | 401 at once, no dialog |
| Sync data, Windows → Mac (bookmarks with a folder, a history visit, a synced setting, a saved password, a second profile; then a bookmark rename and a setting change on the Mac arrive on Windows; account deleted, the Mac is told) | `tests/sync/sync_data_cdp.mjs <winPort> <macPort> <server> <user>`: A = a Windows dev build with `--veyra-test-remote-debugging-port`, B = the Mac with the same switch, its port forwarded with `ssh -N -L <macPort>:127.0.0.1:<macPort> <mac>`; server = a throwaway `veyra-sync:0.2.1` container (tmpfs data) | PASS, 24 checks |
| Sync data, Mac → Windows (the same with the Mac as A: registers, uploads; Windows signs in, edits) | same, ports swapped | PASS, 24 checks |
| Accounts between Mac and Windows (register with recovery kit, weak password refused, wrong password, device list with verified certificates, sign out, pairing code with the same 6 digits on both, change password, forgot password with the recovery key, delete account, removed device) | `tests/sync/sync_cdp.mjs <winPort> <macPort> <server> <user> ""` | PASS, 36 checks |

`tests/sync/sync_e2e.ps1` itself starts two Windows instances; for a Mac side start Veyra.app by hand (or over ssh
with `open -n … --args`) and run the `.mjs` drivers from the PC through the tunnel, or run them on the Mac with
Homebrew's `node` (22+ has `WebSocket`). Not covered on macOS yet: a password edited or deleted on the Mac
(edits need re-authentication, which test runs refuse), the tabs collection's content on the other device (no UI
yet), the real LocalAuthentication prompt (never shown on the owner's Mac), and the Keychain backend itself in the
app (only its unit test exists, opt-in).

## Updates (checked 2026-11-27)

Installed copies update themselves from the same feed as Windows (`<feed>/macos-arm64/`); design, folders and the
release flow: `docs/RELEASE.md` → "macOS updates and releases", `app/services/update/mac_install.h`. In short: the
browser downloads, verifies and unpacks the new `Veyra.app` into `~/Library/Application Support/Veyra/Updates`; on
"Restart to update" (or the next start) the helper `Veyra.app/Contents/MacOS/veyra-updater` swaps it in with one
atomic rename, keeps the old one, relaunches and rolls back after 3 starts without a health report. The release
preset bakes the default feed (`VEYRA_UPDATE_DEFAULT_FEED=http://100.74.232.97:8787/`). Only a bundle in
/Applications or ~/Applications updates (build folders never do); App Translocation, the disk image and a
non-writable folder turn updates off with a reason in Settings → Updates.

Packages keep the bundle's symbolic links (the CEF framework's `Versions/Current` and friends, including the odd
self-links the CEF copy step leaves, e.g. `Versions/A/A -> A`) and execute bits; unpacking refuses links that leave
the package and entries below a link (`app/services/update/package.h`).

Tests: unit tests `UpdateMacInstall.*` (fake file system on both platforms, the real one on macOS) and
`UpdatePackage.*`; end to end `tests/update/update_e2e_mac.sh` (see `docs/RELEASE.md` → Tests). Never run against
`/Applications`: the test copies live in `~/VeyraBuilds.noindex/update-e2e-*`.

## Not done yet

| Area | State on macOS | Notes / next step |
|---|---|---|
| **Tab style** | Tabs are **Alloy** style by default; with `--veyra-chrome-tabs` (release builds too, opt-in since 2026-12-14) each is **Chrome** style in its own frameless window over the tab area (ADR-0002 "macOS", `app/core/tab_browser.h`, `tests/window/mac_chrome_tabs_e2e_mac.sh`) | CEF always creates Alloy browsers for a native parent view (`cef_types_mac.h`, `runtime_style`); `platform::TabWindowsCanBeChromeStyle()` is false, so the window treats them as `--veyra-alloy-tabs` does: permission requests are denied (no permission UI), no Chrome print preview (find in page: Veyra's own bar, see Input), and Chrome-style features such as extension support in tabs are not expected to work (not tried). Options: a Chrome-style BrowserView per window (ADR-0002 A1) or a CEF patch for Chrome-style child views. `docs/KNOWN_GAPS.md` #14 |
| Moving a live tab to another window (TAB-002) | Tab is reopened by URL | `CanReparentTabWindows()` false |
| Window frame: what automation cannot show | Implemented and self-tested (see above) | Not tried with a real mouse: the drag itself (a posted press would start a system drag, so tests check where presses go and the double-click action, not the move), tiling by dragging to the screen edge, a second monitor (only one display on the build Mac), the look of the traffic lights over the sidebar (no Screen Recording permission for screenshots) |
| Updates (UPD-003) | Built 2026-11-27 (Veyra's own updater, see [Updates](#updates-checked-2026-11-27)) | A real update of the owner's `/Applications` copy happens after the first ship that includes it; stable code signature (Keychain prompt after an update) is an owner decision |
| Default browser (ONB-002/003) | Reports "not supported" | Launch Services |
| Codecs | Prebuilt CEF (no H.264/AAC) | Custom CEF build for macOS (ADR-0006) |
| Test helpers (`page_test_mac.mm`) | Input helpers for `--veyra-mac-input-test` (posted clicks and keys, key window); the `--veyra-basics-test` helpers (window listing, drops, Win32 keys) are stubs | Self-tests that need the stubs skip those checks (e.g. `--veyra-palette-test`'s page-first zoom and F11 checks fail on macOS, before and after the input fix) |
| Real mouse and keyboard by hand | Fixed 2026-11-26 (see Input), checked with posted NSEvents | The owner should re-check by hand: clicks, hover, drag-select, right-click menus in pages, typing in pages and the address field, Cmd+Tab away and back while typing in a page |
| Offline pill in the footer | Overlaps the "veyra" lockup at the default 264 px width (seen on macOS; the footer is shared UI, so Windows likely too) | Footer layout |
| Copy / paste in the Edit menu | Wired to the standard actions; not exercised (the build Mac's clipboard is the owner's) | |
| Keychain keystore and password re-auth in a real run | Built; test runs use the file keystore and refuse re-auth (see Run) | Try once by hand with a signed build (a stable signature avoids the keychain prompt after every rebuild); copying a password (concealed pasteboard type) not exercised |
