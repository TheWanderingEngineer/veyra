// The "tabs" collection (docs/SYNC_PROTOCOL.md 13; SYNC-011): this device's open windows, tabs
// and tab groups as one DeviceTabs record (natural ID = this device's sync device ID). Owner-only:
// only the owner writes its record, so it never really conflicts (on CONFLICT the owner's copy
// wins). Other devices' records are kept (SyncMetaStore namespace "tabs") for the "Tabs from other
// devices" panel (TabsFromOtherDevices, app/features/synctabs). Uploads are debounced (TabsDebounce).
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

// When this device's record goes out after local tab changes: kTabsQuietMs after the last change, but
// at most kTabsMaxDelayMs after the first one not sent yet (a page that keeps retitling itself does not
// hold the upload back forever). Changes that leave the record as it was (a favicon, a placement) send
// nothing. Stop() (window closed with the profile, app quit, sync paused) hands a pending record over at
// once: the engine keeps it in its outbox (sync.db) and uploads it at the latest at the next start.
inline constexpr int64_t kTabsQuietMs = 3000;
inline constexpr int64_t kTabsMaxDelayMs = 15000;

// The debounce timing above, without timers (unit tested).
class TabsDebounce {
 public:
  // A change at |now_ms|: the delay of the timer to start, or -1 if one is running already.
  int64_t OnChange(int64_t now_ms);
  // The timer fired at |now_ms|: 0 = upload now (and idle again), else the delay of the next timer.
  int64_t OnTimer(int64_t now_ms);
  bool pending() const { return first_ms_ >= 0; }
  void Reset() { first_ms_ = last_ms_ = -1; }

 private:
  int64_t first_ms_ = -1;
  int64_t last_ms_ = -1;
};

// |profile_key| registers the adapter for TabsFromOtherDevices(profile_key) ("" = not registered).
// |device_name| names this device in its record.
std::unique_ptr<CollectionAdapter> CreateTabsAdapter(std::function<session::SessionSyncAccess*()> find_session,
                                                     std::shared_ptr<SyncMetaStore> meta,
                                                     std::function<std::string()> device_name, std::string profile_key,
                                                     AdapterEnv env);

// Other devices' open tabs for the profile (directory name), newest first. Empty if the profile's
// tabs adapter is not running (signed out, the profile is not synced or its "Open tabs" switch is off).
std::vector<RemoteDeviceTabs> TabsFromOtherDevices(const std::string& profile_key);

// |observer| runs (UI thread) after other devices' tabs of |profile_key| changed or were loaded; one
// per profile, nullptr removes it. The "Tabs from other devices" panel (app/features/synctabs).
void SetOtherTabsObserver(const std::string& profile_key, std::function<void()> observer);

}  // namespace veyra::sync
