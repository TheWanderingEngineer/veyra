// UI-042 on Windows: NotifyNetworkConnectivityHintChange (iphlpapi, Windows
// 10 2004+) reports the same connectivity level as the taskbar's network
// icon. Resolved at run time so a missing export only disables the indicator.

#include "app/platform/network_status.h"

// clang-format off
#include <winsock2.h>
#include <ws2ipdef.h>
#include <windows.h>
#include <iphlpapi.h>  // netioapi.h needs the headers above, in this order.
// clang-format on

#include <memory>

#include "include/base/cef_callback.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra::platform {
namespace {

using NotifyHintFn = DWORD(WINAPI*)(PNETWORK_CONNECTIVITY_HINT_CHANGE_CALLBACK,
                                    PVOID, BOOLEAN, PHANDLE);
using CancelFn = DWORD(WINAPI*)(HANDLE);

HANDLE g_handle = nullptr;
CancelFn g_cancel = nullptr;
// UI thread only.
std::function<void(bool)>& Callback() {
  static std::function<void(bool)> callback;
  return callback;
}

void DeliverOnUi(bool online) {
  CEF_REQUIRE_UI_THREAD();
  if (Callback()) Callback()(online);
}

// Thread pool thread.
VOID CALLBACK OnHintChanged(PVOID, NL_NETWORK_CONNECTIVITY_HINT hint) {
  const bool offline =
      hint.ConnectivityLevel == NetworkConnectivityLevelHintNone ||
      hint.ConnectivityLevel == NetworkConnectivityLevelHintLocalAccess;
  CefPostTask(TID_UI, base::BindOnce(&DeliverOnUi, !offline));
}

}  // namespace

bool StartConnectivityMonitor(std::function<void(bool online)> on_change) {
  CEF_REQUIRE_UI_THREAD();
  Callback() = std::move(on_change);
  if (g_handle) return true;
  HMODULE iphlpapi = ::LoadLibraryExW(L"iphlpapi.dll", nullptr,
                                      LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (!iphlpapi) return false;
  auto notify = reinterpret_cast<NotifyHintFn>(
      ::GetProcAddress(iphlpapi, "NotifyNetworkConnectivityHintChange"));
  g_cancel = reinterpret_cast<CancelFn>(
      ::GetProcAddress(iphlpapi, "CancelMibChangeNotify2"));
  if (!notify || !g_cancel) return false;
  // InitialNotification = TRUE: the current state arrives right away.
  HANDLE handle = nullptr;
  if (notify(&OnHintChanged, nullptr, TRUE, &handle) != NO_ERROR) return false;
  g_handle = handle;
  return true;
}

void StopConnectivityMonitor() {
  if (g_handle && g_cancel) g_cancel(g_handle);  // Waits for callbacks.
  g_handle = nullptr;
  Callback() = nullptr;
}

}  // namespace veyra::platform
