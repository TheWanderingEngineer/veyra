// What the sync "history" and "history_deletes" adapters (app/features/sync/collections) need
// from a profile's history feature: its database thread, a UI refresh after sync wrote history,
// and a callback after local changes (visits, titles, deletes). Registered per profile (keyed by
// FeatureHost::DataDir()) while the feature runs. Without sync nothing calls it.
//
// The local changes themselves are recorded inside history.db while sync tracking is on
// (HistoryStore migration 2: triggers mark changed pages, deletes add rows to
// sync_local_deletes), so they are not lost while sync is not running.
//
// Threading: UI thread, except the tasks given to PostDb (history DB thread).

#pragma once

#include <functional>
#include <map>
#include <string>

namespace veyra::db {
class Database;
}

namespace veyra::history {

class HistorySyncAccess {
 public:
  virtual ~HistorySyncAccess() = default;
  // Runs |task| on the history DB thread (nullptr if history is unavailable).
  virtual void PostDb(std::function<void(db::Database*)> task) = 0;
  // Sync wrote history: tell the open pages (history.changed). Does not call the observer.
  virtual void ChangedFromSync() = 0;
  // Something other than browsing or sync wrote history (import from another browser, IMP-001): refresh the pages
  // and tell the local-change observer.
  virtual void ChangedLocally() { ChangedFromSync(); }
  // |observer| runs (UI thread) after local history changes. nullptr stops.
  virtual void SetLocalChangeObserver(std::function<void()> observer) = 0;
};

inline std::map<std::string, HistorySyncAccess*>& HistorySyncAccessRegistry() {
  static std::map<std::string, HistorySyncAccess*> registry;
  return registry;
}
inline HistorySyncAccess* FindHistorySyncAccess(const std::string& data_dir) {
  auto it = HistorySyncAccessRegistry().find(data_dir);
  return it == HistorySyncAccessRegistry().end() ? nullptr : it->second;
}

}  // namespace veyra::history
