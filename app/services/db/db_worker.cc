#include "app/services/db/db_worker.h"

#include <future>

namespace veyra::db {

DbWorker::DbWorker(std::string path, std::vector<Migration> migrations,
                   std::function<void(const std::string&)> on_error)
    : on_error_(std::move(on_error)) {
  thread_ = std::thread(&DbWorker::Run, this, std::move(path),
                        std::move(migrations));
}

DbWorker::~DbWorker() { Shutdown(); }

void DbWorker::Post(Task task) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_) return;
    queue_.push_back(std::move(task));
  }
  cv_.notify_one();
}

void DbWorker::Flush() {
  std::promise<void> done;
  std::future<void> wait = done.get_future();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_) return;
    // Runs even if the database is unhealthy (see Run).
    queue_.push_back([&done](Database&) { done.set_value(); });
  }
  cv_.notify_one();
  wait.wait();
}

void DbWorker::Shutdown() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stopping_ = true;
  }
  cv_.notify_one();
  if (thread_.joinable()) thread_.join();
}

void DbWorker::Run(std::string path, std::vector<Migration> migrations) {
  std::string error;
  std::unique_ptr<Database> db = Database::Open(path, &error);
  if (db && !db->Migrate(migrations, &error)) db.reset();
  healthy_ = db != nullptr;
  if (!db && on_error_) on_error_("cannot open " + path + ": " + error);

  // Placeholder handed to tasks when the real database is unavailable, so
  // Flush() and result callbacks still run. Its tables do not exist, so
  // feature queries fail cleanly instead of touching a broken file.
  std::unique_ptr<Database> fallback;
  if (!db) fallback = Database::Open(":memory:");

  for (;;) {
    Task task;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      cv_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
      if (queue_.empty()) break;  // Stopping and drained.
      task = std::move(queue_.front());
      queue_.pop_front();
    }
    Database* target = db ? db.get() : fallback.get();
    if (target) task(*target);
  }
  db.reset();  // Close on the owning thread (checkpoints the WAL).
}

}  // namespace veyra::db
