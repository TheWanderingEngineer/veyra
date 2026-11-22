// OS internet connectivity for the sidebar's offline indicator (UI-042).
// Platform-specific (Windows: NotifyNetworkConnectivityHintChange; macOS: not
// implemented yet, the indicator never shows).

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

}  // namespace veyra::platform
