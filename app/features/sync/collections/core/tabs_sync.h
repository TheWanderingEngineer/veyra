// The "tabs" collection (docs/SYNC_PROTOCOL.md 13; SYNC-011): this device's open windows, tabs
// and tab groups as one DeviceTabs record (natural ID = this device's sync device ID). Owner-only:
// only the owner writes its record, so it never really conflicts (on CONFLICT the owner's copy
// wins). Other devices' records are kept (SyncMetaStore namespace "tabs") for a later "Tabs from
// other devices" UI (TabsFromOtherDevices).
//
// Privacy and size: only http(s) tabs of normal windows (private windows never reach the session
// model), at most 50 windows / 500 tabs, URLs up to 2048 bytes, titles cut to 256 bytes.

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "app/features/sync/collection_adapter.h"
#include "app/features/sync/collections/core/adapter_env.h"
#include "app/features/sync/collections/core/plain_record.h"

namespace veyra::session {
class SessionSyncAccess;
}

namespace veyra::sync {

class SyncMetaStore;

struct RemoteDeviceTabs {
  std::string device_id;
  pb::DeviceTabs tabs;  // device name, windows, updated_ms
};

inline constexpr size_t kMaxSyncedWindows = 50;
inline constexpr size_t kMaxSyncedTabs = 500;
inline constexpr size_t kMaxSyncedTabUrlBytes = 2048;
inline constexpr size_t kMaxSyncedTabTitleBytes = 256;

// |profile_key| registers the adapter for TabsFromOtherDevices(profile_key) ("" = not registered).
// |device_name| names this device in its record.
std::unique_ptr<CollectionAdapter> CreateTabsAdapter(std::function<session::SessionSyncAccess*()> find_session,
                                                     std::shared_ptr<SyncMetaStore> meta,
                                                     std::function<std::string()> device_name, std::string profile_key,
                                                     AdapterEnv env);

// Other devices' open tabs for the profile (directory name), newest first. Empty if the profile's
// tabs adapter is not running.
std::vector<RemoteDeviceTabs> TabsFromOtherDevices(const std::string& profile_key);

}  // namespace veyra::sync
