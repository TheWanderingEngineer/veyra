// What the sync "bookmarks" adapter (app/features/sync/collections) needs from a profile's
// bookmarks feature: its database thread, a way to refresh the UI after sync changed bookmarks,
// and a callback after every local change. The bookmarks feature registers one per profile
// (keyed by FeatureHost::DataDir()) while it runs. Without sync nothing calls it and nothing
// changes for the feature.
//
// Threading: UI thread, except the tasks given to PostDb (bookmarks DB thread).

#pragma once

#include <functional>
#include <map>
#include <string>

namespace veyra::db {
class Database;
}

namespace veyra::bookmarks {

class BookmarkSyncAccess {
 public:
  virtual ~BookmarkSyncAccess() = default;
  // Runs |task| on the bookmarks DB thread after every task posted before it, with the migrated
  // database (nullptr if bookmarks are unavailable, REL-004). Use BookmarkStore on it.
  virtual void PostDb(std::function<void(db::Database*)> task) = 0;
  // Sync wrote bookmarks: refresh the bookmarks bar, keywords and open pages. Does not call the
  // local-change observer.
  virtual void ChangedFromSync() = 0;
  // Something other than the user or sync wrote bookmarks (import from another browser, IMP-001): refresh like
  // ChangedFromSync and tell the local-change observer, so sync uploads them.
  virtual void ChangedLocally() { ChangedFromSync(); }
  // |observer| runs (UI thread) after every local bookmark change. nullptr stops.
  virtual void SetLocalChangeObserver(std::function<void()> observer) = 0;
};

inline std::map<std::string, BookmarkSyncAccess*>& BookmarkSyncAccessRegistry() {
  static std::map<std::string, BookmarkSyncAccess*> registry;
  return registry;
}
inline BookmarkSyncAccess* FindBookmarkSyncAccess(const std::string& data_dir) {
  auto it = BookmarkSyncAccessRegistry().find(data_dir);
  return it == BookmarkSyncAccessRegistry().end() ? nullptr : it->second;
}

}  // namespace veyra::bookmarks
