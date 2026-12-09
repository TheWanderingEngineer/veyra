# Reliability & Diagnostics

How Veyra keeps its data safe and what it records locally (requirements section 25, SES-005/006/007/010). Nothing
here ever leaves the machine: there is no telemetry and no crash upload endpoint (PRIV-001).

## 1. Databases: integrity checks and backups (REL-002, REL-003)

Every feature keeps its own SQLite database in `<profile>/Veyra/` (ADR-0010); the profile list is
`<root>/Veyra/profiles.db`. The reliability feature (`app/features/reliability/`) maintains all of them:

- **When.** One delayed task per profile (PERF-040: never a polling interval): 3 minutes after startup, or
  30 seconds after an unclean exit (a `running=1` mark left in `Backups/maintenance.txt`), then once a day
  (`core/maintenance.h`: `NextRunDelay`, at least 1 h, at most 24 h apart). "Check now" in
  `veyra://settings/#system` runs it immediately.
- **What.** For each `*.db` of the profile (and `profiles.db` for the Default profile), on a background thread
  with its own read-only connection: `PRAGMA quick_check`; if it passes and the newest backup is about a day
  old, a backup with the SQLite online backup API (a consistent snapshot while the feature keeps writing),
  written to a temporary name, verified with `quick_check`, then renamed. A database that fails its check is
  never backed up (good copies are not pushed out by a bad one).
- **Where.** `<profile>/Veyra/Backups/<name>-YYYYMMDD-HHMMSS.db` (UTC), the newest **7** per database kept
  (`db::kBackupsKept`). Backups are skipped when they would leave less than 256 MB free or the database is
  larger than 512 MB (reported in the System section). Private windows write no databases, so nothing private is
  ever backed up.

## 2. Damaged or unreadable databases (REL-004, REL-005)

`db::DbWorker` (`app/services/db/db_worker.h`) opens every feature database:

- A file that fails to open as a database (SQLITE_CORRUPT / SQLITE_NOTADB) is moved to
  `Backups/Damaged/<name>-<time>.db` (with its `-wal`/`-shm`; the newest 2 per database are kept for manual
  recovery) and the newest backup that still verifies takes its place. The notice bar says so once:
  "Your bookmarks file was damaged. Veyra restored the backup from 5 hours ago; changes made after it are lost."
- Without a usable backup, or if the file is locked, unreadable or written by a newer Veyra, the file is left
  untouched and the feature runs without storage: its commands answer 503 "unavailable" (bookmarks, history,
  new tab page) or work from memory for this run (downloads list, Shields site settings, session), and the
  notice bar says calmly which part is off. Browsing always works.
- A database that opened but later fails `quick_check` (or returns SQLITE_CORRUPT) is reported as damaged; the
  notice offers "Restore backup".
- **Restore** (System section, or the notice): the chosen backup is verified and copied to `<file>.restore`;
  the next time Veyra starts, `DbWorker` moves the current file to `Backups/Damaged/` and puts the copy in place
  before anything opens it. Restores are never swapped in under a running feature, because features keep state
  in memory and would write it back.
- Every open, damage and disk-full event goes to `db::HealthRegistry` (`app/services/db/health.h`), which the
  reliability feature logs (file names only) and shows.

## 3. Full disk (REL-009)

- SQLite reports SQLITE_FULL; `db::Database` tracks it (`full()`), rolls back a transaction a failed COMMIT
  left open, and SQLite's journal keeps the last committed state intact.
