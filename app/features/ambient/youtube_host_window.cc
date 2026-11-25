#include "app/features/ambient/youtube_host_window.h"

#if defined(_WIN32)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace veyra::ambient_host {

namespace {

constexpr wchar_t kClassName[] = L"VeyraAmbientHost";
// Where Windows itself parks minimized windows: outside every monitor.
// Chromium decides whether a page is visible from where its top-level
// window is, not only from whether it is shown: a (hidden) window whose
// rectangle lies on a monitor and under no other window counts as visible,
// and its page then renders all the time. Out here it never does.
constexpr int kOffscreen = -32000;

LRESULT CALLBACK HostWndProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  switch (message) {
    case WM_MOUSEACTIVATE:
      return MA_NOACTIVATEANDEAT;
    case WM_CLOSE:
      // Only DestroyHostWindow closes it (never a stray WM_CLOSE).
      return 0;
    case WM_WINDOWPOSCHANGING: {
      // Nothing shows or moves it: not a shell "show all windows", not a
      // tool that cascades or rescues off-screen windows.
      WINDOWPOS* pos = reinterpret_cast<WINDOWPOS*>(lparam);
      pos->flags &= ~static_cast<UINT>(SWP_SHOWWINDOW);
      if (!(pos->flags & SWP_NOMOVE)) {
        pos->x = kOffscreen;
        pos->y = kOffscreen;
      }
      return 0;
    }
    default:
      return DefWindowProcW(hwnd, message, wparam, lparam);
  }
}

bool RegisterHostClass() {
  static const ATOM atom = [] {
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = HostWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kClassName;
    return RegisterClassExW(&wc);
  }();
  return atom != 0;
}

}  // namespace

CefWindowHandle CreateHostWindow() {
  if (!RegisterHostClass()) return nullptr;
  // Not WS_VISIBLE, and never shown. A tool window has no taskbar button and
  // is not in the Alt+Tab list even if something did show it; WS_DISABLED
  // and WS_EX_NOACTIVATE keep input and focus away.
  return CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kClassName, L"",
                         WS_POPUP | WS_DISABLED | WS_CLIPCHILDREN, kOffscreen, kOffscreen, kHostWidth, kHostHeight,
                         nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
}

void ConfigureBrowserWindow(CefWindowInfo& info, CefWindowHandle host) {
  info.SetAsChild(host, CefRect(0, 0, kHostWidth, kHostHeight));
  info.ex_style |= WS_EX_NOACTIVATE;
}

void DestroyHostWindow(CefWindowHandle host) {
  if (host && IsWindow(host)) DestroyWindow(host);
}

bool IsHostWindowHidden(CefWindowHandle host) {
  return host && IsWindow(host) && !IsWindowVisible(host);
}

}  // namespace veyra::ambient_host

#elif !defined(__APPLE__)  // macOS: youtube_host_window_mac.mm.

namespace veyra::ambient_host {

CefWindowHandle CreateHostWindow() { return {}; }
void ConfigureBrowserWindow(CefWindowInfo&, CefWindowHandle) {}
void DestroyHostWindow(CefWindowHandle) {}
bool IsHostWindowHidden(CefWindowHandle) { return false; }

}  // namespace veyra::ambient_host

#endif
