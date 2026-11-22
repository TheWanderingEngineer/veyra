#include "app/services/db/health.h"

#include <algorithm>

#include "app/services/db/database.h"

namespace veyra::db {

const char* DbStateName(DbState state) {
  switch (state) {
    case DbState::kOk: return "ok";
    case DbState::kUnavailable: return "unavailable";
    case DbState::kDamaged: return "damaged";
    case DbState::kNewer: return "newer";
  }
  return "ok";
}

// static
HealthRegistry& HealthRegistry::Get() {
  static HealthRegistry* registry = new HealthRegistry();  // Never destroyed.
  return *registry;
}

// static
std::string HealthRegistry::Normalize(std::string_view path) {
  std::string out(path);
  std::replace(out.begin(), out.end(), '\\', '/');
  return out;
}

void HealthRegistry::ReportOpened(const DbHealth& health) {
  DbHealth copy = health;
  copy.path = Normalize(health.path);
  {
    std::lock_guard<std::mutex> lock(mutex_);
    entries_[copy.path] = copy;
  }
  Notify(HealthChange::kOpened, copy);
}

void HealthRegistry::ReportError(std::string_view path, int sqlite_code) {
  const ErrorClass error_class = ClassifyError(sqlite_code);
  if (error_class != ErrorClass::kFull && error_class != ErrorClass::kCorrupt &&
      error_class != ErrorClass::kIo) {
    return;
  }
  const std::string key = Normalize(path);
  DbHealth copy;
  HealthChange change = HealthChange::kIoError;
  bool notify = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = entries_.find(key);
    if (it == entries_.end()) return;
    DbHealth& h = it->second;
    switch (error_class) {
      case ErrorClass::kFull:
        notify = !h.disk_full;
        h.disk_full = true;
        change = HealthChange::kDiskFull;
        break;
      case ErrorClass::kCorrupt:
        notify = h.state != DbState::kDamaged;
        h.state = DbState::kDamaged;
        if (h.detail.empty()) h.detail = "database disk image is malformed";
        change = HealthChange::kDamaged;
        break;
      default:
        notify = h.io_errors == 0;
        ++h.io_errors;
        change = HealthChange::kIoError;
        break;
    }
    copy = h;
  }
  if (notify) Notify(change, copy);
}

void HealthRegistry::ReportDiskOk(std::string_view path) {
  const std::string key = Normalize(path);
  DbHealth copy;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = entries_.find(key);
    if (it == entries_.end() || !it->second.disk_full) return;
    it->second.disk_full = false;
    copy = it->second;
  }
  Notify(HealthChange::kDiskOk, copy);
}

void HealthRegistry::ReportDamaged(std::string_view path, const std::string& detail) {
  const std::string key = Normalize(path);
  DbHealth copy;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = entries_.find(key);
    if (it == entries_.end() || it->second.state == DbState::kDamaged) return;
    it->second.state = DbState::kDamaged;
    it->second.detail = detail.substr(0, 200);
    copy = it->second;
  }
  Notify(HealthChange::kDamaged, copy);
}

void HealthRegistry::ReportClosed(std::string_view path) {
  const std::string key = Normalize(path);
  DbHealth copy;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = entries_.find(key);
    if (it == entries_.end()) return;
    copy = it->second;
    entries_.erase(it);
  }
  Notify(HealthChange::kClosed, copy);
}

std::vector<DbHealth> HealthRegistry::Snapshot(std::string_view prefix) const {
  const std::string p = Normalize(prefix);
  std::vector<DbHealth> out;
  std::lock_guard<std::mutex> lock(mutex_);
  for (const auto& [path, health] : entries_) {
    if (path.compare(0, p.size(), p) == 0) out.push_back(health);
  }
  return out;
}

bool HealthRegistry::Find(std::string_view path, DbHealth* out) const {
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = entries_.find(Normalize(path));
  if (it == entries_.end()) return false;
  if (out) *out = it->second;
  return true;
}

int HealthRegistry::AddListener(Listener listener) {
  std::lock_guard<std::mutex> lock(mutex_);
  const int id = next_id_++;
  listeners_[id] = std::move(listener);
  return id;
}

void HealthRegistry::RemoveListener(int id) {
  std::lock_guard<std::mutex> lock(mutex_);
  listeners_.erase(id);
}

void HealthRegistry::Notify(HealthChange change, const DbHealth& health) {
  std::map<int, Listener> listeners;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    listeners = listeners_;
  }
  for (const auto& [id, listener] : listeners) listener(change, health);
}

}  // namespace veyra::db
