// What the sync "tabs" adapter (app/features/sync/collections) needs from a profile's session
// feature: the open windows (normal windows only; private ones never reach the session model)
// and a callback when they change. Registered per profile (keyed by FeatureHost::DataDir())
// while the feature runs. Without sync nothing calls it.
//
// Threading: UI thread.

#pragma once

#include <functional>
#include <map>
#include <string>

#include "app/features/session/core/session_types.h"

namespace veyra::session {

class SessionSyncAccess {
 public:
  virtual ~SessionSyncAccess() = default;
  // The open windows and tabs now (the session snapshot).
  virtual SessionData OpenWindows() const = 0;
  // |observer| runs after the open windows/tabs changed. nullptr stops.
  virtual void SetChangeObserver(std::function<void()> observer) = 0;
};

inline std::map<std::string, SessionSyncAccess*>& SessionSyncAccessRegistry() {
  static std::map<std::string, SessionSyncAccess*> registry;
  return registry;
}
inline SessionSyncAccess* FindSessionSyncAccess(const std::string& data_dir) {
  auto it = SessionSyncAccessRegistry().find(data_dir);
  return it == SessionSyncAccessRegistry().end() ? nullptr : it->second;
}

}  // namespace veyra::session
