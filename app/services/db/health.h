// Process-wide health of Veyra's open SQLite databases (CEF-free, unit
// tested in tests/unit/db_health_test.cc). Every DbWorker reports here:
// whether its file opened, was restored from a backup, is damaged or hit a
// full disk. The reliability feature (app/features/reliability/) listens,
// tells the user once and shows the details in veyra://settings/#system.
//
// Keys are database paths with '/' separators; one entry per open database
// (removed when its DbWorker shuts down, e.g. a profile closes). Thread-safe:
// reports come from database threads, listeners run on the reporting thread
// (outside the lock) and must post to their own thread.
// Covers: REL-004, REL-005, REL-009

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::db {

enum class DbState {
  kOk,
  kUnavailable,  // Could not be opened (locked, permissions, I/O error).
  kDamaged,      // Corrupt: failed to open as a database or failed a check.
  kNewer,        // Written by a newer Veyra; left untouched.
};

const char* DbStateName(DbState state);

struct DbHealth {
  std::string path;
  DbState state = DbState::kOk;
  std::string detail;            // Short reason for a problem state.
  bool disk_full = false;        // A write failed for lack of space (REL-009).
  int io_errors = 0;             // Other failed writes since it opened.
  int64_t restored_from_ms = 0;  // Opened from this backup (time of the copy).
  bool auto_restored = false;    // ... because the file was damaged (REL-002).
};

enum class HealthChange {
  kOpened,       // First report of a database (any state).
  kDamaged,      // Became damaged while open (e.g. failed quick_check).
  kDiskFull,     // First write failure for lack of space.
  kDiskOk,       // A write committed again after kDiskFull.
  kIoError,      // First other I/O failure.
  kClosed,
};

class HealthRegistry {
 public:
  using Listener = std::function<void(HealthChange change, const DbHealth& health)>;

  static HealthRegistry& Get();
  HealthRegistry() = default;
  HealthRegistry(const HealthRegistry&) = delete;
  HealthRegistry& operator=(const HealthRegistry&) = delete;

  static std::string Normalize(std::string_view path);

  void ReportOpened(const DbHealth& health);
  // |sqlite_code| of a failed call (see db::ClassifyError); classes other
  // than full / corrupt / io are ignored (normal SQL errors).
  void ReportError(std::string_view path, int sqlite_code);
  void ReportDiskOk(std::string_view path);
  void ReportDamaged(std::string_view path, const std::string& detail);
  void ReportClosed(std::string_view path);

  // Entries whose path starts with |prefix| (normalized), sorted by path.
  std::vector<DbHealth> Snapshot(std::string_view prefix = {}) const;
  bool Find(std::string_view path, DbHealth* out) const;

  int AddListener(Listener listener);
  void RemoveListener(int id);

 private:
  void Notify(HealthChange change, const DbHealth& health);

  mutable std::mutex mutex_;
  std::map<std::string, DbHealth> entries_;
  std::map<int, Listener> listeners_;
  int next_id_ = 1;
};

}  // namespace veyra::db
