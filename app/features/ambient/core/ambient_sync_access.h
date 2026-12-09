// What the sync "ambient" adapter (app/features/sync/collections/core/ambient_sync.h, AMB-011) needs from a
// profile's ambient feature: its database thread (ambient.db holds the mixes, the sources and the sync table),
// the default mix pref, a way to refresh the library after sync changed it, and a callback after every local
// change. The feature registers one per profile (keyed by FeatureHost::DataDir()) while it runs; the same shape as
// the reading list (reading_list_sync_access.h).
//
// Threading: UI thread, except the tasks given to PostDb (the ambient feature's DB thread).

#pragma once

#include <functional>
#include <map>
#include <optional>
#include <string>

namespace veyra::db {
class Database;
}

namespace veyra::ambient {

class AmbientSyncAccess {
 public:
  virtual ~AmbientSyncAccess() = default;
  // Runs |task| on the ambient DB thread after every task posted before it, with the migrated database (nullptr if
  // ambient.db is unavailable).
  virtual void PostDb(std::function<void(db::Database*)> task) = 0;
  // The pref ambient.defaultMix ("focus" or "mix:<local id>").
  virtual std::string DefaultMix() = 0;
  // Sync wrote to ambient.db (|library|) and / or chose another default mix (|default_mix|, already in the local
  // form): reload the library, tell the windows. Does not call the local-change observer.
  virtual void ChangedFromSync(bool library, const std::optional<std::string>& default_mix) = 0;
  // |observer| runs (UI thread) after every local change of a mix, a source or the default mix. nullptr stops.
  virtual void SetLocalChangeObserver(std::function<void()> observer) = 0;
};

inline std::map<std::string, AmbientSyncAccess*>& AmbientSyncAccessRegistry() {
  static std::map<std::string, AmbientSyncAccess*> registry;
  return registry;
}
inline AmbientSyncAccess* FindAmbientSyncAccess(const std::string& data_dir) {
  auto it = AmbientSyncAccessRegistry().find(data_dir);
  return it == AmbientSyncAccessRegistry().end() ? nullptr : it->second;
}

}  // namespace veyra::ambient
