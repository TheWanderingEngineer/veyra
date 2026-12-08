# reliability bridge

Reliability and diagnostics of one profile (REL-002, REL-003, REL-004, REL-005, REL-007, REL-009, SES-005, SES-010):
database health, daily local backups and restoring one, crash reports and the log file, plus the app-wide hardware
acceleration switch (`app/core/gpu_crashes.h`)
(`app/features/reliability/`, rules in `core/maintenance.h`; backups and restore in `app/services/db/recovery.h`,
health in `app/services/db/health.h`). Shown in the System section of `veyra://settings/#system`
(`ui/src/pages/settings/SystemSection.svelte`, data layer `systemApi.ts`). Details: `docs/DIAGNOSTICS.md`.

Every command is refused for private-window callers (403): private windows write no databases.

| Command | Args | Reply | Callers |
|---|---|---|---|
| `reliability.status` | `{}` | `Status` | sidebar, `veyra://settings` |
| `reliability.runNow` | `{}` | `Status` (after the check and a backup of every database that passes) | sidebar, `veyra://settings` |
| `reliability.restore` | `{db: DbFile, backup: BackupName}` | `{ok: true, restartRequired: true}` | sidebar, `veyra://settings` |
| `reliability.cancelRestore` | `{db: DbFile}` | `{ok: true}` | sidebar, `veyra://settings` |
| `reliability.openFolder` | `{folder: "backups" \| "crashes" \| "logs"}` | `{ok: true}` | sidebar, `veyra://settings` |
| `reliability.setHardwareAcceleration` | `{enabled: boolean}` | `{ok: true, restartRequired}` (500 if the file cannot be written) | `veyra://settings` |
| `reliability.crashes` | `{}` | `{enabled, items: Crash[]}` (newest first, at most 20) | sidebar, `veyra://settings` |
| `reliability.saveCrashReport` | `{id: string}` (a `Crash.id`) | `{ok: true, path, sizeBytes}` or `{cancelled: true}` | sidebar, `veyra://settings` |
| `reliability.crashTest` | `{}` | `{ok: true}`, then the browser process crashes (300 ms later) | test builds only (`VEYRA_TEST_HOOKS`) |

| Event | Data | When |
|---|---|---|
| `reliability.changed` | `{}` | after maintenance, a scheduled or cancelled restore, a GPU process crash or a change of the hardware acceleration setting (in every profile), and every health change of one of the profile's databases (opened, damaged, disk full, disk ok). Re-read the status. |

Types:

- `DbFile`: a database file name of this profile, `^[A-Za-z0-9_-]{1,60}\.db$` (e.g. `history.db`); `profiles.db`
  (the profile list) only for the Default profile. Anything else: 400.
- `BackupName`: `<stem>-YYYYMMDD-HHMMSS.db` (UTC) of that database, one listed in its `backups`; else 400 (wrong
  name) or 409 (not found, or the copy does not pass `quick_check`).
- `Status = {databases: Db[], lastRunMs, lastCheckMs, lastCheckOk, backupProblem: string, backupsKept: 7,
  diskFull: boolean, crashReports: {enabled, count, newestMs, sizeBytes, uploads: false},
  logs: {sizeBytes, urlsRedacted}, hardwareAcceleration: {enabled, activeThisRun, restartRequired, crashesThisRun}}`.
  Times are ms since the epoch (0: never). `hardwareAcceleration` is app-wide (SES-005): `enabled` is the saved
  choice (`<user data root>/Veyra/gpu.txt`, applied at the next start as `--disable-gpu`), `activeThisRun` is false
  when this run started with `--disable-gpu`, `crashesThisRun` counts GPU process restarts since start.
- `Db = {file, label, sizeBytes, state: "ok" | "unavailable" | "damaged" | "newer" | "closed", detail, diskFull,
  restoredFromMs, autoRestored, pendingRestore, backups: {name, timeMs, sizeBytes}[]}` (backups newest first).
  `closed`: no feature has the file open right now. `damaged` also when the last `quick_check` failed.
  `restoredFromMs > 0`: opened from a backup this run (`autoRestored`: because the file was damaged, else the
  user's restore). `pendingRestore`: a restore is scheduled for the next start.
- `Crash = {id, timeMs, process, processLabel, browser, sizeBytes, isNew}` (REL-011): one Crashpad minidump.
  `id` is the dump's file name (a GUID `.dmp`; anything with a slash, `..` or another pattern is 400, an unknown id
  404). `process` is Crashpad's `ptype` annotation (`browser`, `renderer`, `gpu-process`, `utility`, ... ; empty when
  the dump has none), `processLabel` the wording for people ("Veyra itself", "A page", "Graphics (GPU)", ...),
  `browser` whether Veyra itself crashed (the loud kind). `isNew`: written after the last crash notice was shown.

Crash reports (REL-011):

- At startup (once per app run, the first profile that starts), the feature scans the Crashpad folders (Windows `<Crashpad>/reports`, macOS
  `<user data root>/{new,pending,completed}`) for dumps newer than the marker `<user data root>/Veyra/crash_notice.txt`
  (`seen <ms>`; on the first run with no marker, nothing older counts). If one of them is a browser-process crash it
  shows the notice "Veyra closed unexpectedly. ..." with **Save report...** (`reliability.crashed`), once; GPU and page
  crashes get no notice, only an entry in Settings > System > Crash reports. The marker is moved to now either way.
- `saveCrashReport` opens the native Save dialog (title "Save crash report", default
  `<Downloads>/Veyra crash report YYYY-MM-DD HH-MM.zip`) on the caller's window and writes a zip (stored, no
  compression) with `report.txt` (Veyra and engine version, OS, crash time, process type, exception code and
  address, crash keys with URLs redacted, hardware acceleration and build type, the module list with build ids),
  `log.txt` (the last 300 lines of `veyra_debug.log` and its rotated copy, URLs and the home folder redacted) and the
  minidump itself. Written as `<name>.part`, then renamed. Nothing is uploaded; the report holds no browsing data
  beyond what is in the dump's memory (a minidump can hold page memory: the notice and the row say it stays on this
  computer unless the user sends it).
- From the notice, a saved report shows "Crash report saved as X." with **Show in folder**.
- Test switch `--veyra-crashreport-test=<path.zip>` (`check_test_code.ps1`): Save report writes there without a
  dialog. The `window.noticeTest` test command (VEYRA_TEST_HOOKS, `docs/bridge/session.md` tests) reads and clicks
  the notice bar.

Notes:

- A restore is never swapped in under a running feature (features keep state in memory): `reliability.restore`
  verifies the backup and copies it to `<file>.restore`; `db::DbWorker` puts it in place the next time it opens
  the database, after moving the current file to `Backups/Damaged/` (kept, never deleted).
- `reliability.openFolder` opens Explorer/Finder (`logs` selects `veyra_debug.log`; `crashes` answers 409 when
  the build has no crash reporting, see `crashReports.enabled`). Under
  `--veyra-reliability-test` it only resolves the folder.
- The notice bar messages (database restored / could not be opened / damaged with "Restore backup", disk full)
  are not bridge events: the feature shows them through `FeatureHost::ShowNotice` in the profile's most recently
  active normal window, once per run each. The GPU notice ("Veyra's graphics process keeps crashing" with
  **Turn off hardware acceleration**, after 3 GPU crashes, SES-005) is app-wide: `VeyraWindow::ShowAppNotice` puts it
  in the most recently active window of any profile, once per run.
