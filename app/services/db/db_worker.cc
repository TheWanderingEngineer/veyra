#include "app/services/db/db_worker.h"

#include <filesystem>
#include <future>
#include <set>

#include "app/services/db/recovery.h"
#include "app/services/util/utf8_path.h"

namespace veyra::db {
namespace {

std::atomic<int64_t> g_retry_delay_ms{30000};

// --veyra-reliability-test: file names whose databases are capped.
std::mutex g_limit_mutex;
std::set<std::string>* g_limited = nullptr;  // Guarded by g_limit_mutex.
std::atomic<int> g_limit_generation{0};

int64_t WallNowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

std::string FileName(const std::string& path) {
  const auto name = veyra::PathFromUtf8(path).filename().u8string();
  return std::string(name.begin(), name.end());
}

}  // namespace

// static
void DbWorker::SetRetryDelayForTesting(std::chrono::milliseconds delay) {
  g_retry_delay_ms = delay.count();
}

// static
void DbWorker::SetSizeLimitForTesting(std::string_view file_name, bool limited) {
  std::lock_guard<std::mutex> lock(g_limit_mutex);
  if (!g_limited) g_limited = new std::set<std::string>();
  if (limited) {
    g_limited->insert(std::string(file_name));
  } else {
    g_limited->erase(std::string(file_name));
  }
  ++g_limit_generation;
}

DbWorker::DbWorker(std::string path, std::vector<Migration> migrations,
                   std::function<void(const std::string&)> on_error)
    : path_(path), on_error_(std::move(on_error)) {
  thread_ = std::thread(&DbWorker::Run, this, std::move(path),
                        std::move(migrations));
}

DbWorker::~DbWorker() { Shutdown(); }

void DbWorker::Post(Task task) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_) return;
    queue_.push_back([task = std::move(task)](Database* db) {
      if (db) task(*db);
    });
  }
  cv_.notify_one();
}

void DbWorker::PostWrite(std::string key, Write write) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_) return;
    queue_.push_back([this, key = std::move(key), write = std::move(write)](Database* db) {
      if (!db) return;
      pending_.erase(key);  // Superseded by this newer state.
      if (!write(*db) && db->full()) pending_[key] = write;
      pending_count_ = pending_.size();
    });
  }
  cv_.notify_one();
}

void DbWorker::Flush() {
  std::promise<void> done;
  std::future<void> wait = done.get_future();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_) return;
    // Runs even without any database (see Run), so Flush never hangs.
    queue_.push_back([&done](Database*) { done.set_value(); });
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

void DbWorker::RunPendingWrites(Database& db) {
  for (auto it = pending_.begin(); it != pending_.end();) {
    if (it->second(db)) {
      it = pending_.erase(it);
    } else if (!db.full()) {
      it = pending_.erase(it);  // Failed for another reason: not retried.
    } else {
      break;  // Still no room; the rest would fail the same way.
    }
  }
  pending_count_ = pending_.size();
}

void DbWorker::ApplyTestSizeLimit(Database& db, int* applied_generation) {
  const int generation = g_limit_generation.load();
  if (generation == *applied_generation) return;
  *applied_generation = generation;
  bool limited = false;
  {
    std::lock_guard<std::mutex> lock(g_limit_mutex);
    limited = g_limited && g_limited->count(FileName(path_)) > 0;
  }
  db.SetSizeLimitForTesting(limited);
}

