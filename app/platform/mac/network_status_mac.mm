// UI-042 on macOS: not implemented yet (nw_path_monitor is the natural fit).
// The sidebar's offline indicator never shows.

#include "app/platform/network_status.h"

namespace veyra::platform {

bool StartConnectivityMonitor(std::function<void(bool online)> on_change) {
  return false;
}

void StopConnectivityMonitor() {}

}  // namespace veyra::platform
