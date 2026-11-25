// UI-042 on macOS: Network.framework's path monitor (nw_path_monitor), the
// system's own view of whether any interface can reach a network. It reports
// the current path right after it starts and every change after that, on
// the main queue (the CEF UI thread on macOS). Offline is only a path the
// system reports as unsatisfied (no usable interface); "satisfiable" paths
// (VPN on demand, cellular) count as online, like unknown states.
// Test builds: --veyra-test-network-interface=<wifi|wired|cellular|loopback>
// watches only that kind of interface, so a test can see the offline state
// (a Mac without cellular) without touching the machine's network.

#include "app/platform/network_status.h"

#import <Foundation/Foundation.h>
#import <Network/Network.h>

#include <string>

#include "include/base/cef_callback.h"
#include "include/cef_command_line.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"

namespace veyra::platform {
namespace {

nw_path_monitor_t g_monitor = nil;

// UI thread only.
std::function<void(bool)>& Callback() {
  static std::function<void(bool)> callback;
  return callback;
}

void DeliverOnUi(bool online) {
  CEF_REQUIRE_UI_THREAD();
  if (Callback()) Callback()(online);
}

nw_path_monitor_t CreateMonitor() {
#if VEYRA_TEST_HOOKS
  const std::string only = CefCommandLine::GetGlobalCommandLine()
                               ->GetSwitchValue("veyra-test-network-interface")
                               .ToString();
  if (!only.empty()) {
    nw_interface_type_t type = nw_interface_type_other;
    if (only == "wifi") type = nw_interface_type_wifi;
    if (only == "wired") type = nw_interface_type_wired;
    if (only == "cellular") type = nw_interface_type_cellular;
    if (only == "loopback") type = nw_interface_type_loopback;
    return nw_path_monitor_create_with_type(type);
  }
#endif
  return nw_path_monitor_create();
}

}  // namespace

bool StartConnectivityMonitor(std::function<void(bool online)> on_change) {
  CEF_REQUIRE_UI_THREAD();
  Callback() = std::move(on_change);
  if (g_monitor) return true;
  g_monitor = CreateMonitor();
  if (!g_monitor) return false;
  nw_path_monitor_set_queue(g_monitor, dispatch_get_main_queue());
  nw_path_monitor_set_update_handler(g_monitor, ^(nw_path_t path) {
    const bool online = nw_path_get_status(path) != nw_path_status_unsatisfied;
    // A task, not a direct call: the main queue runs outside CEF's tasks.
    CefPostTask(TID_UI, base::BindOnce(&DeliverOnUi, online));
  });
  nw_path_monitor_start(g_monitor);
  return true;
}

void StopConnectivityMonitor() {
  if (g_monitor) nw_path_monitor_cancel(g_monitor);
  g_monitor = nil;
  Callback() = nullptr;
}

}  // namespace veyra::platform