- The user is told **once per run** in the notice bar ("Your disk is full, so Veyra can't save changes right
  now…"); the notice disappears when a write succeeds again.
- Writes of "the latest state" (`DbWorker::PostWrite`: every setting in `prefs.db`, the session snapshot) are
  kept and retried after the next write that commits or after 30 seconds, a newer state replacing an older
  pending one; the timer exists only while something waits. User actions that fail (adding a bookmark, deleting
  history) get an error reply in their page. Backups never use the last 256 MB of free space.
- Test hook: `db::DbWorker::SetSizeLimitForTesting("session.db", true)` caps a database at its current size, a
  real SQLITE_FULL (used by `--veyra-reliability-test`).

## 4. Logs (REL-007)

- **File:** `<user data root>/veyra_debug.log` (Chromium's logging, `CefSettings.log_file`), shared by all
  processes. Chromium's logging starts the file over at every start, so Veyra rotates it at every start (since
  REL-011; before, only at 12 MB, and a crashed run's log was lost at the next start): `veyra_debug.1.log` is the
  previous run's, `veyra_debug.2.log` the one before (2 kept; `app/services/diagnostics/log_files.h`). A run writes
  a few KB to a few MB at the WARNING level. A log that a running Veyra still writes to cannot be renamed and is
  left alone.
- **Format:** Chromium's logging lines (`[pid:tid:date/time:LEVEL:file(line)] message`), one event per line; Veyra
  messages start with their area (`profiles:`, `reliability:`, `update:`, `shields:` ...). Not JSON.
- **Level:** WARNING and above by default; `--log-severity=verbose|info|warning|error|fatal|disable` (a CEF
  switch) changes it for one run.
- **No URLs, titles or queries at the default level.** Veyra code logs `diagnostics::RedactUrl(url)` (the scheme
  only, `https://…`; internal pages without their query, `veyra://settings/`), tab ids instead of titles and
  database file names instead of paths of web data. Test-only lines (`SELFTEST`, `SHIELDSTEST`, …) appear only
  under their `--veyra-*-test` switch, which only test builds have (`VEYRA_TEST_HOOKS`: the `win-x64-dev` /
  `*-debug` presets). `--veyra-log-urls` turns redaction off for one run (test builds only; a release build always
  redacts).
- **No file paths with the Windows user name** (round 8 audit, `docs/audits/round8_branding_logging_secrets.md`):
  database, download folder, update state and filter list messages name the file or "default"/"chosen" only;
  `--veyra-profile` / `--veyra-create-profile` failures do not repeat the name. Profile directories are logged by
  their folder name (`Profile-<slug>`, which is derived from the profile's name). VLOG lines (off by default,
  `--v=1`) may still contain URLs and paths.
- **No secrets.** Veyra stores none yet (ARC-022); nothing logs cookie values, tokens or keys. The launcher's own
  `<install root>\launcher.log` names versions and the setup file's name, not its full path.
- **Checked by a test:** `tests/privacy/selftest_offline.ps1` gives the self-test and the private-browsing test a
  unique token (`--veyra-self-test=<token>` puts it in the fixture page URL and a cookie name; the private test in
  URLs, cookies and site data) and fails if any `veyra_debug*.log` of the run contains it. This covers Chromium's
  own messages for those pages too.
- Gaps: Chromium's own messages are not filtered (none seen to contain URLs at WARNING in our test runs, but
  that is not guaranteed); no "Export diagnostics" bundle yet (REL-007, the crash report is one for a crash); the logs
  have no size cap: three runs that each write more than ~16 MB of warnings would go over the 50 MB budget.

## 5. Crash reports (SES-010)

- **Crashpad, local only.** `resources/crash_reporter.cfg` next to `veyra.exe` (macOS: in the app bundle's
  `Resources`) turns Crashpad on; it has **no `ServerURL`**, `MaxUploadsPerDay=0`, and keeps at most 50 MB /
  30 days of reports. Reports of the browser, renderer and GPU processes go to `<user data root>\Crashpad\reports`
  (Windows: `%LOCALAPPDATA%\Veyra\User Data\Crashpad`); on macOS CEF makes the user data root itself the Crashpad
  database (`<root>/new`, `pending`, `completed`). The System section shows the count and opens the folder.
- **Crash notice and report (REL-011):** at the next start after Veyra itself crashed, a notice "Veyra closed
  unexpectedly" offers **Save report…** (once; GPU and page crashes are only listed). Settings > System > Crash
  reports lists the last 20 dumps, each with Save report. The report is a zip written where the user picks in the
  native Save dialog (Downloads by default): `report.txt` (Veyra and engine version, OS now and at crash time,
  crash time, process type, exception code and address, crash keys with URLs cut, hardware acceleration, build type,
  the module list with build ids for symbolizing), `log.txt` (the last 300 lines of the log of the run that crashed,
  URLs and the home folder removed) and the minidump. Nothing is uploaded. Code: `app/features/reliability/`
  (`core/minidump_info.*`, `core/crash_report.*`), bridge `docs/bridge/reliability.md`.
- **Build option:** `VEYRA_CRASH_REPORTS` (CMake, default ON) installs the file; the development/test presets
  (`win-x64-dev`, debug) turn it OFF. Reason: on Windows Crashpad starts inside `chrome_elf.dll` when `veyra.exe`
  loads, before any Veyra code runs, so its folder cannot follow `--veyra-user-data-dir`; test runs would write
  to the real profile's folder. The parent process can redirect it with the `BREAKPAD_DUMP_LOCATION` environment
  variable (tests/reliability/reliability_e2e.ps1 does, together with `-CrashReports`, which places the file
  next to the tested `veyra.exe` for that run only).
- **Upload is impossible from Veyra itself** (no URL in the file, none in the code). Caveat: Crashpad also reads
  `CEF_CRASH_REPORTER_SERVER_URL` / `CHROME_CRASHPAD_SERVER_URL` from the environment at process start, before
  Veyra can clear them; someone who can set the user's environment variables could turn uploads on
  (docs/THREAT_MODEL.md B7). The launcher of an installed copy (`app/launcher/launcher_win.cc`) removes both
  before it starts the browser (2026-11-25); a `veyra.exe` started directly (build folder) still inherits them.
- Minidumps contain thread stacks and the memory they point to, so they may contain page content, cookies or
  other secrets that were in memory at crash time. This does not meet ARC-022 ("never in crash dumps") as
  written; accepted for now because dumps stay local and the user decides what to share (docs/KNOWN_GAPS.md,
  "Secrets in crash dumps"). Options later: a smaller dump type, or dropping heap memory from renderer dumps.
- `veyra://crashes` (SES-010) is not built; the System section lists the crashes (REL-011).

## 6. Crashes, hangs and the GPU process

- **Renderer crash (SES-004):** the tab shows the crashed page with Reload (`app/core/veyra_window_errors.cc`).
- **Hung page (SES-006):** Chromium's hang monitor (15 s without handling input) calls
  `OnRenderProcessUnresponsive`; the window shows a notice for that tab only ("… isn't responding. Wait for it, or
  close the page." with **Wait** / **Close page**) instead of Chrome's modal dialog. Wait resets the timer
  (Chromium asks again if it stays stuck); Close page terminates the renderer and the tab shows the crashed page.
  The notice goes away by itself when the page responds again.
- **GPU process crash (SES-005):** Chromium restarts the GPU process ("Reinitialized the GPU process after a
  crash") and pages and the sidebar repaint on it; verified with `chrome://gpucrash`. Chromium falls back to
  software compositing on its own after 3 recent crashes. Veyra counts restarts of the main GPU process (CEF's
  `OnBeforeChildProcessLaunch`; the process carrying `--gpu-recent-crash-count`, so Chromium's one-off DirectX/Vulkan
  info collection process is not counted) and logs each one (`gpu: the GPU process was restarted ...`). At the
  3rd crash (one forgiven per hour, Chromium's own rule) the most recently active window shows "Veyra's graphics
  process keeps crashing ..." with **Turn off hardware acceleration**, once per run. That choice, and the switch in
  Settings > System, is saved in `<user data root>\Veyra\gpu.txt` (`hardware_acceleration=off`) and becomes
  `--disable-gpu` at the next start (software rendering; the GPU process stays sandboxed). Deleting the file turns
  hardware acceleration back on (`app/core/gpu_crashes.h`).
- **Crash loops (SES-007):** the launcher rolls back a crash-looping update (UPD-004). Session restore: a run
  that has not lived 60 s is a startup crash (`session.db` `runs.settled_at`); after 3 startup crashes in a row
  the session is not restored automatically (pinned tabs included); the new tab page still offers it.
  Safe Mode (extensions off, default theme) is not built.

## 7. Tests

- Unit: `tests/unit/db_recovery_test.cc` (backups, rotation, restore, damaged files, auto-restore, disk full,
  retried writes, health), `reliability_maintenance_test.cc`, `diagnostics_log_test.cc`,
  `session_store_test.cc` (startup crash counting, schema v4), `gpu_crashes_test.cc` (SES-005: which launches
  count, threshold, hourly forgiveness, the `gpu.txt` setting).
- REL-004 for Shields list updates: a failed update keeps the last good copy and records the error for the
  Shields settings only ("Last update failed", `ShieldsSection.svelte`); updates run in the background (first check
  no sooner than 5 minutes after start, asynchronous `CefURLRequest`), so they never hold up startup. The main
  phase of the end-to-end check fails every list on purpose (`--veyra-test-shields-list-url=fixtures`, test builds
  only: a 404 from the loopback fixture server) and checks that no notice appears and a page still loads.
- End to end: `tests/reliability/reliability_e2e.ps1 -ExePath <veyra.exe> [-CrashReports]
  [-ScreenshotScript <capture.ps1>]` runs `--veyra-reliability-test=main|restored|applied`
  (`app/core/reliability_selftest.cc`); see the script header.
