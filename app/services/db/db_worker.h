// One background thread that owns one SQLite database. All access to the
// database happens on that thread, in posting order. No CEF dependency (unit
// tested); features post results back to the UI thread themselves (see
// app/features/feature.h, PostToUi).
// Covers: ARC-020 (storage off the UI thread), PERF (no disk I/O on UI thread)

#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "app/services/db/database.h"

namespace veyra::db {

class DbWorker {
 public:
  using Task = std::function<void(Database&)>;

  // Starts the thread, opens |path| there and applies |migrations|. If that
  // fails, the worker stays usable but tasks are dropped (logged through
  // |on_error|, which runs on the worker thread). Use ":memory:" in tests.
  DbWorker(std::string path, std::vector<Migration> migrations,
           std::function<void(const std::string&)> on_error = nullptr);
  // Runs all queued tasks, closes the database and joins the thread.
  ~DbWorker();
  DbWorker(const DbWorker&) = delete;
  DbWorker& operator=(const DbWorker&) = delete;

  // Queues |task|. Ignored after Shutdown().
  void Post(Task task);
  // Blocks until every task posted before this call has run.
  void Flush();
  // Runs remaining tasks, then stops. Idempotent; the destructor calls it.
  void Shutdown();

  // False if the database could not be opened or migrated. Valid after the
  // first Flush() (or any task) has run.
  bool healthy() const { return healthy_; }

 private:
  void Run(std::string path, std::vector<Migration> migrations);

  std::function<void(const std::string&)> on_error_;
  std::mutex mutex_;
  std::condition_variable cv_;
  std::deque<Task> queue_;
  bool stopping_ = false;
  std::atomic<bool> healthy_{false};
  std::thread thread_;
};

}  // namespace veyra::db
