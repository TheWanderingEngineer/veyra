# reliability bridge

Reliability and diagnostics of one profile (REL-002, REL-003, REL-004, REL-005, REL-007, REL-009, SES-010):
database health, daily local backups and restoring one, crash reports and the log file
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

| Event | Data | When |
|---|---|---|
| `reliability.changed` | `{}` | after maintenance, a scheduled or cancelled restore, and every health change of one of the profile's databases (opened, damaged, disk full, disk ok). Re-read the status. |

Types:

- `DbFile`: a database file name of this profile, `^[A-Za-z0-9_-]{1,60}\.db$` (e.g. `history.db`); `profiles.db`
  (the profile list) only for the Default profile. Anything else: 400.
- `BackupName`: `<stem>-YYYYMMDD-HHMMSS.db` (UTC) of that database, one listed in its `backups`; else 400 (wrong
  name) or 409 (not found, or the copy does not pass `quick_check`).
- `Status = {databases: Db[], lastRunMs, lastCheckMs, lastCheckOk, backupProblem: string, backupsKept: 7,
  diskFull: boolean, crashReports: {enabled, count, newestMs, sizeBytes, uploads: false},
  logs: {sizeBytes, urlsRedacted}}`. Times are ms since the epoch (0: never).
- `Db = {file, label, sizeBytes, state: "ok" | "unavailable" | "damaged" | "newer" | "closed", detail, diskFull,
  restoredFromMs, autoRestored, pendingRestore, backups: {name, timeMs, sizeBytes}[]}` (backups newest first).
  `closed`: no feature has the file open right now. `damaged` also when the last `quick_check` failed.
  `restoredFromMs > 0`: opened from a backup this run (`autoRestored`: because the file was damaged, else the
  user's restore). `pendingRestore`: a restore is scheduled for the next start.

Notes:

- A restore is never swapped in under a running feature (features keep state in memory): `reliability.restore`
  verifies the backup and copies it to `<file>.restore`; `db::DbWorker` puts it in place the next time it opens
  the database, after moving the current file to `Backups/Damaged/` (kept, never deleted).
- `reliability.openFolder` opens Explorer/Finder (`logs` selects `veyra_debug.log`; `crashes` answers 409 when
  the build has no crash reporting, see `crashReports.enabled`). Under
  `--veyra-reliability-test` it only resolves the folder.
- The notice bar messages (database restored / could not be opened / damaged with "Restore backup", disk full)
  are not bridge events: the feature shows them through `FeatureHost::ShowNotice` in the profile's most recently
  active normal window, once per run each.
