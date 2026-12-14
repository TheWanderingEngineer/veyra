# Veyra tests

| Directory | What | Runs in |
|---|---|---|
| `unit/` | GoogleTest unit tests (CMake target, run by `ctest`) | `tools/build.ps1`, CI |
| `security/` | Sandbox / dangerous-switch checks (SEC-001..003), remote-debugging rules (SEC-003, TST-003), no test code in release builds (`check_test_code.ps1`, R16), release hardening flags (BLD-007) | static scan + hardening + test-code check: CI; runtime checks: CI + local |
| `privacy/` | Offline self-tests with NetLog check `selftest_offline.ps1` (TST-004); idle outbound traffic via NetLog (PRIV-003, partial); private-window disk diff `private_disk_diff.ps1` (INC-001/002, drives `--veyra-private-test`); what a page can learn or make Veyra send `fingerprint_e2e.ps1` / `fingerprint_e2e_mac.sh` (PRIV-010/013/018/021/023, CDP test port); privacy and security defaults `privacy_e2e.ps1` (PRIV-010/014/015, SEC-021..025, PERM-003/006/007; drives `--veyra-privacy-test`, local node fixture); autoplay policy `autoplay_e2e.ps1` (MED-005; drives `--veyra-autoplay-test`, same fixture) | local / self-hosted runner |
| `perf/` | Startup milestones (PERF-001/002/003), new tab / tab switch latency (PERF-004/005), memory and CPU vs Chrome and cefsimple incl. the local 20-tab corpus (PERF-010..014), video smoothness (`measure_video.ps1`) | local / self-hosted runner |
| `shields/` | Shields end-to-end check in a real tab, offline (SHLD-001/004/005/011, PRIV-012/013) | local |
| `extensions/` | Extension action popups with an unpacked MV3 fixture extension (`fixtures/extensions/popup_size`, loaded with `--load-extension`): size follows the page, placement next to the sidebar button, frame, dismissal, light and dark screenshots (EXT-001/003/009); drives `--veyra-extpopup-test` | local (shows popup windows) |
| `omnibox/` | Address field keywords, keyword chip, remote suggestions and their privacy rules against a local node fixture engine (OMN-003/004/006/007/009/010, INC-005); drives `--veyra-omnibox-test`. Needs node.js | local |
| built-in switches | `veyra.exe --veyra-self-test` (tabs, navigation, error pages, crashed tab), `--veyra-profile-test` (PRF-001 isolation) and `--veyra-palette-test` (KEY-001/003, TAB-009), each with `--veyra-user-data-dir=<new temp dir>`; exit code 0 = pass (the self-test always exits 0: check its log for ` FAIL`), `SELFTEST` / `PROFILETEST` / `PALETTETEST` lines in `<dir>\veyra_debug.log`. Offline: pages come from the built-in loopback fixture server or data: URLs (TST-004, see below). **Test builds only** (`win-x64-dev`, `*-debug`: `VEYRA_TEST_HOOKS=ON`); a release build has none of the self-tests and ignores every test switch (see `security/check_test_code.ps1`) | local, self-hosted CI (`privacy/selftest_offline.ps1`) |
| `memory/` | Sleeping tabs end to end, offline (MEM-001..004, INC-001; drives `--veyra-memory-test`), and the sleep/freeze memory measurement. Needs node.js | local |
| `defaultbrowser/` | Single instance per user data (hand-over to the running browser, separate browser for other data), command-line URLs/files at startup, refused veyra:// / javascript: / smuggled switches, Default Apps registration + uninstall under a test-named HKCU root, default-browser state from a fake UserChoice, shortcut AppUserModelID (ONB-002/003, OSW-004/009, STR-001); drives `--veyra-instance-test`. Part 2 needs a dev/debug build (update test hooks); `-SkipInstall` runs part 1 only | local |
| `update/` | Auto-update end-to-end against a local feed on 127.0.0.1: install, no-feed privacy, rejected manifests/packages, crash-loop rollback, update, uninstall (UPD-001/002/004/005/009, PLT-006, OSW-009). Needs a dev/debug build (update test hooks) and node.js; uses its own temp install root, user data, shortcut folder and a test-named HKCU key. See `docs/RELEASE.md` | local |
| `update/certdata_e2e.ps1`, `certdata_e2e_mac.sh` | Certificate safety data (PRIV-004, ADR-0017): CRLSet + PKI Metadata (CT log list) installed from a loopback stand-in feed (`certdata_feed.mjs`, Google's genuine files in `tests/fixtures/certdata`), loaded by Chromium at the next start (`chrome://components` versions via CefComponentUpdater), altered files refused, feed off / unreachable harmless; every run's NetLog must show no host but loopback and Chromium's component-updater checks ending at `127.0.0.1:9` with ERR_UNSAFE_PORT (`certdata_netlog.mjs`). Test build (`--veyra-certdata-test-first-check`), node.js, fresh temp profiles; opens windows. Feed job: `node --test server/veyra-feed/certdata/` | local |
| `sync/` | Veyra Sync end to end with two installs (separate temp user data, own CDP ports) against a real sync server (`-Server`, e.g. a throwaway container): accounts phase drives Settings -> Sync (register + recovery kit, weak/wrong password refused, sign in, devices verified, sign out, pairing with the 6-digit comparison, change password, forgot password with the recovery key, delete account, removed device); data phase syncs bookmarks, history, a setting, a saved password and a second profile, edits both ways (SYNC-001..029; last run 2026-11-26: 60/60 PASS against a throwaway 0.2.1 container). Test accounts `veyratest-*` are deleted at the end. Needs a dev/debug build and node.js | local (two windows, about 3 min) |
| `readinglist/` | Reading list and reader view end to end, offline (RL-001, RL-003, PG-006): article fixtures (English, Arabic) from a local node server, pages saved through the shortcut command, a tab and a URL, the sidebar sheet, the reader in every theme with screenshots (`-ShotsDir`), progress and read state, then a second run with every request sent to a dead proxy that opens the offline copy. `readinglist_e2e.ps1`, Mac `readinglist_e2e_mac.sh`. Reading list sync with two installs: `sync/sync_readinglist_e2e.ps1 -Server <throwaway>` (RL-002). Needs a dev build and node.js | local (one window, about 2 min) |

All scripts are Windows PowerShell 5.1 compatible (they also run under PowerShell 7). Scripts that launch Veyra:

* take `-ExePath` (default `out\win-x64-release\app\Release\veyra.exe` relative to the repo root, which is what `tools/build.ps1 -Config Release` produces); every script that drives a `--veyra-*-test` switch, the fixture server or another test helper needs a **test build** (`out\win-x64-dev\...`): release builds do not contain that code;
* always launch with a fresh profile, `--veyra-user-data-dir=<new temp dir>`, and abort (killing the launched tree) if the build does not create `<dir>\Default` (a build that ignores the switch would otherwise run on your real profile);
* only inspect and kill processes in the tree of the browser PID they started (parent PID plus creation time), so a Veyra you are using at the same time is left alone;
* close Veyra gracefully (`CloseMainWindow`), force-kill their own tree only as a fallback, and delete the temp profile afterwards;
* reject unknown parameters (`[CmdletBinding()]`), so a typo does not silently fall back to the default exe.

Shared helpers live in `security/VeyraTestCommon.psm1`.

**Run everything (Windows)**: `tools\test\run_all_win.ps1` runs every e2e suite one after another (one window at a
time) and writes `<suite>.log` (UTF-8) plus `summary.txt` (exit code per suite) to `-LogDir`. Parameters: `-ExePath`
(default main's dev build `E:\veyra_wt\main_dev`), `-LogDir`, `-TmpRoot`, `-Only a,b`, `-UserPrefix veyratest-<name>`
(names the sync test accounts), `-TestServer` (the throwaway sync server `agent_tools_srv` needs, default
`http://100.74.232.97:8791/`: without one answering `/healthz` that suite is reported `SKIPPED` with how to start it).
Suites on the live sync server are spaced 70 s apart (its rate limit). Example for a helper's build:
`powershell -File tools\test\run_all_win.ps1 -ExePath E:\veyra_wt\<name>\app\Release\veyra.exe -LogDir E:\veyra_wt\e2e_<name> -UserPrefix veyratest-<name>`.

## Local fixtures (TST-004)

No test depends on an external website. The script-driven suites start their own node fixture servers
(`omnibox/fixture_server.mjs`, `privacy/privacy_server.js`, `memory/memory_server.js`, `update/feed_server.js`,
`perf/corpus_server.js`, all 127.0.0.1 only) or serve pages from a request handler (`shields`). The built-in switches
`--veyra-self-test`, `--veyra-profile-test`, `--veyra-private-test` and `--veyra-perf-test` use the **built-in
loopback fixture server** (`app/core/test_fixtures.cc`): a `CefServer` on `127.0.0.1:<random port>`, started only
when one of those switches (or `--veyra-test-fixtures[=<port>]`) is given, serving generated pages only
(`/page?title=..&cookie=..` with a `Set-Cookie` header and a cacheable response, `/perf/tab`, `/corpus/<n>`). It is
real HTTP through Chromium's network stack, and `127.0.0.1` is a potentially trustworthy origin, so cookies,
localStorage, IndexedDB and Cache Storage behave as on an HTTPS site. The tabs / window / palette tests use data:
URLs. Not converted (screenshot helpers, not tests): `--veyra-tabs-test=demo` and `--veyra-window-test=demo*` still
open public sites for realistic favicons.

### `privacy/selftest_offline.ps1`

```powershell
./tests/privacy/selftest_offline.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe -WorkDir D:\VeyraCache\t   # exit 0 = PASS
```

Runs `--veyra-self-test`, `--veyra-profile-test`, `--veyra-private-test` and `--veyra-palette-test` (`-Tests` picks),
each with a fresh profile and `--log-net-log=<profile dir>.netlog.json` (outside the profile, because the private test
scans the profile for its token). Passes only if every test reports success in its log **and** the NetLog, analysed
by `privacy/netlog_idle.ps1 -AnalyzeNetLog` with the idle check's rules (loopback, localhost and internal schemes are
not external; `allowed_hosts.txt` stays empty), shows no external host. The only remaining non-loopback item is
Chromium's IPv6 reachability probe (a UDP connect to `2001:4860:4860::8888` that sends no data), classified as before.
The first run found a real leak: a new profile fetched the Translate ranker model from `www.gstatic.com`; it is now
disabled (`TranslateRankerQuery`/`TranslateRankerEnforcement` features, `translate.enabled` pref).

## Security (SEC-001, SEC-002, SEC-003; TST-006)

### `security/scan_forbidden_switches.ps1`: static scan

```powershell
./tests/security/scan_forbidden_switches.ps1            # exit 0 = clean, 1 = hits
```

Scans `app/` sources (C/C++/ObjC, headers, plists, `.in`, CMake) and every `CMakeLists.txt`, `*.cmake` and CMake preset file outside `out/`, `build/`, `third_party/`, `node_modules/`, `.git/` for `--no-sandbox`, `--disable-web-security`, `--ignore-certificate-errors`, `--allow-running-insecure-content`, `--disable-site-isolation-trials`, `--remote-debugging-port`, `--single-process` and `--disable-gpu-sandbox` (with or without the leading `--`, since `AppendSwitch` takes bare names), plus `no_sandbox = true|1` and `USE_SANDBOX ... OFF`.

To allow a hit (test-only code), put this on the same line:
`// veyra-allow-forbidden-switch: <reason>`. The reason must not be empty. Allowed hits are still printed.

Remote debugging is stricter (TST-003): `--remote-debugging-port` may appear only in `app/core/test_hooks.cc`, and a
line that appends it must be inside `#if VEYRA_TEST_HOOKS`; the CefSettings field `remote_debugging_port` is never
allowed; a configure preset whose name contains `release` must not set `VEYRA_TEST_HOOKS` or
`VEYRA_UPDATE_TEST_HOOKS` to ON.

### `security/check_test_code.ps1`: no test code in release builds (SEC-003, R16)

```powershell
./tests/security/check_test_code.ps1                                                   # sources only
./tests/security/check_test_code.ps1 -BinDir out\win-x64-release\app\Release           # + release veyra.dll: none
./tests/security/check_test_code.ps1 -BinDir out\win-x64-dev\app\Release               # + test build: present
```

Self-tests (`*_selftest.cc`), the loopback fixture server (`app/core/test_fixtures.cc`), synthetic input
(`app/platform/*/page_test_*`, `WindowFrame::*ForTest`) and every test switch are compiled only with
`VEYRA_TEST_HOOKS` (audit 2026-11-25 F7). Sources: `app/CMakeLists.txt` adds the test files only inside
`if(VEYRA_TEST_HOOKS)`, and in every other file under `app/` (the launcher excluded: its install options belong to a
separate binary) each line naming a test switch (`veyra-...-test`, `veyra-test-...`, `veyra-...-demo`, and the helper
switches listed in the script: `--veyra-download-dir`, `--veyra-log-urls`, `--veyra-alloy-tabs`, ...) or including a
test-only header must be inside `#if VEYRA_TEST_HOOKS` (`#if VEYRA_UPDATE_TEST_HOOKS` for the update test switches).
Binary: every test switch name found in the sources is looked up in `veyra.dll`; a build without test hooks must
contain none, a test build must contain the self-test switches (proves the scan works). The build type comes from
`out/<preset>/CMakeCache.txt` (`-TestHooks On|Off` overrides). Kept in release builds on purpose:
`--veyra-user-data-dir`, `--veyra-profile`, `--veyra-create-profile`, `--veyra-private-window`, `--veyra-new-window`,
`--veyra-start-url(s)`, `--veyra-perf-markers` (timestamps in the log only), the update feed/channel switches and the
installer's options.

### `security/check_remote_debugging.ps1`: SEC-003 / TST-003 at runtime

```powershell
./tests/security/check_remote_debugging.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe       # test build
./tests/security/check_remote_debugging.ps1 -ExePath out\win-x64-release\app\Release\veyra.exe   # release build
```

1. `--remote-debugging-port=<p>` (Chromium's own switch) must open nothing, in every build: `app/core/test_hooks.cc`
   strips `remote-debugging-port`, `-pipe`, `-address`, `-io-pipes` and `remote-allow-origins` from the browser's
   command line before Chromium reads it.
2. `--veyra-test-remote-debugging-port=<p>`: in a build configured with `-DVEYRA_TEST_HOOKS=ON` (the `win-x64-dev` and
   `*-debug` presets) `http://127.0.0.1:<p>/json/version` must answer with a `ws://127.0.0.1:<p>/...` debugger URL and
   the port must be bound to 127.0.0.1 only; in a release build nothing may listen. The build type comes from
   `out/<preset>/CMakeCache.txt` (`-TestHooks On|Off` overrides).

Playwright / CDP clients attach with `chromium.connectOverCDP('http://127.0.0.1:<p>')` to a test build started as
`veyra.exe --veyra-user-data-dir=<temp> --veyra-test-remote-debugging-port=<p>`.

### `security/check_hardening.ps1`: BLD-007

```powershell
./tests/security/check_hardening.ps1 -BinDir out\win-x64-release\app\Release [-IncludeCef] [-CrossCheck]
```

Reads the PE headers itself (no Visual Studio tools needed) of `veyra.exe`, `veyra.dll`, `veyra_launcher.exe` and
`veyra_release_tool.exe` and fails unless each has ASLR (`DYNAMIC_BASE`), high-entropy ASLR, DEP (`NX_COMPAT`),
Control Flow Guard (`GUARD_CF` + instrumented load config), a `/GS` security cookie and CET shadow-stack
compatibility (`/CETCOMPAT`). `-IncludeCef` lists CEF's binaries too (informational), `-CrossCheck` prints
`dumpbin`'s view. The flags come from `cmake/VeyraHardening.cmake`. Before this change veyra.dll, the launcher and the
release tool had no CFG and no CET flag (veyra.exe is CEF's prebuilt bootstrap and already had both).


### `security/check_sandbox.ps1`: runtime check

```powershell
./tests/security/check_sandbox.ps1 -ExePath D:\VeyraCache\test-build\veyra.exe
```

Launches Veyra, waits for the window plus `-SettleSec` (5), enumerates the launched process tree and prints PID / kind / integrity level / AppContainer / restricted token / verdict. Exit 1 if:

* any command line contains a forbidden switch (list above) or `--disable-features=` with `SitePerProcess` / `IsolateOrigins`;
* a renderer is not **Untrusted** (or **Low inside an AppContainer**);
* the GPU process is **Medium** or above;
* a utility process other than the network service is **Medium** or above;
* a renderer/GPU/utility token cannot be read, or no renderer / GPU process exists.

The network service at Medium is a **WARN**. CEF 158 runs it unsandboxed on this machine; compare with Chrome 158 before deciding.

Baseline (2026-11-21, i5-8600K, test build): browser Medium; 4 renderers + storage service Untrusted (restricted); GPU Low (restricted); network service Medium (WARN). Result: PASS with 1 warning.

## Privacy (PRIV-003 partial, PRIV-001/002/004 evidence; TST-007)

### `privacy/netlog_idle.ps1`

```powershell
./tests/privacy/netlog_idle.ps1 -ExePath D:\VeyraCache\test-build\veyra.exe -IdleSec 120 -ReportOnly
./tests/privacy/netlog_idle.ps1 -AnalyzeNetLog C:\path\netlog.json   # re-analyse a saved log
```

Launches with `--log-net-log=<temp>\netlog.json --net-log-capture-mode=Default`, idles `-IdleSec` (default 120) seconds and closes gracefully so the JSON is finalized. If the browser had to be killed, the file is repaired best-effort. It then parses the NetLog, using the file's own `constants.logEventTypes`, and reports:

* **contacted hosts/addresses**, taken from host-like params (`url`, `host`, `group_name`, `address`, ...) of request, DNS, stream, socket and connect events;
* the URL list from `URL_REQUEST_START_JOB`, with query strings elided;
* **mentioned only** hosts, which are not contacts and are not flagged: DNS aliases, server-advertised QUIC ORIGIN frames, cached server properties, cookie keys, and our own local addresses.

Excluded: `veyra://` and other internal schemes, localhost and loopback. IP addresses are classified as `dns-server (OS config)`, `resolved (see host names)`, `udp-connect-no-data (IPv6 reachability probe)` (Chromium's UDP connect to `2001:4860:4860::8888` that sends no packets) or `UNEXPECTED`.

Hostnames are compared against `privacy/allowed_hosts.txt`, which must stay **empty** until a Veyra-owned endpoint is implemented and listed in `docs/NETWORK_ENDPOINTS.md`. Exit 1 on unexpected hosts unless `-ReportOnly`. `-KeepNetLogAs <path>` keeps the raw log.

`-StartUrl` defaults to `about:blank`. Veyra currently ignores URLs on the command line, so other values only print a warning.

**Current status: fails.** It is not in CI yet. The first run (2026-11-21, test build, fresh profile, 120 s idle) contacted these hosts:

* `update.googleapis.com`: 7 component-updater POSTs to `/service/update2/json`
* `edgedl.me.gvt1.com`: component download
* `clients2.google.com`: `/time/1/current`, network time
* `www.google.com`: `/async/folae`

All of this happens despite `--disable-background-networking`. These must be disabled (PRIV-001/004) rather than allow-listed.

Update (2026-11-21): with the switches and features in `app/core/veyra_app.cc`, the idle run **passes** at 120 s and at 600 s. The only remaining contact is the IPv6 probe, which sends no data. See `docs/NETWORK_ENDPOINTS.md`, "Phase 1 idle capture results", for which setting removed which host. The full PRIV-003 run, which also opens the NTP and settings, is still to do.

### `tabs/tabs_e2e.ps1` — `veyra.exe --veyra-tabs-test=<phase>` (TAB-001/002/004/005/006, PIN-001/002, GRP-001..003, MEM-006)

In-app end-to-end check of the tab strip (`app/core/tabs_selftest.cc`), offline (data: test pages). The script runs
three phases on one fresh profile, then a fourth on another:

1. `setup`: pin two tabs, create a group, reorder, drag into and out of the group, favicon of a page with a data:
   icon, mute/unmute, duplicate + close duplicates, move a tab to a new window (same browser identifier, no new
   load, the script-set title kept, its native window inside the new window's container), close others there (the
   pinned tab stays), collapse the group, startup mode "restore", quit.
2. `restore`: both windows restored with pinned tabs, the collapsed group (name, color) and favicon placeholders;
   only each window's active tab has a browser until another one is activated (MEM-006); startup mode "new tab page".
3. `pinned`: only the pinned tabs of both windows are back, in one window, before an active new tab page (PIN-002).
4. `ui`: the real sidebar driven by synthetic DOM events (no OS input): tab menu "Pin", group menu rename +
   collapse, drag a row, Delete key, drag a row into the pinned grid, "Add to new group" with a name; the native
   strip must follow.

`TABSTEST ... PASS|FAIL` lines in `veyra_debug.log`; each run exits with code 0 only if every check passed.
`--veyra-tabs-test=demo` (or `demo-dark`) opens a sidebar with pinned tabs and colored groups for screenshots
(network needed for the favicons) and quits after 25 s.

```powershell
./tests/tabs/tabs_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe [-WorkDir <dir>]
```

### `tabs/linkopen_e2e.ps1`, `tabs/linkopen_e2e_mac.sh` — `--veyra-linkopen-test` (TAB-015)

What a plain click on a link does (`app/core/linkopen_selftest.cc`; rules `app/core/link_open_rules.h`), offline:
pages from the built-in loopback fixture server (`/link/opener`, `/link/target`, `/link/download`, `/link/empty`),
clicks and Enter as DevTools Input events into the tab (trusted input with a user activation, not OS input), one
fresh profile, downloads into the run's own folder (`--veyra-download-dir`). With the default "Open in a new tab": a
plain click opens the link in a new active tab right after the opener (before a tab that was already after it), the
opener unchanged; closing it returns to the opener; Ctrl+click and middle click open background tabs, target=_blank
a foreground tab as before; a fragment link, a GET form, a script navigation after a click, an SPA link
(preventDefault + pushState) and a javascript: link stay in the tab; a download link and a 204 link leave no empty
tab (and the file arrives); an href the page rewrites when the button goes down opens the new URL; a double click opens
one tab; Enter on a focused link opens a new tab. Then "Open in the same tab" (in place; Back stays in place) and
"New tab only for other sites" (127.0.0.1 -> 127.0.0.1 stays, 127.0.0.1 -> localhost opens a new tab).
On macOS a last plain click goes through AppKit (an NSEvent posted to Veyra's own window).
`LINKTEST ... PASS|FAIL` lines; exit code 0 only on pass. `-AlloyTabs` runs it with Alloy-style tabs on Windows (the
macOS tab style).

```powershell
./tests/tabs/linkopen_e2e.ps1 -ExePath E:\veyra_wt\<name>\app\Release\veyra.exe [-AlloyTabs]
```

```sh
tests/tabs/linkopen_e2e_mac.sh ~/<clone>/out/mac-arm64-dev/app/Release/Veyra.app
```

### `window/lasttab_e2e.ps1`, `window/lasttab_e2e_mac.sh` — `--veyra-lasttab-test=close|restore|pinned|pinnedverify|keeprunning` (TAB-001, WIN-001, TAB-003, STR-002, INC-001, PIN-001, PIN-002)

Closing the last tab closes the window and the last window quits Veyra (`app/core/lasttab_selftest.cc`), offline
(data: pages), no input posted at all (tabs close through Veyra's own commands, the last one through the Close tab
command, i.e. Ctrl/Cmd+W). The first four phases run on one fresh profile, `keeprunning` on another:

1. `close`: startup mode "restore"; a second window survives "Close other tabs" and closes with its last tab while
   the first stays; a third window closes when all of its tabs close at once and is listed in recently closed as one
   window; a private window closes with its only tab; the macOS-only keep-running setting (Windows: refused, 409).
   Then the first window's tabs are closed one by one.
2. `restore`: the window comes back with the tab it had when its last tab closed; the tabs closed before it are
   listed as closed tabs, the closed windows still as windows; nothing else comes back. With a pinned tab, closing
   one of two unpinned tabs keeps the window; closing the last unpinned tab closes it (startup mode "new tab page").
3. `pinned`: the pinned tab is back before the new tab page; a second window with a pinned and an unpinned tab closes
   when its unpinned tab closes (Ctrl/Cmd+W), the first is untouched; closing the new tab page quits.
4. `pinnedverify`: all three pinned tabs are back (the closed window's one too, carried in the session).
5. `keeprunning`: macOS with the setting on: the window closes, the app keeps running without one, a new window
   opens (the Dock icon's path), closes with its last tab, and Quit with no window quits. Windows: refused, quits.

The self-test never quits the app itself: after `LASTTABTEST RESULT PASS` it closes the last tab, and the script
requires the browser process to exit by itself within `-ExitSec` (15) seconds (Windows: also exit code 0).

```powershell
./tests/window/lasttab_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe
```
```sh
tests/window/lasttab_e2e_mac.sh out/mac-arm64-dev/app/Release/Veyra.app
```

### `session/session_e2e.ps1`, `session/session_e2e_mac.sh` — `session_cdp.mjs`, `--veyra-crashreport-test` (SES-001, SES-003, WIN-004, TAB-014, REL-011)

Tabs always come back, and a crash says so once. One fresh profile, a loopback page server, the test-only CDP port
(`window.stateTest`, `window.noticeTest`, `reliability.crashTest`: `VEYRA_TEST_HOOKS` only), never OS input:

1. `setup`: a profile that never chose gets "continue where you left off"; two windows with a pinned, a grouped
   (name, color, collapsed), a renamed (double-click in the row, typed, Enter), a muted and a ghost tab, a set
   width, a hidden tab panel; then `app.quit` (Ctrl+Q / Cmd+Q).
2. `afterquit`: all of that came back; a change, then the browser process crashes (a real crash).
3. `aftercrash`: all of it again; the notice "Veyra closed unexpectedly" (once) and its Save report write a zip (path
   from the test switch, no dialog) that the script checks: valid CRCs, `report.txt` (version, process, OS, module
   build ids), `log.txt` (the crashed run's, no URLs), the minidump. Windows: a change, then `WM_QUERYENDSESSION` +
   `WM_ENDSESSION` to Veyra's session-end window and a kill (what Windows does at shutdown).
4. Windows `afterend`: the last change came back, the run counted as clean, no second notice.

Crashpad needs `crash_reporter.cfg`: placed next to `veyra.exe` (macOS: in the bundle) for the run and removed
again; Windows redirects the dumps into the profile (`BREAKPAD_DUMP_LOCATION`), macOS writes them there anyway. A
crash may show macOS's own "quit unexpectedly" dialog on the Mac.

```powershell
./tests/session/session_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe -WorkDir E:\veyra_wt\tmp
```
```sh
tests/session/session_e2e_mac.sh out/mac-arm64-dev/app/Release/Veyra.app
```

### `tabs/rename_e2e.ps1`, `tabs/rename_e2e_mac.sh` — `rename_cdp.mjs` (TAB-014, TAB-018)

Renaming a tab every way: a double-click on the title of a loaded and of a sleeping tab that are not active, the tab
menu, the command palette ("Rename tab"); the name field must keep the keys for 1.5 s (the 0.2.9 macOS bug: the
activated tab's page took them), the name must win over the shortened title and survive a reload and a navigation.
macOS: real NSEvents posted to Veyra's own window (`window.macInputTest`), and the first responder must be the
sidebar's view; Windows: DevTools input into the sidebar page.

### `window/fullscreen_e2e.ps1`, `window/fullscreen_e2e_mac.sh` — `fullscreen_cdp.mjs` (WIN-005)

A video's full screen inside a full screen window: in the system full screen (`window.stateTest {setFullscreen}`,
the green button's way) and in Veyra's own (F11 / Ctrl+Cmd+F), leaving the page's full screen keeps the window in
full screen; a normal window goes back to normal. macOS: the page's request comes from a real posted click
(DevTools-made requests are refused there), and full screen does not work while the screen is locked.

### `window/popupclose_e2e.ps1` — `--veyra-popupclose-test[=unguarded]` (Windows; REL crash fix 2026-11-26)

Closing a tab while its page's `<datalist>` / autofill popup is shown or fading out must not crash
(`app/core/popupclose_selftest.cc`; why: `app/platform/win/tab_close_guard_win.h`). Six cycles on a fresh profile,
offline (a data: page): the popup is opened over the DevTools protocol (focus emulation, the field focused, Down; no
OS input), then the tab closes through CloseTab (Ctrl+W path), after the page dropped the focus, or in the background while its popup still fades; a last cycle closes the whole window while the popup fades. Needs `POPUPCLOSETEST RESULT PASS` and exit code 0. `-Unguarded` first runs
the old behavior (the tab's browser closed at once), which is expected to crash: proof that the test reaches the
bug (`-RequireUnguardedCrash` makes that a pass condition).

```powershell
./tests/window/popupclose_e2e.ps1 -ExePath E:\veyra_wt\<name>\app\Release\veyra.exe [-Unguarded]
```

### `window/footer_e2e.ps1` + `footer_cdp.mjs` — test CDP port, `--veyra-test-network-offline` (UI-042)

The sidebar footer never overlaps itself. Two runs on fresh profiles: offline (the network feature reports offline
whatever the OS says; the machine's network is untouched) and online. Over the test-only CDP port the sidebar is set
to 264 px (default), 250 px, 200 px (minimum) and the collapsed rail; each time the visible parts (logo, profile,
Offline pill, Stash, ambient + chevron, settings) must not overlap or leave the footer; offline, the full pill shows at
264 px (also after the rail) and the icon pill at 200 px. `-ShotsDir` saves the sidebar and a 3x zoom of its footer.

```powershell
./tests/window/footer_e2e.ps1 -ExePath E:\veyra_wt\<name>\app\Release\veyra.exe [-ShotsDir E:\veyra_wt\<name>-shots]
```

### `profiles/picture_e2e.ps1` + `picture_cdp.mjs` — test CDP port (PRF-003)

Profile pictures, 45 checks on a fresh profile (temp folder under `E:\veyra_wt\tmp`). Settings › Profiles ›
Customize › Picture opens the editor; a text file named `.png` and a PNG whose header announces 400 megapixels are
refused; a generated 1200 x 800 PNG is chosen (`DOM.setFileInputFiles`, the path a file dialog returns), zoomed with
the wheel, `+`, the slider (End, Home, PageUp), moved by dragging and arrow keys, reset with `0`, saved. The browser
then holds a 256 x 256 WebP data URL without metadata; the footer, the profile menu and Settings show it; a private
window shows the letters; a file dropped on the editor (CDP drag events) loads; Escape keeps the saved picture;
Remove brings the letters back; a forged picture from the page gets 400. `-ShotsDir` saves the editor (empty, crop
light and dark, drag over), the footer (light, dark), the menu and the settings section. Sync of the picture: unit
tests `SyncProfiles.Picture*` and the simulation.

```powershell
./tests/profiles/picture_e2e.ps1 -ExePath E:\veyra_wt\<name>\app\Release\veyra.exe [-ShotsDir E:\veyra_wt\redesign-shots\profilepic]
```

### `extensions/extension_popup_e2e.ps1` — `veyra.exe --load-extension=<fixture> --veyra-extpopup-test=<screenshot dir>` (EXT-001, EXT-003, EXT-009)

One run on a fresh profile with the fixture extension `tests/fixtures/extensions/popup_size` (an MV3 action popup that
reports its content size and grows when its button is pressed; its manifest `key` fixes the id). For the light and the
dark theme the test clicks the fixture's sidebar button through the sidebar page and checks: window size = the page's
content size (±3 px, no scrollbars) also after the content grew, right of the sidebar and top-aligned with the button,
on screen, rounded corners + border + shadow, opaque after the fade-in, theme background, keyboard focus; then Esc, the
button while open, a press on the button (focus loss) + its click, and a click outside (the browser window takes the
focus) close it. Screen captures around the popup are saved as PNG (`-ScreenshotDir`). The popup windows appear on
screen for a moment; no input is sent to the desktop. The run uses `--disable-backgrounding-occluded-windows` (like
`tabs_e2e.ps1`) so that other windows covering the test window do not stop the popup page from rendering;
`-RealOcclusion` leaves it out (as users run Veyra).

```powershell
./tests/extensions/extension_popup_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe [-ScreenshotDir <dir>]
```

### `memory/memory_e2e.ps1` — `veyra.exe --veyra-memory-test=<base url>` (MEM-001..004, MEM-006, INC-001)

In-app end-to-end check of sleeping tabs (`app/core/memory_selftest.cc`), offline: `memory/memory_server.js` serves
generated test pages on 127.0.0.1 and ::1 only (node.js needed). The memory feature runs in test mode ("auto" = 4 s).
Checks: timeout sleep (plain page, a scrolled tall page, an internal page) keeping title and favicon; the active
tab, a pinned tab, a never-sleep site (`localhost`), a page playing (silent) audible media, an edited form field, a
beforeunload page the test typed into (`SendKeyEvent`, through `OnPreKeyEvent`) and a fake-camera page stay awake,
a beforeunload page without typing sleeps; wake on activation with the scroll position back; simulated memory
pressure (`platform::SimulateMemoryPressure`) sleeps the two least recently used eligible tabs; "Sleep tab" (also on
the media tab), "Sleep other tabs" and `tab.sleep` on the active tab; a private window's tab sleeps and wakes, and
afterwards the script scans every profile file (the debug log excepted) for that page's token. Chromium test
switches: `--autoplay-policy=no-user-gesture-required`, `--use-fake-ui-for-media-stream`,
`--use-fake-device-for-media-stream`. `MEMTEST ... PASS|FAIL|SKIP|INFO` lines; exit code 0 only on pass.
`--veyra-memory-hold` pauses 25 s after the manual commands (screenshots).

`memory/measure_sleep.ps1` measures renderer memory with N loaded, frozen and sleeping tabs (`--veyra-memory-measure=<n>`,
optionally `-Urls` for real pages); results in `docs/PERF_REFERENCE.md`.

```powershell
./tests/memory/memory_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe [-WorkDir <dir>]
./tests/memory/measure_sleep.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe -Tabs 10 [-WorkDir <dir>]
```

### `basics/basics_e2e.ps1` — `veyra.exe --veyra-basics-test=<base url>` (CTX-001, CTX-002, PRF-005, DND-001, DND-002, UI-032, UI-030, TAB-007)

In-app end-to-end check of the page basics (`app/core/basics_selftest.cc`), offline: `basics/basics_server.js`
serves the fixture pages on 127.0.0.1 (node.js needed); a second profile is created and the profile's search engine
points at the fixture. No OS input: right-clicks are DevTools `Input.dispatchMouseEvent` calls into the tab's
renderer (Chromium's real context-menu path), the menu item is picked through the CEF callback instead of being
shown, drops call the OLE drop target Chromium registered for its own window (`app/platform/page_test.h`), file
dialogs and permission prompts are answered by the test handlers (deny: no notification is ever shown). Checks:
menu contents for a link, image, selection, text field (incl. a misspelled word: OS suggestion picked, word
corrected) and page; routing of "open link in new tab / new window / private window / profile", image in new tab,
engine search, view source, no stray Chromium window; Save as asks for a file; Inspect opens DevTools; spell-check
prefs; tab-modal JavaScript dialog (no window of its own, other tab and sidebar usable), "Block dialogs from this
page" (suppressed, survives reload, ends on another site), beforeunload; Notification API + permission prompt;
file drop on a page (opens a tab), upload drop zone (DND-002), link / text / file dropped on the sidebar; 100 tabs
(list scrolls, active tab in view on activation and Ctrl+Tab, scroll frame times logged). The script then checks the
NetLog for spell-check requests (none allowed) and lists other hosts as info. Runs with
`--disable-features=CalculateNativeWinOcclusion`: a test window behind other windows counts as hidden otherwise (no
context menus, no animation frames). `--veyra-basics-demo=<menu-link|menu-image|menu-selection|menu-editable|
menu-page|dialog>[,dark|light]` shows one native menu or dialog for screenshots.

```powershell
./tests/basics/basics_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe [-WorkDir <dir>]
```

### `reliability/reliability_e2e.ps1` — `veyra.exe --veyra-reliability-test=main|restored|applied` (REL-002..005, REL-009, SES-004..006, SES-010)

In-app end-to-end check of reliability and diagnostics (`app/core/reliability_selftest.cc`), offline, three runs on
one profile: maintenance (`quick_check` + backups) and rotation to 7, disk full injected into `session.db` (notice
once, file intact, snapshot written after the cap is lifted), a looping page (hung-page notice, Wait asks again,
Close page shows the crashed page; input is posted to the browser's own window), `chrome://crash` (crashed page and
a local crash report), `chrome://gpucrash` three times (pages still load, each restart counted, then the "Turn off
hardware acceleration" notice, whose button saves the choice; SES-005), a Shields list update that fails (404 from
the loopback fixture server: no notice, pages still load; REL-004); then the script damages `bookmarks.db` and the
next run checks it was restored from the backup with its bookmark and the notice, schedules a restore of
`history.db` through the settings bridge, checks it started with `--disable-gpu` and turns hardware acceleration back
on; the third run sees the restore applied and no `--disable-gpu`. The main run records a NetLog: no remote request
allowed. `--disable-backgrounding-occluded-windows` keeps a covered test window "visible" for Chromium.
`-CrashReports` places `resources/crash_reporter.cfg` next to the tested exe for the run (dev builds have none);
`BREAKPAD_DUMP_LOCATION` always points into the test profile. `-ScreenshotScript <capture.ps1>` saves the notices
and the settings System section; `-Phases hung` / `-Phases gpu` run one check alone. `RELTEST ... PASS|FAIL|SKIP`.

```powershell
./tests/reliability/reliability_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe [-WorkDir <dir>] [-CrashReports]
```

### `veyra.exe --veyra-profile-test` (PRF-001, PRF-007)

In-app end-to-end check of profile isolation (ADR-0011), always with a fresh `--veyra-user-data-dir`. From the
first (Default) window it creates profile B, opens a window in it on a loopback fixture page
(`http://127.0.0.1:<port>/page?...&veyra_profile_test=<token>`, whose response also sets a cookie),
sets a cookie and a pref there, and checks: B has its own request context and directory, the Default profile's cookie
store, history and prefs do not see B's data, typed-text search uses each window's own engine, B's Veyra databases
are in B's directory and the Default ones do not contain the token, closing B's window unloads B (history flushed to
B's `history.db`), and deleting B removes its directory. `PROFILETEST ... PASS|FAIL` lines in `veyra_debug.log`; the
process exits with code 0 only if every check passed. Offline (built-in loopback fixture server).

```powershell
out\win-x64-dev\app\Release\veyra.exe --veyra-profile-test --veyra-user-data-dir=<new temp dir>
```

Related switches: `--veyra-profile=<name or dir>` opens the startup window in that profile;
`--veyra-create-profile=<name>` creates it first if missing.

### `privacy/privacy_e2e.ps1` — `veyra.exe --veyra-privacy-test=<port>[:verify]` (PRIV-010/014/015, SEC-021..025, PERM-003/006/007, INC-007)

In-app end-to-end check of the privacy and security defaults (`app/features/privacy/privacy_selftest.cc`) against a
local fixture server (`privacy/privacy_server.js`, node, 127.0.0.1 and [::1] only; `http://127.0.0.1:<port>` is the
first party and `http://localhost:<port>` a second site: both are potentially trustworthy, so `SameSite=None; Secure`
cookies work over plain HTTP; no external host, no certificate). Checks: Chromium pref read-backs (third-party cookie
mode, WebRTC policy, pop-up and mixed-script defaults), secure DNS set / read back / invalid template refused /
restored through the bridge; in the fixture page: first-party cookie works, third-party cookies blocked
(`document.cookie`, `Set-Cookie`, `Cookie` header), cross-origin `Referer` capped to the origin even with
`referrerPolicy: 'unsafe-url'`, WebRTC candidates without an address, `window.open` without a gesture blocked and no
tab opened, `file://` fetch and frame blocked, external protocols (custom, `search-ms:`, `mailto:`) reach Veyra's
policy with the expected decisions (test mode never hands anything to the OS); then a cookie rule and a pop-up
exception are set through the bridge and the page reloads: third-party cookies work and the pop-up opens as a tab;
a `file://` page cannot read its neighbour; the cookie viewer lists both sites, deletes one, the site page reports
permissions and storage usage. A second run (`:verify`) checks that the camera block, pop-up exception and cookie
rule survived the restart. `-Private` runs the page checks in a private window (no viewer / persistence part).
`PRIVACYTEST ... PASS|FAIL` lines in `veyra_debug.log`; `--veyra-privacy-test-keep` leaves the browser open.
`--veyra-privacy-demo=light|dark` (fresh profile, with `--veyra-start-url=veyra://settings/site/`) fills sample
exceptions and cookies for screenshots.

Not covered: mixed content behaviour (needs an HTTPS fixture; only Chromium's default setting is read back),
Chromium's "Open <app>?" dialog and Veyra's mailto confirmation (test mode never launches), DoH traffic itself.

```powershell
./tests/privacy/privacy_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe -WorkDir D:\VeyraCache\t [-Private]
```

### `privacy/fingerprint_e2e.ps1` / `fingerprint_e2e_mac.sh` (PRIV-010, PRIV-013, PRIV-018 survey, PRIV-021, PRIV-023)

What a web page can learn about Veyra, or make it send. Starts Veyra on a fresh profile with the test-only CDP port
and `--veyra-start-url=about:blank`; `privacy/fingerprint_cdp.mjs` serves its own pages on `127.0.0.1` (the site) and
`localhost` (a second site) and drives the tab with `Page.navigate`/`Runtime.evaluate` (no desktop input, no outside
host). PASS/FAIL: `Sec-GPC` and `navigator.globalPrivacyControl`; no `X-Client-Data`; UA and client hints name no
Veyra/CEF; `navigator.webdriver` false; no page-visible global, DOM marker or custom element of Veyra; common
built-ins native; media devices without permission carry no names/ids (one per kind); an `<a ping>` click sends no
ping; a third-party frame's localStorage is partitioned. INFO lines: headers, navigator, high-entropy hints, screen,
time zone, canvas/audio stability, WebGL renderer, detectable fonts, battery, voices, Privacy Sandbox APIs, adopted
style sheets, permission states. Optional JSON report.

```powershell
./tests/privacy/fingerprint_e2e.ps1 -ExePath E:\veyra_wt\<name>\app\Release\veyra.exe [-ReportJson out.json]
# macOS: sh tests/privacy/fingerprint_e2e_mac.sh [path/to/Veyra.app] [report.json]
```

### `privacy/autoplay_e2e.ps1` — `veyra.exe --veyra-autoplay-test=<port>[:verify|:private]` (MED-005)

In-app end-to-end check of the autoplay policy (`app/features/privacy/autoplay_selftest.cc`) against the privacy
fixture server (`/autoplay/page.html`: an unmuted `<video autoplay>`, a muted one, and a probe whose `play()` is
called without a gesture; the media is silent WAV, so nothing is heard). Checks: Chromium prefs and the default read
back; by default the unmuted video stays paused, `play()` rejects with `NotAllowedError` and the muted video plays;
after a click on the page (DevTools `Input.dispatchMouseEvent` into the tab, no OS input) the page may play with
sound; default `allow` lets the unmuted video autoplay; site `block` behaves like the default; site `allow` puts the
site on `media.autoplay_whitelist` and its unmuted video autoplays; a private caller gets 403; the second site stays
blocked even with a seeded high Media Engagement Index. `:verify` (second run) checks the rule survived a restart and
that resetting the site empties the allowlist. `-Private` runs the default checks in a private window and checks that
the normal profile's `allow` applies there. `AUTOPLAYTEST ... PASS|FAIL` lines in `veyra_debug.log`.

Not covered: autoplay in cross-origin frames, Web Audio (`AudioContext`) autoplay, the settings page UI itself.

```powershell
./tests/privacy/autoplay_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe [-Private]
```

### `settings/settings_e2e.ps1` — veyra://settings/ over the test CDP port (UI-020, UI-022, A11Y-002, PERM-003)

Starts a test build (`VEYRA_TEST_HOOKS`) on a fresh profile with `--veyra-start-url=veyra://settings/` and
`--veyra-test-remote-debugging-port` (TST-003); `settings/settings_cdp.mjs` (Node, global `WebSocket`) drives the page
with CDP mouse and key events into the page only. Checks: every navigation entry opens its section in the same page
instance (regression for the router remounting the page on the popstate of a hash navigation), aria-current on the
active entry, Back / Forward, deep links to rows (`#webrtc`, `#system-gpu`), search (matching rows only, highlighted,
Escape clears), arrow keys and Enter in the navigation, "All sites" to `veyra://settings/site/` (autoplay default) and
back, the horizontal navigation bar at 600 px, no script errors. `-ShotsDir` saves a screenshot of every section.
The pure parts (routes, section registry, deep links, search) are unit tests: `ui/tests/settings.test.mjs`.

```powershell
./tests/settings/settings_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe [-ShotsDir D:\Temp\shots]
```

### `clipguard/clipguard_e2e.ps1`, `clipguard_e2e_mac.sh` — `clipguard_cdp.mjs` (SAFE-004)

Clipboard command warning (ADR-0018), offline. A fresh profile with the test-only CDP port; `clipguard_cdp.mjs`
serves a fixture page at `http://clip.localhost:<port>/` (loopback) whose buttons copy a hidden command (clipboard
API and `execCommand('copy')`; the owner's ClickFix sample with its address written as 2130706433 = 127.0.0.1), an
install command and harmless text. Buttons are clicked with DevTools `Input.dispatchMouseEvent` into the page
(trusted, never OS input); full screen is entered with `Runtime.evaluate` and a user gesture. Reads
`window.noticeTest` (style, tab), `window.stateTest` and `clipguard.testState` (`VEYRA_TEST_HOOKS`: last decision, the
clipboard's text); `window.focusTest` replays CEF's sidebar focus event after Ctrl+L (`location.focus`), which a test
window behind the owner's apps does not get. Checks: red
notice on the right tab and clipboard emptied for both hidden commands, the notice follows its tab, "Put it back"
restores the exact text without a new check, the close button; harmless text: no notice; install command: amber
notice, "Clear clipboard", "Don't warn on this site" (then skipped; hidden commands still removed),
`clipguard.removeSite`; a copy in the sidebar: no notice; setting off: not watched, nothing happens; page full screen
left first and refused while the notice shows; "Leave this site". **Uses the real system clipboard** (emptied at the
end; nothing in it points anywhere but 127.0.0.1 or a reserved `.example` name, and nothing is run). Classifier
vectors are unit tests (`tests/unit/clipguard_test.cc`), the settings row's parser `ui/tests/clipguard.test.mjs`.

```powershell
./tests/clipguard/clipguard_e2e.ps1 -ExePath E:\veyra_wt\<name>\app\Release\veyra.exe
# macOS (Veyra must be the active app: the pasteboard watch only counts copies made while it is):
#   sh tests/clipguard/clipguard_e2e_mac.sh [path/to/Veyra.app]
```

## Performance (PERF-001..005, PERF-010..014; PERF-043)

Results and methodology: `docs/PERF_REFERENCE.md`. Use a release build (`win-x64-release`) and a quiet machine for
`measure_startup.ps1 -Scenario Startup` (only `--veyra-perf-markers`, which release builds keep). Scenarios that need
`--veyra-perf-test` or the fixture server (`measure_latency.ps1`, `measure_startup.ps1 -Scenario Restore100`) run on
`win-x64-dev`: the same Release configuration plus the test code.

### `perf/measure_startup.ps1` (PERF-001, PERF-002, PERF-003)

```powershell
./tests/perf/measure_startup.ps1 -ExePath out\win-x64-release\app\Release\veyra.exe -Runs 8
./tests/perf/measure_startup.ps1 -ExePath out\win-x64-release\app\Release\veyra.exe -Scenario Restore100 -Runs 5
```

`--veyra-perf-markers` makes Veyra log `PERFMARK <name> <epoch ms>` once per milestone (`app/core/perf_markers.h`:
`main_entered`, `cef_initialized`, `window_shown`, `ui_ready`, `ui_first_paint`, `ntp_first_paint`,
`omnibox_focusable`); paint and focus times come from the pages (paint timing, first animation frame with the address
field focused). The script subtracts the OS creation time of the browser process. `Startup`: run 1 = first launch of a
fresh profile, runs 2.. = relaunch of the same profile (PERF-002; run 2 discarded). It cannot flush the file cache, so
a real PERF-001 number needs a reboot first (`-Runs 1`). `Restore100`: `--veyra-perf-test=restore-setup` creates 100
fixture tabs in 3 windows with startup mode "restore" (fixed fixture port via `--veyra-test-fixtures=<port>`), then the
measured launches restore them; the renderer count afterwards shows that only the active tabs loaded.

### `perf/measure_latency.ps1` (PERF-004, PERF-005)

```powershell
./tests/perf/measure_latency.ps1 -ExePath out\win-x64-release\app\Release\veyra.exe -Runs 3
```

Runs `--veyra-perf-test=newtab` (20 x the `tab.new` command: command -> first frame with the address field focused,
command -> NTP first contentful paint) and `--veyra-perf-test=switch` (10 loaded fixture tabs, 50 x `tab.next`:
command -> first animation frame of the target page after `visibilitychange`). OS input dispatch and the final
DWM present are not included (no keystrokes are ever sent to the desktop). Both perf scripts pass
`--disable-backgrounding-occluded-windows` by default so a window covered by another app keeps rendering (otherwise
Chromium stops producing frames and the timings become "until the user uncovered it"); `-AllowOcclusion` turns that off.

### `perf/compare_browsers.ps1 -Scenarios corpus` (PERF-011)

Opens the 20 local corpus pages (`perf/corpus_server.js`: news, video, docs, web apps, search, local dev; generated,
deterministic, 127.0.0.1) in Veyra and in Chrome (temp profile, `--no-first-run`), waits `-CorpusSec` (600 = the
procedure's 10 min) and compares total private bytes. `-Scenarios blank` re-measures PERF-002/010/012/014.

### `perf/measure_video.ps1` (video smoothness, PERF-006)

```powershell
./tests/perf/measure_video.ps1 -ExePath E:\veyra_wt\<name>\app\Release\veyra.exe -Local [-HangTab]   # no network
./tests/perf/measure_video.ps1 -ExePath <exe> -Url 'https://www.youtube.com/watch?v=<id>' -Quality hd1080 [-Mode fullscreen]
./tests/perf/measure_video.ps1 -Chrome -Url <same>                                                 # Chrome 158, temp profile
```

A test build (loopback CDP port) on a fresh, maximized profile, audio muted; after a 10 s warm-up, 20 s of dropped /
total frames, video frame callbacks, page rAF rate, the sidebar's running animations, decoder, GPU status, CPU per
process type and the GPU process's GPU-engine use. `-Local` records a 1080p60 video once (Veyra's own MediaRecorder,
kept in `-VideoFile`) and serves it from 127.0.0.1 (`perf/video_server.js`). Results: docs/PERF_REFERENCE.md.

### `perf/measure_baseline.ps1`

```powershell
./tests/perf/measure_baseline.ps1 -ExePath D:\VeyraCache\test-build\veyra.exe [-Runs 5] [-IdleMemSec 30] [-CpuSec 60]
```

1. Launch → visible main window over `-Runs` runs. Each run uses a fresh profile and closes Veyra in between. The file cache is warm, so this is warm start (PERF-002), not PERF-001 cold start.
2. On the last run, after `-IdleMemSec`: private bytes and working set per process kind and in total. This is the median of 5 samples, from `Win32_Process` `PrivatePageCount` / `WorkingSetSize`.
3. Then idle CPU of the whole tree over `-CpuSec`, from kernel+user time deltas. It is reported as % of the whole machine (PERF-014's definition) and as % of one core.

Writes a table plus JSON (default `tests/perf/results/<date>-win/baseline-<time>.json`, the raw-data location from `docs/PERF_REFERENCE.md`). Follow `docs/PERF_REFERENCE.md` §2 (quiet machine, release build) for numbers that go into the reference table.

## Shields (SHLD-001, SHLD-004, SHLD-005, SHLD-008, SHLD-011, PRIV-012, PRIV-013)

```powershell
./tests/shields/shields_e2e.ps1 -ExePath out/win-x64-dev/app/Release/veyra.exe            # exit 0 = PASS
./tests/shields/shields_e2e.ps1 -ExePath out/win-x64-dev/app/Release/veyra.exe -Private   # same, in a private window
./out/win-x64-dev/tests/unit/veyra_shields_bench.exe                                     # SHLD-008 numbers (ADR-0005)
```

`shields_e2e.ps1` runs `veyra.exe --veyra-shields-test` with a fresh profile: the bundled lists plus four test rules, a
test host on the custom blocklist, and a test site (`http://site.shields.test/`) whose documents the request handler
serves itself, so nothing touches the network. The page reports custom-blocklist, engine-rule, redirect-resource,
first-party (Standard level), cosmetic, Sec-GPC (same- and cross-origin), `navigator.globalPrivacyControl` and
parameter-stripping results in its title; the feature also checks the tab's blocked counter. The unit tests cover the
C++ core and the Rust FFI (`tests/unit/shields_*_test.cc`).

## Omnibox (OMN-003, OMN-004, OMN-006, OMN-007, OMN-009, OMN-010, INC-005)

```powershell
./tests/omnibox/omnibox_e2e.ps1 -ExePath out/win-x64-dev/app/Release/veyra.exe -WorkDir D:\VeyraCache\omni   # exit 0 = PASS
```

Starts `tests/omnibox/fixture_server.mjs` (node, 127.0.0.1, ephemeral port), then `veyra.exe
--veyra-omnibox-test=http://127.0.0.1:<port>`: the profile's default engine and a keyword engine (`fx2`) point at the
fixture before anything is typed, so no real search engine is contacted. Synthetic DOM events in the sidebar check
keyword search, the keyword chip (Tab, Space, Backspace), suggestions on/off, a private window, the quick-answer row,
Shift+Delete and local suggestion latency (`OMNIBOXTEST` lines). The driver then checks the fixture's request log:
suggestions requested only when allowed, never for "betaoff" (off), "gammapriv" (private), a typed address or an
`=` calculation, and never with a Cookie header. `--veyra-omnibox-demo=chip|settings[,dark|light]` leaves a window in
keyword mode or on the Search settings for screenshots (suggestions are turned off first).

## Build hygiene (BLD-006)

Veyra's own targets compile with `/W4 /WX` (CEF's justified `/wd` exceptions kept) and link with `/WX`
(`/IGNORE:4199`: CEF's shared delay-load list) through `veyra_target_options()` in `cmake/VeyraHardening.cmake`;
third-party code (SQLite, Monocypher, miniz, CEF's wrapper, gtest) keeps its own level. `.clang-format` and
`.clang-tidy` are committed; `tools/format_check.ps1` checks only the lines you changed (`-Fix` rewrites them, `-Tidy`
adds clang-tidy on changed files using `out/<preset>/compile_commands.json`). It needs LLVM (exit 2 if clang-format is
missing; GitHub's Windows images have it).

## CI (`.github/workflows/windows.yml`)

Push/PR to `main` and manual dispatch. Job `build-and-check` on `windows-2025` (hosted):

1. Node 20 with npm cache.
2. CEF distribution cache in `$RUNNER_TEMP\veyra-cef` (key: runner OS + hash of `cmake/cef_version.cmake`; the archive is removed before saving).
3. `tools/build.ps1 -Config Release` (UI build, `win-x64-release` configure/build with warnings as errors, ctest).
4. `scan_forbidden_switches.ps1`, `check_hardening.ps1`, `tools/format_check.ps1` against the PR base (blocking).
5. `check_test_code.ps1` on the release build (sources + `veyra.dll`: no test switch) and `check_remote_debugging.ps1` on the release build (blocking; it launches the browser, no GPU needed). `privacy/selftest_offline.ps1` needs a test build and runs in the self-hosted job (since audit F7).
6. `check_sandbox.ps1` (`continue-on-error` until GUI launch on hosted runners is proven).

Job `e2e-self-hosted` (`runs-on: [self-hosted, windows, veyra-gui]`, manual dispatch or repository variable
`VEYRA_SELF_HOSTED == 'true'`): builds `win-x64-dev` and runs the offline self-tests (`selftest_offline.ps1`), the
test-code scan's sanity check on the test build, the GUI end-to-end suites (tabs, window, memory, omnibox, privacy,
shields, private disk diff, update), the test-build remote-debugging check, the sandbox check and the perf scripts
(informational).

Build output is uploaded only on manual runs with `upload_build` checked. Actions are on major tags. Pin them to commit SHAs before relying on CI (supply chain, SEC-041 / NETWORK_ENDPOINTS B9).

## Known limitations

* **NetLog is not a packet capture.** It sees only Chromium-network-stack traffic. OS DNS from other components, WinHTTP, crashpad uploads and anything outside the network service are invisible. PRIV-003 also requires 10 min idle, opening the NTP and settings, and a capture (mitmproxy/pktmon). That is still to do.
* The sandbox check reads token integrity, not the full sandbox policy (job objects, mitigations, desktop). `chrome://sandbox` / `process-internals` remain the manual cross-check. Site isolation is only checked as "not disabled by switch". There is no positive check of site-per-process yet.
* `measure_baseline.ps1` / `compare_browsers.ps1` launch time is "process start → top-level window visible"; `measure_startup.ps1` measures to the `omnibox_focusable` marker (PERF_REFERENCE §3). All startup runs are warm unless taken right after a reboot (the scripts cannot flush the file cache).
* Idle CPU ignores processes that exit during the sample (the count is reported). Wakeups/s (PERF-014) needs WPR and is not measured.
* `compare_browsers.ps1` compares with Chrome and cefsimple, but no budget is gated in CI yet (PERF-043).
* All checks are Windows-only. macOS equivalents (sandbox via `sandbox-exec`/codesign entitlements, `footprint`) are still to write.
