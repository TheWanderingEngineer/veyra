// CEF-free rules of the reliability feature (unit tested in
// tests/unit/reliability_maintenance_test.cc): when the daily database
// maintenance runs, which files it protects, its small state file, and the
// words the UI uses.
//
// Maintenance (per profile, on one background thread, PERF-040: a single
// delayed task, never a polling timer): every protected database gets a
// PRAGMA quick_check; one that passes and has no backup from the last day
// gets a verified backup (db::CreateBackup, keep 7). It runs a few minutes
// after startup (sooner after an unclean exit, REL-002), then once a day.
//
// Covers: REL-002, REL-003, PERF-040

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::reliability {

inline constexpr int64_t kHourMs = 60LL * 60 * 1000;
inline constexpr int64_t kDayMs = 24 * kHourMs;
// First run after a normal start: late enough to stay out of startup work.
inline constexpr int64_t kStartupDelayMs = 3 * 60 * 1000;
// First run after an unclean exit (crash, power loss): check soon.
inline constexpr int64_t kUncleanStartupDelayMs = 30 * 1000;
// Never more often than this (clock changes, many databases).
inline constexpr int64_t kMinIntervalMs = kHourMs;
// A backup that is this much younger than a day still counts as today's, so
// a run that starts a little early does not copy everything again.
inline constexpr int64_t kBackupSlackMs = kHourMs;
// Databases larger than this are checked but not copied (disk use).
inline constexpr uint64_t kMaxBackupBytes = 512ull * 1024 * 1024;
// Free space a backup must leave untouched (REL-009: never fill the disk).
inline constexpr uint64_t kBackupReserveBytes = 256ull * 1024 * 1024;

// True for the file names of databases the feature protects: "<name>.db"
// directly in a data folder (not -wal/-shm journals, pending restores,
// temporary or quarantined copies).
bool IsProtectedDatabaseName(std::string_view name);

// A backup is due if there is none, the newest is about a day old, or it
// lies in the future (the clock went back).
bool BackupDue(int64_t now_ms, int64_t newest_backup_ms);
bool CheckDue(int64_t now_ms, int64_t last_check_ms);
// Delay until the next run, from the newest backup of every protected
// database and the last check; clamped to [kMinIntervalMs, kDayMs].
int64_t NextRunDelay(int64_t now_ms, int64_t last_check_ms,
                     const std::vector<int64_t>& newest_backups);
// Room for a copy of |db_bytes| that still leaves kBackupReserveBytes free.
bool EnoughSpaceForBackup(uint64_t available_bytes, uint64_t db_bytes);

// <DataDir>/Backups/maintenance.txt: "key=value" lines.
struct State {
  int64_t last_run_ms = 0;
  int64_t last_check_ms = 0;
  bool last_check_ok = true;
  // Set while the browser runs with this profile; still set at the next
  // start means the last run did not shut down cleanly (REL-002).
  bool running = false;
};
std::string SerializeState(const State& state);
// Unknown keys and malformed lines are ignored (forward compatible).
State ParseState(std::string_view text);

// User-facing words for a database file stem ("history" -> "history",
// "prefs" -> "settings"); unknown stems are returned as they are.
std::string DatabaseLabel(std::string_view stem);
// "less than an hour ago", "5 hours ago", "yesterday", "3 days ago".
std::string DescribeAge(int64_t now_ms, int64_t then_ms);

// Crash report files of Crashpad's database (<Crashpad>/reports/*.dmp).
bool IsCrashDumpName(std::string_view name);

}  // namespace veyra::reliability
