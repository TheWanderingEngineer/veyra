// What the sync "clipboard" adapter (app/features/sync/collections/core/clipboard_sync.h) needs from the universal
// clipboard (app/features/clipshare/clipshare_service.h, one per install): a place to report that a profile's
// collection runs (so local copies are handed to it) and to deliver the items other devices copied. The service sets
// itself as the one ClipSyncAccess while it lives. Tests set their own.
//
// Threading: UI thread.

#pragma once

#include <functional>
#include <string>

#include "app/features/clipshare/core/clip_rules.h"

namespace veyra::clipshare {

class ClipSyncAccess {
 public:
  virtual ~ClipSyncAccess() = default;
  // The profile's clipboard collection started (signed in, "Universal clipboard" on): |publish| uploads a local
  // copy (the adapter stamps it with an HLC and this device's ID). Replaces an earlier registration of the profile.
  virtual void CollectionStarted(const std::string& profile_dir, std::function<void(ClipItem)> publish) = 0;
  virtual void CollectionStopped(const std::string& profile_dir) = 0;
  // A complete item another device copied (any age; the service decides with DecideApply).
  virtual void RemoteItem(const std::string& profile_dir, const ClipItem& item) = 0;
};

inline ClipSyncAccess*& ClipSyncAccessInstance() {
  static ClipSyncAccess* instance = nullptr;
  return instance;
}

}  // namespace veyra::clipshare
