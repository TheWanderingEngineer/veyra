#include "app/platform/win/tab_close_guard_win.h"

#include <cwchar>

namespace veyra::platform::win {
namespace {

struct PopupScan {
  HWND root = nullptr;
  int count = 0;
};

BOOL CALLBACK CountOwnedPopup(HWND hwnd, LPARAM lp) {
  auto* scan = reinterpret_cast<PopupScan*>(lp);
  if (IsChromiumTopmostPopup(hwnd) && GetWindow(hwnd, GW_OWNER) == scan->root) {
    ++scan->count;
  }
  return TRUE;
}

}  // namespace

bool IsChromiumTopmostPopup(HWND hwnd) {
  if (!hwnd || !IsWindow(hwnd)) return false;
  const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
  const LONG_PTR ex_style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
  if ((style & WS_CHILD) || !(ex_style & WS_EX_TOPMOST)) return false;
  wchar_t name[64] = {};
  GetClassNameW(hwnd, name, 64);
  return wcsncmp(name, L"Chrome_WidgetWin_", 17) == 0;
}

int CountPopupsThatMayOutliveTab(HWND window) {
  if (!window || !IsWindow(window)) return 0;
  PopupScan scan;
  scan.root = GetAncestor(window, GA_ROOT);
  if (!scan.root) return 0;
  // Top-level windows of this thread only: the popups live on the UI thread,
  // like the tab windows.
  EnumThreadWindows(GetCurrentThreadId(), CountOwnedPopup,
                    reinterpret_cast<LPARAM>(&scan));
  return scan.count;
}

}  // namespace veyra::platform::win