void DbWorker::Run(std::string path, std::vector<Migration> migrations) {
  const bool in_memory = path == ":memory:";
  auto log = [this](const std::string& message) {
    if (on_error_) on_error_(message);
  };
  DbHealth health;
  health.path = path;
  if (!in_memory) {
    std::string error;
    switch (ApplyPendingRestore(path, WallNowMs(), &error)) {
      case RestoreOutcome::kRestored:
        // Reported through HealthRegistry (the reliability feature logs
        // and shows it); |on_error| is for failures only.
        health.restored_from_ms = WallNowMs();
        break;
      case RestoreOutcome::kFailed:
        log("cannot apply the scheduled restore of " + FileName(path) + ": " + error);
        break;
      case RestoreOutcome::kNone:
        break;
    }
  }

  std::string error;
  int code = 0;
  std::unique_ptr<Database> db = Database::Open(path, &error, &code);
  if (db && !db->Migrate(migrations, &error)) {
    code = db->LastErrorCode();
    db.reset();
  }
  if (!db && !in_memory && ClassifyError(code) == ErrorClass::kCorrupt) {
    // REL-002/REL-005: a damaged file is moved aside (never deleted) and the
    // newest verified backup takes its place.
    int64_t from = 0;
    std::string restore_error;
    if (RestoreLatestBackup(path, WallNowMs(), &from, &restore_error)) {
      db = Database::Open(path, &error, &code);
      if (db && !db->Migrate(migrations, &error)) {
        code = db->LastErrorCode();
        db.reset();
      }
      if (db) {
        health.restored_from_ms = from;
        health.auto_restored = true;
      } else {
        log("the restored backup of " + FileName(path) + " cannot be opened either: " + error);
      }
    } else {
      log(FileName(path) + " is damaged and could not be restored: " + restore_error);
    }
  }
  healthy_ = db != nullptr;
  opened_ = true;
  if (!db) {
    const ErrorClass error_class = ClassifyError(code);
    health.state = error_class == ErrorClass::kCorrupt ? DbState::kDamaged
                   : error.rfind("database is newer", 0) == 0 ? DbState::kNewer
                                                               : DbState::kUnavailable;
    health.detail = error.substr(0, 200);
    // REL-007: the file name only (the full path names the Windows user).
    log("cannot open " + FileName(path) + ": " + error);
  }
  state_ = static_cast<int>(health.state);
  if (!in_memory) {
    HealthRegistry::Get().ReportOpened(health);
    if (db) {
      db->SetErrorObserver([path](int c) {
        if (c == 0) {
          HealthRegistry::Get().ReportDiskOk(path);
        } else {
          HealthRegistry::Get().ReportError(path, c);
        }
      });
    }
  }

  // Placeholder handed to tasks when the real database is unavailable, so
  // Flush() and result callbacks still run. Its tables do not exist, so
  // feature queries fail cleanly instead of touching a broken file.
  std::unique_ptr<Database> fallback;
  if (!db) fallback = Database::Open(":memory:");

  int limit_generation = 0;
  for (;;) {
    Item item;
    bool retry_now = false;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      auto ready = [this] { return stopping_ || !queue_.empty(); };
      if (pending_.empty()) {
        cv_.wait(lock, ready);
      } else {
        // Only while writes wait for disk space: no timer otherwise
        // (PERF-040).
        retry_now = !cv_.wait_for(lock, std::chrono::milliseconds(g_retry_delay_ms.load()),
                                  ready);
      }
      if (!queue_.empty()) {
        item = std::move(queue_.front());
        queue_.pop_front();
      } else if (stopping_) {
        break;  // Stopping and drained.
      }
    }
    Database* target = db ? db.get() : fallback.get();
    if (db) ApplyTestSizeLimit(*db, &limit_generation);
    if (item) item(target);
    // A write that committed means there is room again.
    if (db && !pending_.empty() && (retry_now || !db->full())) RunPendingWrites(*db);
  }
  if (db && !pending_.empty()) {
    RunPendingWrites(*db);
    if (!pending_.empty()) {
      log(std::to_string(pending_.size()) + " write(s) to " + FileName(path) +
          " were lost: the disk is full");
    }
  }
  db.reset();  // Close on the owning thread (checkpoints the WAL).
  if (!in_memory) HealthRegistry::Get().ReportClosed(path);
}

}  // namespace veyra::db
