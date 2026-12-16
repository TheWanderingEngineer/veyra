# Performance Reference & Methodology

Defines **how** the budgets in requirements Section 24 are measured, on which machines, against what baseline. Budgets themselves live in requirements 24.2; if a number here ever disagrees, requirements.md wins.

Last updated: 2026-11-22 (Phase 2 measurements in section 6: startup milestones, new tab / tab switch latency, 100 restored tabs, local 20-tab corpus vs Chrome).

## 1. Reference machines (requirements 24.1)

| Machine | Specs | Role |
|---|---|---|
| **Windows reference** | Intel Core i5-8600K (6C/6T), 32 GB RAM, NVIDIA GTX 1080 Ti, Samsung 970 NVMe, Windows 11 Pro build 26200, desktop (no battery) | Startup / CPU / GPU budgets on an older CPU without SMT |
| **macOS reference** | Apple M2, **8 GB RAM** (macOS version: record at first measurement) | **Binding constraint for memory budgets**; energy tests (PERF-031) |

Record for every measurement run: date, Veyra commit, build preset (always `*-release` for budgets), CEF version (`158.0.3+g8c29be2+chromium-158.0.8127.18` in Phase 1), Chrome version, OS build, display scale and refresh rate, power mode (Windows: Balanced; Mac: plugged in, Low Power Mode off unless testing it).

## 2. General rules

1. **Release builds only**, no debugger attached, no `asan` variants, DevTools closed.
2. **Clean state:** fresh profile directory per run unless the test says otherwise (`--user-data-dir`/Veyra equivalent pointing at a temp dir). Same for Chrome (`--user-data-dir=<temp>` + `--no-first-run`).
3. **Quiet machine:** close other apps; disable Windows Search indexing/OneDrive sync during runs; on macOS wait until Spotlight indexing is idle. Note anything that could not be disabled.
4. **Network:** local fixtures for everything except the comparative corpus (TST-004). For corpus runs, use the same network, same time window, Shields state recorded.
5. **Repetitions:** at least **5 runs**, report **median** and **max** (and p95 where many samples exist). Discard the first run only for "warm" tests.
6. **"Total memory"** = sum over **all** processes of the product (browser, renderers incl. UI renderer, GPU, network/utility, extensions, crashpad handler).
7. **Chrome comparison:** Chrome **Stable with the same Chromium major version** (158 in Phase 1). If Stable has already moved on, use the matching version from Chrome for Testing and record it. Same corpus, same window size, same clean-profile settings. Disable Chrome sign-in and sync; leave Chrome's defaults otherwise (that is the baseline Veyra competes with). Run Chrome and Veyra alternately (A/B/A/B) to cancel drift.
8. Also compare with **`cefclient`** from the same CEF distribution for PERF-012 (Chrome style, `--use-views`, same URL).

## 3. Tools

| Platform | Tool | Use |
|---|---|---|
| Windows | **Task Manager** (Details tab → add *Commit size* and *Memory (private working set)*) | Quick check; screenshots for records |
| Windows | **PowerShell** `Get-Process` → `PrivateMemorySize64` (private bytes / commit) and `WorkingSet64`, summed over the process tree | Scripted totals (primary memory metric on Windows: **private bytes**) |
| Windows | **Windows Performance Recorder / Analyzer** (`wpr -start GeneralProfile -start CPU` … `wpr -stop trace.etl`) | Startup timelines, CPU, wakeups, UI-thread stalls |
| Windows | Sysinternals **RAMMap** (Empty Standby List) | Cold-start preparation without reboot (or reboot) |
| Windows | `typeperf` / Performance Monitor (`\Process(*)\% Processor Time`) | Idle CPU over 60 s |
| macOS | **Activity Monitor** (Memory column = memory footprint; Energy tab) | Quick check, memory pressure graph |
| macOS | **`footprint`** (`footprint -p <pid>` or by process name; sum `phys_footprint`) | Primary memory metric on macOS: **physical footprint** |
| macOS | **`vmmap --summary <pid>`** | Breakdown when investigating overhead |
| macOS | `sudo purge` | Cold-start preparation (or reboot) |
| macOS | `powermetrics` (`--samplers tasks,cpu_power`), Instruments (Time Profiler, Energy Log) | Idle CPU/wakeups, energy (PERF-014, PERF-031) |
| macOS | `memory_pressure`, `sysctl vm.swapusage` | PERF-015 |
| Both | Veyra **`--enable-logging --v=1`** (log to file) + timestamped startup markers | Startup milestones (process start → window shown → NTP first paint → omnibox focus) |
| Both | Chromium tracing (DevTools Performance panel, `chrome://tracing`-format traces via CEF) | Frame times (PERF-006), tab switch, UI latency |
| Both | Benchmarks: Speedometer 3, JetStream 2, MotionMark (official hosted or locally served copies) | PERF-030 |

Startup markers (implemented, `app/core/perf_markers.h`, only with `--veyra-perf-markers` or `--veyra-perf-test`): `PERFMARK <name> <unix epoch ms>` lines in `veyra_debug.log` for `main_entered`, `cef_initialized`, `window_shown`, `ui_ready`, `ui_first_paint` (sidebar first contentful paint), `ntp_first_paint` (new tab page first contentful paint) and `omnibox_focusable` (first animation frame on which the address field is the focused element). Paint and focus times are taken inside the pages (`performance.timeOrigin` + paint timing / `requestAnimationFrame`, wall clock). Process start time comes from the OS (process creation time), not from our own code; `tests/perf/measure_startup.ps1` subtracts it. New tab and tab switch latency: `--veyra-perf-test=newtab|switch` (`tests/perf/measure_latency.ps1`; a self-test, so test builds only since 2026-11-25: measure on `win-x64-dev`, the same Release configuration plus the test code. `--veyra-perf-markers` stays in release builds).

