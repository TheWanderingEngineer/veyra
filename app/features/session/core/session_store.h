// Session storage on one SQLite database (<DataDir>/session.db). CEF-free
// (unit tested in tests/unit/session_store_test.cc). Use on the database
// thread only: construct a SessionStore around the db::Database a DbWorker
// task receives; it holds no other state.
//
// Model:
//  - runs: one row per browser start. clean_exit is set by MarkCleanExit()
//    in the feature's Shutdown(); a run left at 0 crashed or was killed
//    (SES-003). wrote is set by its first Save() (schema v10, SES-012).
//  - snapshots: the session of a run (windows -> tabs). Every save replaces
//    that run's snapshot in one transaction (a crash mid-write keeps the
//    previous one, SES-002). Only snapshots with something worth restoring
//    are kept, and only the newest kMaxSnapshots overall (SES-002: last 3).
//  - closed_items/closed_tabs: the recently-closed list (replaced per save).
//  - settings/startup_pages: startup mode (STR-001); no stored mode = the
//    default (restore, SES-001 since 0.2.10).
// Covers: SES-001, SES-002, SES-003, STR-001, PIN-002, GRP-001, MEM-006,
// WIN-004 (window placement, schema v3), SES-007 (crash loops, schema v4),
// TAB-014 (tab names, schema v5), TAB-005 / sidebar / system full screen
// (schema v8), SES-012 (the restore source survives runs that never wrote,
// schema v10)

#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "app/features/session/core/session_types.h"
#include "app/services/db/database.h"

namespace veyra::session {

inline constexpr int kMaxSnapshots = 3;
inline constexpr int kMaxRunsKept = 10;
// SES-007: after this many startup crashes in a row the session is not
// restored automatically (the new tab page offers it instead).
inline constexpr int kStartupCrashLimit = 3;
// A run that lived this long got past startup (MarkSettled).
inline constexpr int64_t kSettleDelayMs = 60 * 1000;

struct PreviousRun {
  int64_t run_id = 0;     // 0: this is the first run.
  bool crashed = false;   // Did not reach MarkCleanExit().
  int64_t started_at_ms = 0;
  // Newest runs in a row that crashed before MarkSettled() (SES-007).
  int startup_crashes = 0;
};

struct StoredSession {
  int64_t run_id = 0;
  int64_t saved_at_ms = 0;
  SessionData data;
};

class SessionStore {
 public:
  static const std::vector<db::Migration>& Migrations();

  explicit SessionStore(db::Database& db) : db_(db) {}

  // Records the start of a new run (marked unclean until MarkCleanExit) and
  // reports the run before it. Returns the new run id, or 0 on error.
  int64_t BeginRun(int64_t now_ms, PreviousRun* previous);
  bool MarkCleanExit(int64_t run_id, int64_t now_ms);
  // The run got past startup (kSettleDelayMs): a crash after this is not a
  // startup crash.
  bool MarkSettled(int64_t run_id, int64_t now_ms);

  // Atomically replaces |run_id|'s snapshot with |session| (removes it if
  // nothing in |session| is worth restoring), prunes old snapshots/runs and
  // replaces the recently-closed list with |closed| (newest first).
  bool Save(int64_t run_id, const SessionData& session,
            const std::vector<ClosedItem>& closed, int64_t now_ms);

  // Newest snapshot of any run other than |exclude_run_id|.
  std::optional<StoredSession> LoadLatestSnapshot(int64_t exclude_run_id);
  // SES-012: is the snapshot of |snapshot_run_id| (the newest, LoadLatestSnapshot) still the session to restore?
  // True unless a later run other than |current_run_id| wrote its session (Save, empty or not). A run that
  // crashed or was killed before its first write leaves it in place, so quick restarts and crashes never lose it.
  bool IsRestoreSource(int64_t snapshot_run_id, int64_t current_run_id);
  int SnapshotCount();

  // Recently closed, newest first (ids are 0: the model assigns them).
  std::vector<ClosedItem> LoadClosed();

  StartupSettings LoadStartup();
  bool SaveStartup(const StartupSettings& settings);

 private:
  bool InsertSnapshot(int64_t run_id, const SessionData& session,
                      int64_t now_ms);
  bool ReplaceClosed(const std::vector<ClosedItem>& closed);
  bool Exec(std::string_view sql);

  db::Database& db_;
};

}  // namespace veyra::session
