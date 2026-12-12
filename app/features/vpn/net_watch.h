// Notices network changes and sleep/wake for the VPN engine's `network_changed` hint (docs/bridge/vpn_engine.md):
// without it a Wi-Fi switch means up to ~25 s of failing requests until WireGuard's keepalive notices.
//
// A background thread checks every 2 s: the set of the machine's up, non-loopback interface addresses (Windows:
// GetAdaptersAddresses, macOS: getifaddrs) and whether the wall clock jumped ahead of the steady clock by more than
// 10 s (the machine slept). Either fires |on_change| on the CEF UI thread. Runs only between Start and Stop (the VPN
// feature starts it while an engine runs). Covers: VPN-003.
#pragma once

#include <functional>

namespace veyra::vpn {

// |on_change| runs on the CEF UI thread. A second Start replaces the callback.
void StartNetWatch(std::function<void()> on_change);
// Stops the thread (joins it; at most one poll interval). Safe when not started.
void StopNetWatch();

}  // namespace veyra::vpn