Scripts added 2026-12-12 (hardening round): `tests/perf/measure_startup_mac.sh` (the Mac counterpart of
`measure_startup.ps1`: times after `open` and after `main_entered`, since `open` itself varies by ~0.25 s; both now also
print the median `PERFSTEP feature` cost per feature), `tests/perf/measure_wakeups.ps1` / `measure_wakeups_mac.sh`
(idle context switches per thread of the browser process: Windows raw thread counters, Mac `top` IDLEW/CSW; idle CPU of
all processes; memory; `-AgentOn` / `agent` turns the Agent Connector on through veyra://settings and reports the
threads it started; `-NewTabPage` / `START=ntp` for PERF-010), `tests/perf/trace_idle.mjs` (a "toplevel" trace over
the test CDP port: tasks per second by thread and posting location, to find what wakes an idle browser; tracing adds
its own tasks, read those away) and `tests/perf/measure_package.ps1` (PERF-032: packages a build with a throwaway key,
prints compressed/unpacked size per group, fails when build-only files are in the package).

## 4. Methodology per budget

| ID | Budget | Procedure | Metric reported |
|---|---|---|---|
| PERF-001 | Cold start ≤ 1.0 s Win / ≤ 0.8 s Mac | Reboot or flush file cache (RAMMap / `purge`), wait 2 min idle, launch from Explorer/Finder-equivalent command line with clean profile set to open NTP. Interval: OS process creation → `omnibox_focusable` marker (NTP painted and accepting input). Cross-check with WPR / screen recording at 240 fps on one run | median, max of 5 |
| PERF-002 | Warm start ≤ 0.5 s | Quit Veyra cleanly, relaunch within 30 s, same interval | median, max of 5 (after 1 discarded) |
| PERF-003 | 100 restored tabs ≤ 2.0 s | Profile with saved session of 100 tabs (local fixture pages) across 3 windows, "continue where you left off" on. Interval to `omnibox_focusable` in the active window; confirm only active tabs loaded (MEM-006) | median, max |
| PERF-004 | New tab → omnibox focused ≤ 80 ms / NTP painted ≤ 150 ms | Inject Ctrl/⌘+T via OS input automation; timestamps from input event → focus marker / NTP first-paint trace event. 20 repetitions | p50, p95 |
| PERF-005 | Tab switch ≤ 50 ms | 10 loaded fixture tabs; switch via shortcut; input event → first composited frame of target tab (tracing). 50 switches | p50, p95 |
| PERF-006 | UI animations 60 fps (no frame > 16.7 ms) | Scripted open/close/reorder of 20 tabs, sidebar open/close, omnibox dropdown; trace UI renderer/compositor frames | dropped frames, worst frame |
| PERF-010 | 1 window + NTP ≤ Chrome +10% | Clean profile, launch, open NTP, idle **60 s**, sample total memory 10× over 10 s; same for Chrome (NTP = Chrome's default NTP, record which) | median total (MB); Veyra/Chrome ratio |
| PERF-011 | 20-tab corpus ≤ Chrome −15% | Open corpus (§5) in one window in order, wait 10 min idle (Veyra with default Shields and tab sleeping; Chrome default), sample total memory 10× over 60 s | median total; ratio |
| PERF-012 | Veyra browser-process overhead ≤ +30 MB vs `cefclient` | Same URL (local blank page) in Veyra and `cefclient` (same CEF build), idle 60 s; compare **browser process only** private bytes / footprint | delta MB |
| PERF-013 | Browser UI overhead ≤ 80 MB first window, ≤ 15 MB per extra | Measure UI renderer process(es) (`veyra://ui`) after idle 60 s with 1 window; then open 2nd and 3rd windows, idle 60 s each; delta of UI processes + browser process delta attributable to UI (compare with a Views-only build if needed). **M2 8 GB result decides ADR-0001** | MB first window; MB per added window |
| PERF-014 | Idle CPU ≤ 0.5% avg over 60 s; ≤ 1 wakeup/s from Veyra code | 5 idle fixture tabs, no media, after 2 min settle. Windows: typeperf all Veyra processes, normalised to total CPU; WPR for wakeups by thread. macOS: `powermetrics --samplers tasks` for CPU% and wakeups | avg CPU %, wakeups/s (Veyra threads) |
| PERF-015 | 8 GB Mac, 20-tab corpus + AI panel, 30 min: no sustained red pressure; swap growth ≤ 1 GB; PERF-005/006 still met | M2 only. Record `sysctl vm.swapusage` at start, corpus + AI panel open (mock provider), 30 min with scripted tab switching every 30 s; sample `memory_pressure` every 10 s; at end run PERF-005 and PERF-006 procedures | pressure timeline, swap delta, latency |
| PERF-020 | Omnibox local suggestions ≤ 30 ms | Profile seeded with 200k history + 10k bookmarks; type scripted strings; keystroke → suggestions rendered (trace markers) | p50, p95 |
| PERF-021 | History search 200k ≤ 50 ms | Same seed; query set of 50 terms through history service API (unit-level) and through `veyra://history` (E2E) | p50, p95 |
| PERF-022 | Ad-block decision p99 ≤ 0.5 ms | Recorded request log (≥ 50k requests from corpus) replayed through engine in-process; also IO-thread timing in live browsing | p50, p99 |
| PERF-023 | Sync outbox write ≤ 50 ms | Service-level benchmark: local change → outbox commit (SQLite WAL, fsync per platform defaults) | p50, p95 |
| PERF-030 | Speedometer 3 / JetStream 2 / MotionMark within ±3% of Chrome | Fresh profile, Shields off for benchmark origin, single tab, window same size, 3 runs each, alternating Veyra/Chrome | score median; delta % |
| PERF-031 | Energy (1-hour loop on M2) ≤ Chrome | Scripted loop (corpus navigation + scrolling + a video segment), battery-powered, brightness fixed; Activity Monitor Energy Impact / `powermetrics` energy; battery % as sanity check | mWh or avg power; ratio |
| PERF-032 | Install size tracked | Size of installed app dir (Win) / `.app` bundle (Mac) and installer/dmg | MB per build |

Efficiency requirements PERF-040..PERF-045 are verified by code review and by the CPU/wakeup measurements above (PERF-014) plus CI regression tracking (PERF-043, >5% fails the build).

## 5. Standard 20-tab corpus (proposal — needs developer approval)

Mix of real-world categories from PERF-011 (news, video, docs, web apps). Uses public sites, so it is **only** for comparative runs (not CI gating, TST-004). Logged-in pages use a dedicated test account where needed; record which tabs were logged in.

| # | Category | Site (proposal) | Notes |
|---|---|---|---|
| 1 | News | bbc.com/news | ad-heavy |
| 2 | News | theguardian.com | |
| 3 | News | cnn.com | heavy ads/trackers |
| 4 | News (Arabic) | aljazeera.net | RTL content |
| 5 | Video | youtube.com (a VP9/AV1 video page, paused after 10 s) | avoid H.264-only content until ADR-0006 |
| 6 | Video | vimeo.com (public video page, paused) | |
| 7 | Docs | developer.mozilla.org (long reference page) | |
| 8 | Docs | en.wikipedia.org (long article) | |
| 9 | Docs | docs.github.com | |
| 10 | Docs | learn.microsoft.com (C++ reference page) | |
| 11 | Dev | github.com (large repo file view) | |
| 12 | Dev | stackoverflow.com (question page) | |
| 13 | Web app | Gmail (test account) | logged in |
| 14 | Web app | Google Docs (test document) | logged in |
| 15 | Web app | Google Maps (city view) | WebGL |
| 16 | Web app | Figma or Excalidraw (excalidraw.com) | canvas-heavy |
| 17 | Social | reddit.com (subreddit) | infinite scroll, ads |
| 18 | Shopping | amazon.com (product page) | trackers |
| 19 | Search | search.brave.com results page | default engine |
| 20 | Local dev | `http://localhost:5173` fixture app (Vite dev server) | US-10 scenario |

Rules: open in this order, 2 s apart, all in one window; tab 20 active at the end. Freeze the list per release cycle; changes are recorded with date. A **local, recorded variant** (e.g., saved with a web-page-replay tool) is the long-term goal for CI (PERF-043).

## 6. Phase 1 baseline results

Fill in during Phase 1 (requirements 1.4 step 7). Units: MB (Win private bytes / Mac physical footprint), seconds, %. Leave blank until measured.

### Windows reference (i5-8600K / 32 GB)

| Metric | Budget | Veyra | cefclient | Chrome 158 | Pass? | Date / commit |
|---|---|---|---|---|---|---|
| PERF-001 cold start (s) | ≤ 1.0 | not measured yet (needs a fresh boot) | | | | |
| PERF-002 warm start (s) | ≤ 0.5 | 0.30 / 0.35 / 0.37 (manual); scripted 5 runs: median 0.48, max 0.89 | | | Borderline (median passes, max fails) | 2026-11-21 |
| PERF-010 total memory, 1 window + NTP (MB) | ≤ Chrome +10% | 202.1 private (7 processes, `about:blank` tab) | — | 285.5 | **Pass (−29 %)** | 2026-11-21 |
| PERF-012 browser-process memory (MB) | ≤ cefclient +30 | 33.6 private | 39.3 (cefsimple) | — | **Pass** | 2026-11-21 |
| PERF-013 UI overhead, 1st window (MB) | ≤ 80 | ≈ 13–25 private (one renderer; exact attribution to the UI renderer still to do) | — | — | likely Pass | 2026-11-21 |
| PERF-013 UI overhead, per extra window (MB) | ≤ 15 | not measured (multi-window not built yet) | — | — | | |
| PERF-014 idle CPU (%) / wakeups/s | ≤ 0.5 / ≤ 1 | 0.17 % of machine (≈1.0 % of one core) over 60 s, before the Google background traffic was disabled; wakeups not measured | | | Pass (preliminary) | 2026-11-21, tests/perf/measure_baseline.ps1 |
| Process count at idle (1 window + NTP) | record | 7 (browser, GPU, network, storage, 3 renderers) | | | — | 2026-11-21 |
| Two sites open (example.com + wikipedia.org) | record | 253.8 MB private, 8 processes | | | — | 2026-11-21 |
| SHLD-009 interception overhead (ms per page / %) | record | | — | — | — | |
| PERF-020 / OMN-004 omnibox local suggestions (ms) | ≤ 30 | **median 2.0, p95 3.7, max 3.7** (n = 19 keystrokes): synthetic `input` event in the sidebar's field → first suggestion row in the DOM (MutationObserver), i.e. `history.suggest` bridge round trip + SQLite query + Svelte render; paint not included. Small profile (a handful of history entries), not the 200k-history seed the procedure asks for | — | — | Pass on a small profile; **200k-history run still to do** | 2026-11-22, `--veyra-omnibox-test` step 6 (`tests/omnibox/omnibox_e2e.ps1`), win-x64-dev preset (Release config), machine busy with parallel builds |
| PERF-032 install size (MB) | record | ≈ 420 unpacked incl. all locales (libcef.dll 289) | — | | — | 2026-11-21 |

Scripted run (tests/perf/measure_baseline.ps1, 30 s idle, median of 5 samples): 7 processes, 206.0 MB private / 361.5 MB working set — GPU 96.2, 3 renderers 54.5, browser 35.5, network 12.9, storage 6.9 MB private.

**Comparison run (2026-11-21, `tests/perf/compare_browsers.ps1`, 3 runs each, fresh profiles, browsers interleaved; Veyra build before the `--disable-features` merge fix):**

| Metric (median [min–max]) | Veyra | cefsimple (CEF 158 sample, Chrome style) | Chrome 158.0.8127.36 | Verdict |
|---|---|---|---|---|
| Launch → window visible (s), warm | 0.79 [0.28–0.90] | 0.38 [0.35–2.67] | 0.56 [0.40–0.88] | Too noisy for a PERF-002 verdict; needs many more runs |
| Total private, 1 window + about:blank, 30 s (MB) | **202.1** [201.3–204.0] | 169.2 | **285.5** [232.3–290.1] | **PERF-010 Pass** (limit = Chrome +10% = 314; −29 % vs Chrome) |
| Total working set, same (MB) | 355.1 | 311.5 | 504.2 | — |
| Processes at 30 s | 7 | 6 | 9 [8–13] | — |
| Browser-process private (MB) | **33.6** | **39.3** | 60.8 | **PERF-012 Pass** (limit cefsimple +30 = 69.3) |
| GPU private (MB) | 99.5 | 76.9 | 108.1 | — |
| Renderers private (MB) | 51.8 (3) | 32.9 (2) | 86.8 (4) | Veyra's extra renderer = the sidebar UI (≈ 19 MB) |
| One site (Wikipedia), 60 s, total private (MB) | 258.0 | 228.7 | 294.3 | — |
| Idle CPU, about:blank, 60 s (% of machine) | **0.073** | 0.285 | 0.121 | **PERF-014 Pass** |

Caveats: warm cache; Chrome's extension renderers (~105 MB at 5 s) had exited by the 30 s sample; Chrome updater/elevation services run outside the measured tree; Chrome 8127.36 vs CEF 8127.18; one Veyra blank run needed a force-close after 15 s (graceful-shutdown reliability to watch).

All Phase 1 numbers: Release build, Alloy-style sidebar + tabs, warm file cache, single run unless noted.

#### Sleeping tabs: discard vs. freeze (MEM-001, input for PERF-011)

`tests/memory/measure_sleep.ps1` (2026-11-22, win-x64-dev build = Release config, Windows reference machine, fresh
profile, one window, the new tab page active, N background tabs). The app holds each state ~15 s; the script samples
the launched process tree 3 times per state and reports medians. *Renderer PWS* = private working set of all
renderer processes (`Win32_PerfFormattedData_PerfProc_Process.WorkingSetPrivate`, sidebar renderer included);
*total private* = private bytes (commit) of every Veyra process. *Frozen* = Chromium's page freezing through the
DevTools protocol (`Page.setWebLifecycleState` "frozen", the tabs keep their browser and history); *slept* = Veyra's
sleeping (browser closed, placeholder kept).

| Pages | State | Renderers | Renderer PWS (MB) | Renderer private (MB) | Total private (MB) | Processes |
|---|---|---|---|---|---|---|
| 10 local heavy pages (`/heavy/<i>`: ~24 MB JS data, 4000 DOM nodes, canvas) | loaded | 13 | 612.2 | 723.3 | 1018.9 | 17 |
| | frozen | 13 | 606.1 (−1 %) | 716.3 | 999.9 | 17 |
| | slept (10 of 10) | 3 | **39.5 (−94 %)** | 63.2 | **297.8 (−721 MB)** | 7 |
| 8 public pages (Wikipedia, MDN, BBC News, The Guardian, Stack Overflow, Microsoft Learn, GitHub Docs, a GitHub repo; Shields default) | loaded | 11 | 520.7 | 627.2 | 876.1 | 15 |
| | frozen | 11 | 455.5 (−13 %) | 554.3 | 826.4 | 15 |
| | slept (8 of 8) | 3 | **44.7 (−91 %)** | 70.7 | **316.0 (−560 MB)** | 7 |

Earlier runs of the public set: frozen −6 % / −9 % / −13 % renderer PWS (noisy: live sites), slept −70 % while two
pages (Microsoft Learn, GitHub) were refused because a beforeunload listener alone counted as unsaved input; since
then a listener counts only after the user typed into the page, and all 8 sleep. Roughly **55–60 MB renderer private
working set per sleeping tab** on these pages (one renderer process each: site isolation).

**Decision: discard (sleep), no freeze stage.** Freezing keeps back/forward history but saves 1–13 %; discarding
saves 91–94 % of the renderer memory and lets the processes exit. A two-stage approach (freeze first, discard
later) would add a DevTools session per background tab for little gain; the history gap is listed in
`docs/KNOWN_GAPS.md` (#9) with options. Not measured yet: PERF-011 itself (20-tab corpus after 10 min vs. Chrome),
PERF-015 on the 8 GB Mac.

#### Phase 2 measurements (2026-11-22, after round 5)

Windows reference machine, `win-x64-release` build of branch commit `5da41cd` (base `23e4fc3`), CEF
158.0.3+chromium-158.0.8127.18, Chrome 158.0.8127.36, Windows 11 Pro 26200. **Not a quiet machine:** the user's own
apps (a game, Discord, NZXT CAM, another browser) and four parallel development agents ran during the session (CPU load
8–65 % before the runs; 8–32 % during the final runs). Warm file cache throughout (no reboot possible). The first latency
and startup attempts while another full-screen window covered the desktop produced garbage (Chromium stops producing
frames for occluded windows: "focus" after 1–12 s, unmatched tab switches); the numbers below are from reruns with
`--disable-backgrounding-occluded-windows` (now the default of `measure_latency.ps1` / `measure_startup.ps1`,
`-AllowOcclusion` turns it off), which only keeps an occluded window rendering and does not change the measured path.

| Metric | Budget | Veyra | Chrome 158 | cefsimple | Verdict | Script |
|---|---|---|---|---|---|---|
| PERF-001 first launch, fresh profile → omnibox focusable (ms) | ≤ 1000 (cold) | **2184** (window shown 1828) | — | — | **Fail** even warm; not a cold-cache number | `measure_startup.ps1 -Runs 8`, run 1 |
| PERF-002 warm relaunch, same profile → omnibox focusable (ms) | ≤ 500 | median **579**, max 672 (runs 3–8); window shown ≈ 270–390 | — | — | **Fail** (≈ +80 ms) | same, runs 3–8 |
| PERF-003 100 restored tabs, 3 windows → omnibox focusable (ms) | ≤ 2000 | median **963**, max 1448 (5 runs); 3–7 renderer processes afterwards (100 tabs) | — | — | **Pass**; only active tabs load (MEM-006) | `measure_startup.ps1 -Scenario Restore100 -Runs 5` |
| PERF-004 `tab.new` → address field focused (ms) | ≤ 80 | p50 **59**, p95 **71**, max 85 (n = 60) | — | — | **Pass** (without OS input dispatch) | `measure_latency.ps1 -Runs 3` |
| PERF-004 `tab.new` → NTP first contentful paint (ms) | ≤ 150 | p50 **148**, p95 **227**, max 261 (n = 60) | — | — | **Fail** at p95 (p50 at the limit) | same |
| PERF-005 `tab.next` → target page's first frame after becoming visible (ms) | ≤ 50 | p50 **5.8**, p95 **6.7**, max 7.5 (n = 135) | — | — | **Pass** (renderer frame; DWM present not included) | same |
| PERF-010 total private, 1 window + about:blank, 30 s (MB) | ≤ Chrome +10 % | **239.6** [217–240], 7 processes | 283.3 [279–287], 13 processes | 178.7 | **Pass** (−15 % vs Chrome) | `compare_browsers.ps1 -Scenarios blank -Runs 3` |
| PERF-011 total private, local 20-tab corpus, 10 min (MB) | ≤ Chrome −15 % | **897.6** [896–899], 26 processes | **865.0** [864.5–865.5], 27 processes | — | **Fail (+3.8 %)** | `compare_browsers.ps1 -Scenarios corpus -Runs 2 -CorpusSec 600` |
| PERF-012 browser-process private, about:blank (MB) | ≤ cefsimple +30 | **50.5** | 73.5 (5 processes in Chrome's browser group) | **39.7** | **Pass** (+10.8; Phase 1: 33.6) | blank scenario |
| PERF-013 UI renderer, first window (MB) | ≤ 80 | ≈ 15–22 (one of 3 renderers, 55 MB together) | — | — | Pass (attribution approximate); extra windows not measured | blank scenario |
| PERF-014 idle CPU, about:blank, 60 s (% of machine) | ≤ 0.5 | median **0.052** [0.017–0.095] | 0.117 | 0.151 | **Pass**; wakeups/s not measured | blank scenario |

Details and findings:

* **Startup (PERF-001/002):** milestones of a typical warm run (ms after process creation): `main_entered` 33,
  `cef_initialized` 162, `window_shown` 280, `ui_ready` 430, `ui_first_paint` 680, `ntp_first_paint` 700,
  `omnibox_focusable` 530–670. The sidebar's own first paint (~250 ms after the window is shown) and the time from
  `ui_ready` to the field being focused dominate; that is where PERF-002 has to be won. On a **fresh profile**
  `cef_initialized → window_shown` takes **≈ 1.6 s** (vs ≈ 0.12 s on an existing profile): profile/database creation
  on the UI thread before the first window is worth investigating. A true cold start still needs a reboot
  (`measure_startup.ps1 -Runs 1` right after boot).
* **New tab (PERF-004):** the address field is focused within ~60 ms, but the NTP needs a new renderer process for every
  tab (one browser per tab, no spare renderer like Chrome's), which puts its first paint at ~150 ms median and over
  the budget at p95. Candidates: a warm spare renderer / pre-created NTP browser.
* **Tab switch (PERF-005):** native window show + the page's next frame is ~6 ms; far inside the budget even if the DWM
  present (not measured) adds a frame.
* **20-tab corpus (PERF-011):** the corpus is local and generated (`tests/perf/corpus_server.js`: 6 news, 2 video,
  6 docs, 4 web apps, search, local dev; all one site, so no ads or trackers to block, and on 32 GB "automatic"
  sleeping does not start within 10 min). Both browsers end with 22 renderers; renderers are equal (604.5 vs
  601.7 MB), the difference is the **browser process (146 vs 123 MB)** and GPU (127 vs 116 MB). So the budget's
  −15 % can only come from Shields (real sites) and tab sleeping, neither of which this corpus exercises; with the
  CEF per-tab browser model Veyra is at Chrome +4 % here. The public corpus (§5) and an 8 GB machine are still to run.
* **Phase 1 → Phase 2:** browser-process private bytes at idle grew from 33.6 to 50.5 MB and total idle memory from
  202 to 240 MB (more features loaded at startup); still within PERF-010/012.

Raw JSON: written by the scripts with `-OutFile` (not committed).

#### Phase 2 round 7: startup work (2026-11-23)

Same machine, `win-x64-dev` build (same compiler settings as release) of the round-7 changes against the round-6
release build. **Busy machine again** (CPU 55–60 % before the runs: a game, NZXT CAM, Discord, another browser), so
the before/after comparison alternated the two builds launch by launch (A/B, 8 pairs) and reports medians.

| Metric (ms after process creation, warm relaunch) | Round 6 | Round 7 | Notes |
|---|---|---|---|
| `window_shown` | 344 | 320 | |
| `omnibox_focusable` (PERF-002 end point) | 635 | 558 | still over the 500 ms budget on this busy machine |
| `ntp_first_paint` | 1275 | 656 | Graphite → Ganesh, see below |
| First launch, fresh profile on the NVMe drive → `omnibox_focusable` | 2184 (on the HDD) | ≈ 800 | PERF-001 warm-cache number now under 1000; still not a cold-cache run |

A plain `measure_startup.ps1 -Runs 8` at the end of the round (CPU 57 %) gave a first launch of 1265 ms and a warm
median of 803 ms (max 1198) to `omnibox_focusable`; single-build runs swing by ±300 ms under that load, which is why
the A/B medians above are the record. PERF-004 after the round (`measure_latency.ps1`): address field focused p50
≈ 58, p95 ≈ 65 ms (pass); NTP first paint p50 ≈ 144, p95 ≈ 155–163 ms (just over 150 at p95).

What was found and changed (`--veyra-perf-markers` now also logs `global_prefs_set`, `profiles_listed`,
`prefs_loaded`, `startup_windows_created` and one `PERFSTEP feature <name> <ms>` line per feature start):

* **Skia Graphite delayed the first frame of every window by 0.45–0.7 s.** CEF 158 draws with Graphite on Dawn
  by default; setting up Dawn's device and pipelines happened before the first presented frame of both the sidebar
  and the NTP. `SkiaGraphite` is now in Veyra's `--disable-features` list (`app/core/veyra_app.cc`), so Chromium uses
  Ganesh, its long-standing backend. NTP first paint halved; the GPU process also uses 3–5 MB less. Revisit when
  Chromium removes Ganesh. Ganesh keeps an installation-wide `GrShaderCache` that can be written while a private
  window is open; kept on purpose (shader programs only, Chrome's Incognito does the same; `docs/KNOWN_GAPS.md`).
  **Windows only since 2026-11-29**: on macOS Chromium 158 has no Ganesh path, and with Graphite disabled the
  browser never started a hardware GPU process (chrome://gpu: `gl=disabled`, "GPU access is disabled due to frequent
  crashes" at the first start): software compositing, no WebGL (the NTP's animated backgrounds showed only their
  dark poster), software video decoding and choppy YouTube in 0.2.3. The Mac keeps Graphite (Metal).
  With `--disable-gpu-shader-disk-cache` the NTP painted ≈ 0.1 s later.
* **The "fresh profile takes 1.6 s" finding was the drive, not the code.** The earlier runs used a work folder on
  D: (a 5400 rpm hard disk); creating about ten SQLite databases there costs ~1.6 s. On the NVMe drive that holds
  the real profile, a fresh profile reaches the focused address field in ≈ 0.8 s. `measure_startup.ps1` now says to
  keep `-WorkDir` on the profile's drive.
* **Session start waited on fsyncs.** `session.db` ran its start-up writes (run counter, loads) with
  `synchronous = FULL`; they now run with `NORMAL` and `FULL` is set right after, in the same database task. Session
  start went from 26 to 8 ms. Cost: on a power cut during those first milliseconds one startup-crash count can be lost.
* **The address field could miss its first focus request.** A `focusAddress` sent before the sidebar UI was listening
  was dropped and the field was focused only on a later state push; `ui.ready` now replays it
  (`app/core/veyra_window.cc`).
* **Not changed:** the remaining PERF-004 NTP time is the per-tab renderer process start (one CEF browser per tab).
  A warm spare renderer would close the gap but costs ~15–25 MB at all times; left for a later round.

#### Video playback (2026-11-29, owner report "YouTube is not smooth")

Tool: `tests/perf/measure_video.ps1` (+ `video_cdp.mjs`, `video_server.js`): a fresh test-build profile with the
loopback CDP port, `--mute-audio`, the window maximized (seeded `window.lastPlacement`); after a 10 s warm-up it
measures for 20 s `getVideoPlaybackQuality()` (dropped / total), `requestVideoFrameCallback` and `presentedFrames`,
the page's `requestAnimationFrame` rate, running animations in the sidebar, the decoder (CDP Media domain), GPU
feature status (`SystemInfo.getInfo`), CPU per process type and the GPU process's GPU-engine use (Windows
performance counters). `-Chrome` runs Chrome 158 the same way; `-Local` plays a 1080p60 H.264 video recorded once
by Veyra itself (MediaRecorder, `E:\veyra_wt\video_media\`), served from 127.0.0.1 (no network); `-HangTab` adds a
background tab that never finishes loading. Display: 1920x1080 at 120 Hz (rAF 120/s).

Live YouTube (`LXb3EKWsInQ`, 60 fps), `win-x64-dev` build of main `d6ff187`, custom CEF:

| Case | Veyra | Chrome 158.0.8127.37 |
|---|---|---|
| GPU status | gpu_compositing, rasterization, video_decode enabled (Ganesh, `skia_graphite: disabled_off`) | same, Graphite |
| 1080p60 forced, 1040x820 window | VP9, **D3D11VideoDecoder** (hardware); 0 / 1200 dropped, 59.9 presented/s | — |
| auto quality, maximized (YouTube picks 720p60) | 0 / 1199 dropped, 59.9 presented/s | 0 / 1199, 59.9/s |
| 1080p60, YouTube full screen | 0 / 1201 dropped, 59.8 presented/s | 0 / 1199, 59.8/s |
| owner's look (Aurora finish, glass 100), 2 background new tab pages with the rain scene | 0 / 1200, 59.9/s; the hidden pages draw nothing (rAF 0/s) | — |
| 1440p60 forced, maximized (2026-12-01, 0.2.4 `b0068c7`) | VP9, D3D11VideoDecoder; 3 / 1199 dropped, 59.7 presented/s; GPU process 16 % of a core | — |
| 2160p60 (4K) forced, maximized (2026-12-01, 0.2.4) | VP9, D3D11VideoDecoder; **0 / 1200** dropped, 59.9 presented/s; GPU engines 35 % | 0 / 1200, 59.9/s; GPU engines 36 % |

YouTube reloads the watch page once in Veyra (`&themeRefresh=1`, it follows the browser's dark theme), so
`video_cdp.mjs` starts the video again after its 10 s warm-up (the first video element may be gone by then).

Measured within the first seconds after the start (no warm-up) both browsers show 34–40 decoded frames/s while
YouTube switches formats; that is YouTube's start-up, not steady playback. **Steady playback on Windows is the same
as Chrome's**: no Veyra switch disables GPU rasterization, video decode or vsync, the custom CEF (`is_official_build`,
no DCHECKs, proprietary codecs) decodes VP9 in hardware, Shields adds one 21-rule adopted sheet on YouTube and the
dark-theme canvas script one 1-rule sheet.

**Found: the sidebar's endless indicators.** A smooth infinite CSS animation in the sidebar (the spinner of a loading
tab, the ambient player's level bars, the downloads button's arc) makes the sidebar page draw and present a frame at
every display refresh. Local 1080p60 video, maximized, % of one core over 15–20 s:

| Sidebar | GPU process CPU | renderers CPU | GPU engine use | dropped |
|---|---|---|---|---|
| nothing animating | 10.3, 10.4 (8.2–10.9 in-session) | 6.3–7.3 | 10.2 % | 3, 14 / 1200 |
| ambient playing (4 level bars, smooth) | 22.7, 23.2 (18.8–21.2 in-session) | 12–13 | 10.5 % | 41, 0 / 1200 |
| a loading tab (smooth spinner) | 21.3, 23.3 (19.4–20.9 in-session) | 11–12 | 10.6 % | 0, 0 / 1200 |
| level bars `steps(3)` / paused / none | 9.7 / 9.1 / 8.6 | 4.6 / 2.6 / 2.7 | — | 0 |
| spinner `steps(12)` / `steps(8)` / none | 10.8 / 11.7 / 8.2 | 4.7 / 6.4 / 2.9 | — | 0 |

So an animating sidebar doubles the GPU process's CPU time (its main thread also presents the video) while barely
changing GPU-engine use; on this 6-core desktop it does not drop frames, on a busier or smaller machine it competes
with the video. With `steps()` Chromium draws only when the value changes, which costs about as much as no animation.
**Changed:** the tab spinner (`Favicon.svelte`, 12 steps per turn), the ambient level bars (`ambient.css`,
`YoutubeSources.svelte`, 5 levels) and the downloads arc (`DownloadsButton.svelte`, 15 steps) are stepped;
`ui/tests/sidebar-motion.test.mjs` keeps endless sidebar indicators stepped. The same UI runs on macOS. The macOS
cause of the report (SkiaGraphite disabled there turned GPU compositing off) was fixed separately (merge `77962e2`).
Also seen: a new tab page opened as a background tab stays "loading" (spinner) for about a minute. Cause (found
2026-12-01): Chromium runs a renderer that hosts only hidden pages at idle priority (`IDLE_PRIORITY_CLASS` + EcoQoS
on Windows), so while other processes keep every core busy (the parallel builds of that session) the hidden page
gets almost no CPU and finishes loading only when the load drops (e.g. parallel builds, as often during these
sessions); reproduced with all 6 cores busy for 25–30 s (the
spinner stopped when the load did; a foreground new tab page loaded in 0.4 s under the same load). Fixed: a new tab
page opened in the background gets no browser until it is first shown (it is local, nothing to load ahead), like a
lazily restored tab; `tests/tabs/tabs_e2e.ps1` (bgopen) checks it. Hidden web pages (middle click) still load at
idle priority, as in Chrome.

#### Hardening round (2026-12-12, 0.3.4 code, both machines)

`win-x64-dev` / `mac-arm64-dev` builds of main `b3f4f9a` ("before", kept as copies) and of branch `harden-perf`
("after"). **The PC ran at 100 % CPU the whole time** (three other helpers building): Windows timings are 2-4x the
quiet numbers above and only per-thread counts and memory are compared. Full list of findings and proposals:
`E:\veyra_wt\tmp\perf_findings.md` (hardening report).

| Measurement | Windows | Mac (M2) |
|---|---|---|
| Warm start to address field focusable | median 1.23-2.1 s (load); 1.06-1.73 s after `main_entered` | 0.50-0.64 s after `open`; **0.22-0.23 s after `main_entered`** |
| Feature `Start()` on the UI thread before the first window (median, warm) | 96-179 ms under load: shields 53-72, session 23-54, downloads 10-43 | ~9 ms: session 2-8, sync 1.7, downloads 1.4, shields 1.0-1.8 |
| ... of which waiting for the feature's database thread (temporary marks, not committed) | shields DB load 10-61 ms, session boot flush 10-76 ms per run | shields 1.1-1.8 ms, session 2.2-8.4 ms |
| Agent Connector accept thread, connector on, idle | **0.09-0.14 context switches/s (was 1.99-2.69)** | browser process 4.6/s median (was 8.9/s; mostly Chromium) |
| Idle, settings page open, 60 s | 0.26-0.59 % of one core (all processes); browser 15-60 switches/s | 0.22-0.42 % of one core; browser 0-0.26 idle wakeups/s |
| Idle, new tab page open (live background), 30 s | browser UI thread 77-88 switches/s, ~0.9 % of one core | ~3.0 % of one core (GPU ~1.1 %) |
| Memory at idle, 1 window | 245-268 MB private, 8 processes (browser 53-63) | 326-338 MB footprint, 8 processes (browser 71-81) |
| Command palette, `palette.open` -> first contentful paint (`palette_latency.mjs`, 12 runs) | p50 124 ms, p95 181 ms (load) | not run |
| Update package | 206.8 MB zip (0.3.4); build tool `veyra_brand_paks.exe` (0.35 MB) no longer packaged | 197.8 MB zip (0.3.4) |

The startup database waits (shields, session, downloads run one after the other) are scheduling-bound under load and
1-8 ms on the Mac: overlapping them would save ~10-20 ms on a quiet PC, not changed. Chromium starts its on-device AI
model probe ~3 min after the first start of each CEF version (Windows: the service cannot start from the build
folder, "Sandbox cannot access executable"; Mac: a 22 MB `OnDeviceModelService` process); the result is cached in
Local State, so later starts skip it.

### macOS reference (M2 / 8 GB)

| Metric | Budget | Veyra | cefclient | Chrome 158 | Pass? | Date / commit |
|---|---|---|---|---|---|---|
| PERF-001 cold start (s) | ≤ 0.8 | 0.36-0.74 after `open` (fresh profile, warm file cache); 3.7 at the very first launch of a newly built app (3.2 s before `main_entered`: macOS checks the new bundle) | | | partly | 2026-12-12, dev build of b3f4f9a, `measure_startup_mac.sh` |
| PERF-002 warm start (s) | ≤ 0.5 | 0.50-0.64 after `open` (medians of 3 batches; `open` itself varies 0.15-0.42); **0.22-0.23 after `main_entered`** to address field focusable | | | Veyra's part yes | 2026-12-12, `measure_startup_mac.sh` |
| PERF-010 total memory, 1 window (MB) | ≤ Chrome +10% | 326-338 physical footprint, 8 processes (settings page, connector on) | | not measured | — | 2026-12-12, `measure_wakeups_mac.sh` |
| PERF-012 browser-process memory (MB) | ≤ cefclient +30 | 71-77 physical footprint | | — | — | 2026-12-12 |
| PERF-013 UI overhead, 1st window (MB) | ≤ 80 | | — | — | | |
| PERF-013 UI overhead, per extra window (MB) | ≤ 15 | | — | — | | |
| PERF-014 idle CPU (%) / wakeups/s | ≤ 0.5 / ≤ 1 | 0.22-0.42 % of one core (all processes, 60 s, 12 runs); browser process 0-0.26 idle wakeups/s, 4-12 context switches/s (mostly Chromium) | | | yes | 2026-12-12, `measure_wakeups_mac.sh` |
| Process count at idle (1 window) | record | 8 (browser, GPU, network, storage, 4 renderers: sidebar, page, start page, Quick Wheel); a 9th, Chromium's on-device model service (~22 MB), from ~3 min after the first start of each CEF version | | | — | 2026-12-12 |
| SHLD-009 interception overhead (ms per page / %) | record | | — | — | — | |
| PERF-032 app bundle size (MB) | record | 478.8 unpacked (CEF framework 245.6; Veyra's code 18.6 MB six times: app + 5 helpers; locales 50.1); update zip 197.8 | — | | — | 0.3.4 release |

Raw data (scripts output, traces, screenshots) goes under `tests/perf/results/<date>-<platform>/` and is linked from the row.

## 7. Timers in Veyra code (PERF-040 audit, 2026-11-22)

Rule: no timer repeats unless something is pending; scheduled work uses one delayed task per job, coalesced to the
next due time. Test-only timers (`--veyra-*-test`, `--veyra-*-demo`, `--veyra-open-*`) are not listed.

**Repeating while the browser runs (justified):**

| Where | Period | Why it stays |
|---|---|---|
| `app/features/reliability/reliability_feature.cc` `ScheduleRun` | next due time, 1 h..24 h (one per profile) | Daily integrity check + backup (REL-002/003); one delayed task, re-armed after each run. |
| `app/features/history/history_feature.cc` `PruneNow` | 6 h (one per profile) | Retention pruning (HIS-004). Stops when the database could not be opened. |
| `app/features/update/update_client.cc` `Tick` | ≤ 10 min (one per process) | Re-evaluates the 6-hourly wall-clock schedule after sleep/clock changes. Open item: it also ticks when updates are off for good (development build, no signing key); could stop then. |
| `app/features/shields/list_updater.cc` `Tick` | ≤ 10 min (one per process) | Same for the daily filter-list update. **Changed:** no longer ticks when automatic updates are off. |
| `ui/src/components/downloads/DownloadsButton.svelte` | 60 s `setInterval` | Expires the "recent download" state of the toolbar button. Open item: could be a one-shot timer at the expiry time. |
| `ui/src/pages/newtab/Clock.svelte` | 1 s / 60 s | The clock, only while the new tab page is visible. |
| `app/features/agent/agent_server.cc` `AcceptLoop` | blocks up to 10 s (while the Agent Connector is on) | Looks at its stop flag between waits; a connection wakes it at once. **Changed 2026-12-12:** it woke every 500 ms (2.0-2.5 context switches/s measured, all day while the connector is on, PERF-014). |
| `app/features/clipshare/clip_platform_mac.mm` | 500 ms (macOS, while universal clipboard SYNC-019 is on) | NSPasteboard has no change notification. Open item: a slower poll while Veyra is in the background (owner decision: later sharing of copies made in other apps). |
| `app/features/wheel/wheel_feature.cc` prewarm | one-shot 2.5 s after start | Creates the Quick Wheel's hidden off-screen browser (one renderer for the whole session, ~7 MB private on Windows) so the wheel opens instantly. |

**Only while something is pending:** session save debounce (1 s quiet, ≥ 5 s apart), session "settled" mark
(one-shot 60 s after start, SES-007), `db::DbWorker` disk-full retry (30 s, only while a write waits for space,
REL-009), memory feature's next tab-sleep (one timer at the next due time, ≥ 10 s steps), Shields counter flush
(250 ms after a block), history `changed` coalescing (250 ms), suggest debounce/timeout, error-page fallback
(2.5 s), DevTools page-check timeouts, profile-directory removal retries (≤ 8), caption-button hover timer (only
while hovered), low-memory re-arm (after a notification), downloads progress throttle, settings/updates polling
fallbacks while an operation runs, UI debounces and toast timers, launcher/installer bounded retries.

## 8. Favicon storage (PERF-042)

Favicons are kept per tab in memory (16 px, re-encoded, ≤ 5 KB PNG) and saved only in `session.db`
(`snapshot_tabs.favicon`, ≤ 8 KB each, `data:image/png` only, validated on save and load). The total is bounded
by the open tabs times `kMaxSnapshots = 3`; there is no separate cache to grow (history, bookmarks and the new tab
page store no favicons; there are no thumbnails). Open item: no deduplication across tabs/snapshots and no LRU;
worst case about 8 KB × tabs × 3 rewritten at most every 5 s.

## 9. UI frame times (PERF-006, 0.4.0 themes and motion)

`tests/perf/frame_times.ps1` (Windows; `tools/design/shots_themes_mac.sh` with `SCRIPT=tests/perf/frame_times.mjs` on
the Mac) opens a test build with a temp profile and records the sidebar's rAF intervals (ms) while it opens and
closes the main menu, the tab menu with its "Add to group" submenu, opens and closes tabs and drags a tab; the Quick
Wheel reports its own frames over five rounds (`wheel.testPerf`). After the scenarios it reads the sidebar's JS heap
and DOM size after a forced GC (a leak check). "Before" = the 0.3.10 UI (commit 66b6586), "after" = the design branch
(new themes, submenu link, Quick Wheel link, motion). Windows: the dev PC, 120 Hz display, other builds running;
Mac: the M2, 60 Hz. Numbers: median / p95 / max, and frames over 16 ms (Windows) or 33 ms.

| Scenario | Windows before | Windows after | Mac before | Mac after |
|---|---|---|---|---|
| Main menu | 8.3 / 8.4 / 33.3, 2 over 16 | 8.3 / 8.4 / 25.0, 2 over 16 | 16.7 / 17.5 / 18.6, 0 over 33 | 16.7 / 18.1 / 18.7, 0 over 33 |
| Tab menu + submenu | 8.3 / 8.4 / 24.9, 1 | 8.3 / 8.4 / 17.5, 0 | 16.7 / 17.8 / 18.5, 0 | 16.7 / 18.2 / 18.7, 0 |
| Tab open/close | 8.3 / 8.4 / 33.3, 2 | 8.3 / 8.4 / 33.3, 1 | 16.7 / 17.1 / 18.5, 0 | 16.7 / 17.5 / 18.6, 0 |
| Tab drag | 8.3 / 8.4 / 41.6, 1 | 8.3 / 8.4 / 41.6, 2 | 16.7 / 17.5 / 18.6, 0 | 16.7 / 17.8 / 18.6, 0 |
| Quick Wheel (5 rounds, avg / p95) | 16.7 / 16.8 (first round max 233) | 16.7 / 16.7 (first round max 83) | 16.7 / 16.7 | 16.7 / 16.7 |
| Sidebar heap after GC, before → after the scenarios | | 1905 → 2618 KB, 207 → 231 nodes | 1937 → 2640 KB, 210 → 234 nodes | 1921 → 2639 KB, 210 → 234 nodes |

No regression: every scenario stays on the display's frame rate, the rare long frames on Windows are the same in
both builds (other processes were building), and the heap and DOM grow the same in both builds (the tabs the
scenarios leave and the menus' first-use code; not a leak introduced here). Raw logs and JSON:
`E:\veyra_wt\design_perf\` (win/mac, before/after). A first Mac "before" run had three long frames (max 133 ms) on
the first open of a menu; the second run (in the table) had none.
