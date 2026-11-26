// OS internet connectivity for the sidebar's offline indicator (UI-042), and whether the network is
// metered (sync, SYNC-014).
// Platform-specific (Windows: NotifyNetworkConnectivityHintChange; macOS:
// Network.framework's nw_path_monitor).

#pragma once

#include <functional>

namespace veyra::platform {

// Starts watching connectivity. |on_change| runs on the CEF UI thread: once
// with the current state soon after the call, then on every change. |online|
// is false only when the OS reports no internet access at all (no network,
// or local network only); unknown states count as online. Returns false if
// the OS cannot report connectivity (|on_change| is then never called).
// One monitor per process; a second call replaces the callback.
bool StartConnectivityMonitor(std::function<void(bool online)> on_change);

// Stops watching (before CEF shuts down). Safe to call when not started.
void StopConnectivityMonitor();

// SYNC-014: whether the current network is metered (Windows: the connectivity hint's cost is fixed or
// variable, or roaming / over the data limit, as in Settings > Network "metered connection"; macOS:
// the path is expensive (cellular, hotspot) or constrained (Low Data Mode)). Same contract as the
// connectivity monitor: |on_change| on the CEF UI thread, once soon and on every change; false when
// unknown. Independent of StartConnectivityMonitor (its own OS registration).
bool StartMeteredMonitor(std::function<void(bool metered)> on_change);
void StopMeteredMonitor();

}  // namespace veyra::platform
