// One background thread that owns one SQLite database. All access to the
// database happens on that thread, in posting order. No CEF dependency (unit
// tested); features post results back to the UI thread themselves (see
// app/features/feature.h, PostToUi).
//
// Reliability (REL-002/004/005/009, app/services/db/recovery.h, health.h):
//  - before opening, a restore the user scheduled (<file>.restore) is put in
//    place;
//  - a file that is damaged (SQLITE_CORRUPT / NOTADB while opening) is moved
//    to Backups/Damaged and replaced by the newest backup that verifies;
//  - if the database still cannot be opened, the worker stays usable:
//    tasks run against an empty in-memory placeholder (their tables do not
//    exist, so feature queries fail cleanly and features reply
//    "unavailable"), and healthy() is false;
//  - every open, damage and disk-full event is reported to
//    db::HealthRegistry;
//  - PostWrite() writes that fail because the disk is full are retried.
// Covers: ARC-020 (storage off the UI thread), PERF (no disk I/O on UI thread)

#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "app/services/db/database.h"
#include "app/services/db/health.h"

namespace veyra::db {

class DbWorker {
 public:
  using Task = std::function<void(Database&)>;
  // Returns false if the write did not happen.
  using Write = std::function<bool(Database&)>;

  // Starts the thread, opens |path| there (see above) and applies
  // |migrations|. Problems are logged through |on_error| (worker thread).
  // Use ":memory:" in tests.
  DbWorker(std::string path, std::vector<Migration> migrations,
           std::function<void(const std::string&)> on_error = nullptr);
  // Runs all queued tasks, closes the database and joins the thread.
  ~DbWorker();
  DbWorker(const DbWorker&) = delete;
  DbWorker& operator=(const DbWorker&) = delete;

  // Queues |task|. Ignored after Shutdown().
  void Post(Task task);
  // Queues an idempotent write of the latest state of |key| (one setting,
  // the session snapshot, ...). If it fails because the disk is full
  // (REL-009), it is kept and retried after the next write that commits or
  // after the retry delay, whichever comes first; a newer write with the
  // same key replaces a pending one. Pending writes get one last attempt
  // at Shutdown().
  void PostWrite(std::string key, Write write);
  // Blocks until every task posted before this call has run.
  void Flush();
  // Runs remaining tasks, then stops. Idempotent; the destructor calls it.
  void Shutdown();

  // False if the database could not be opened or migrated. Valid after the
  // first Flush() (or any task) has run.
  bool healthy() const { return healthy_; }
  // True once the open attempt is over and failed: the feature should reply
  // "unavailable" right away (REL-004). False while still opening.
  bool failed() const { return opened_ && !healthy_; }
  // How the open went (valid like healthy()).
  DbState state() const { return static_cast<DbState>(state_.load()); }
  // Writes waiting for disk space (worker thread view; for tests).
  size_t pending_writes() const { return pending_count_; }

  // Tests: delay before retrying writes that failed for lack of space.
  static void SetRetryDelayForTesting(std::chrono::milliseconds delay);
  // Tests (REL-009, --veyra-reliability-test): every open database whose
  // file name is |file_name| ("session.db") is capped at its current size
  // (Database::SetSizeLimitForTesting) until called again with false.
  // Applied by each worker before its next task.
  static void SetSizeLimitForTesting(std::string_view file_name, bool limited);

 private:
  using Item = std::function<void(Database*)>;
  void Run(std::string path, std::vector<Migration> migrations);
  void RunPendingWrites(Database& db);
  void ApplyTestSizeLimit(Database& db, int* applied_generation);

  const std::string path_;
  std::function<void(const std::string&)> on_error_;
  std::mutex mutex_;
  std::condition_variable cv_;
  std::deque<Item> queue_;
  bool stopping_ = false;
  std::atomic<bool> healthy_{false};
  std::atomic<bool> opened_{false};
  std::atomic<int> state_{static_cast<int>(DbState::kOk)};
  // Worker thread only.
  std::map<std::string, Write> pending_;
  std::atomic<size_t> pending_count_{0};
  std::thread thread_;
};

}  // namespace veyra::db
