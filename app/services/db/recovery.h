// Local backups and recovery of Veyra's SQLite databases (CEF-free, unit
// tested in tests/unit/db_recovery_test.cc).
//
// Layout, next to the databases of a profile (<profile>/Veyra/) or of the
// profile list (<root>/Veyra/):
//   Backups/<stem>-YYYYMMDD-HHMMSS.db   verified copies (UTC time in the
//                                       name), newest kBackupsKept kept
//   Backups/Damaged/<stem>-<time>.db    a damaged file moved aside before a
//                                       restore (kDamagedKept per database),
//                                       kept for manual recovery
//   <stem>.db.restore                   a restore the user chose, applied by
//                                       DbWorker before it next opens the
//                                       database (no live swap under a
//                                       feature that caches its state)
//
// Threading: plain file and SQLite work; call from a background thread.
// Covers: REL-002 (restore from the latest backup on corruption), REL-003
// (daily backups, keep 7), REL-005 (recovery when a database is unreadable)

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::db {

class Database;

inline constexpr size_t kBackupsKept = 7;
inline constexpr size_t kDamagedKept = 2;
inline constexpr char kBackupDirName[] = "Backups";
inline constexpr char kDamagedDirName[] = "Damaged";
inline constexpr char kPendingRestoreSuffix[] = ".restore";

struct BackupFile {
  std::string path;  // UTF-8, absolute when the database path is.
  std::string name;  // File name only.
  int64_t time_ms = 0;
  uint64_t size = 0;
};

// "<dir of db_path>/Backups".
std::string BackupDirFor(const std::string& db_path);
// "history" for ".../history.db" (file name without its last extension).
std::string DbStem(const std::string& db_path);
// "history-20261122-153000.db" for that time (UTC, second precision).
std::string BackupFileName(std::string_view stem, int64_t time_ms);
// True if |name| is a backup of |stem| written by BackupFileName; fills its
// time. Anything else (temp files, other databases, odd names) is false.
bool ParseBackupFileName(std::string_view name, std::string_view stem, int64_t* time_ms);

// Deletes every backup and damaged copy of |db_path| (privacy: after the
// user deletes history, older copies must not keep it). Returns the number
// of files removed.
int DeleteBackups(const std::string& db_path);

// Backups of |db_path|, newest first.
std::vector<BackupFile> ListBackups(const std::string& db_path);
// The backups to delete so that only the |keep| newest remain (pure).
std::vector<BackupFile> BackupsToPrune(std::vector<BackupFile> backups, size_t keep);

struct BackupResult {
  bool ok = false;
  std::string path;   // The new backup.
  std::string error;  // Why it failed.
};

// Copies |source| (an open connection to |db_path|, e.g. a read-only one
// next to the feature's own) into a new backup: written to a temporary name,
// verified with quick_check, then renamed, so a half-written or damaged copy
// never looks like a backup. Then prunes old backups down to |keep|. A
// backup with the same second-precision name is replaced.
BackupResult CreateBackup(Database& source, const std::string& db_path, int64_t now_ms,
                          size_t keep = kBackupsKept);

// True if |path| opens read-only and passes quick_check.
bool VerifyDatabaseFile(const std::string& path, std::string* detail = nullptr);

std::string PendingRestorePath(const std::string& db_path);
bool HasPendingRestore(const std::string& db_path);
// Verifies |backup_path| (one of ListBackups(db_path)) and copies it to
// PendingRestorePath(db_path); DbWorker swaps it in at its next start.
bool ScheduleRestore(const std::string& db_path, const std::string& backup_path,
                     std::string* error);
bool CancelRestore(const std::string& db_path);

enum class RestoreOutcome { kNone, kRestored, kFailed };
// Applies a scheduled restore: moves the current file (and its -wal/-shm)
// to Backups/Damaged, then renames the pending copy into place. kNone if
// nothing was scheduled. Must run before any connection opens |db_path|.
RestoreOutcome ApplyPendingRestore(const std::string& db_path, int64_t now_ms,
                                   std::string* error);
// Moves |db_path| and its -wal/-shm files to Backups/Damaged/<stem>-<time>.db
// (keeping kDamagedKept per database). True if nothing is left in place.
bool QuarantineDamaged(const std::string& db_path, int64_t now_ms, std::string* error);
// For a database that cannot be opened because it is damaged (REL-002/005):
// quarantines it and puts the newest backup that still verifies in its
// place. False (and nothing changed) if there is no usable backup.
bool RestoreLatestBackup(const std::string& db_path, int64_t now_ms,
                         int64_t* restored_from_ms, std::string* error);

}  // namespace veyra::db
