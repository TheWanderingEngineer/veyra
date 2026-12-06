// What the sync "readinglist" adapter (app/features/sync/collections/core/readinglist_sync.h) needs from a
// profile's reading list feature: its database thread, a way to refresh the list after sync changed it, and a
// callback after every local change. The feature registers one per profile (keyed by FeatureHost::DataDir()) while
// it runs; the same shape as bookmarks (bookmark_sync_access.h).
//
// Threading: UI thread, except the tasks given to PostDb (the reading list's DB thread).

#pragma once

#include <functional>
#include <map>
#include <string>

namespace veyra::db {
class Database;
}

namespace veyra::readinglist {

class ReadingListSyncAccess {
 public:
  virtual ~ReadingListSyncAccess() = default;
  // Runs |task| on the reading list's DB thread after every task posted before it, with the migrated database
  // (nullptr if the list is unavailable). Use ReadingListStore on it.
  virtual void PostDb(std::function<void(db::Database*)> task) = 0;
  // Sync wrote items: refresh the sidebar panel and pages. Does not call the local-change observer.
  virtual void ChangedFromSync() = 0;
  // |observer| runs (UI thread) after every local change. nullptr stops.
  virtual void SetLocalChangeObserver(std::function<void()> observer) = 0;
};

inline std::map<std::string, ReadingListSyncAccess*>& ReadingListSyncAccessRegistry() {
  static std::map<std::string, ReadingListSyncAccess*> registry;
  return registry;
}
inline ReadingListSyncAccess* FindReadingListSyncAccess(const std::string& data_dir) {
  auto it = ReadingListSyncAccessRegistry().find(data_dir);
  return it == ReadingListSyncAccessRegistry().end() ? nullptr : it->second;
}

}  // namespace veyra::readinglist
