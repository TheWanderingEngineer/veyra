// THM-004 on Windows: the accent color from the registry (read only) and its changes from a hidden window.
#if defined(_WIN32)
#include <windows.h>

#include <cwchar>

#include "app/features/settings/system_accent.h"

namespace veyra::settings::internal {
namespace {

constexpr wchar_t kClass[] = L"VeyraSystemAccentWatch";

std::optional<uint32_t> ReadAbgr(const wchar_t* key, const wchar_t* value) {
  DWORD abgr = 0;
  DWORD size = sizeof(abgr);
  if (RegGetValueW(HKEY_CURRENT_USER, key, value, RRF_RT_REG_DWORD, nullptr, &abgr, &size) != ERROR_SUCCESS) {
    return std::nullopt;
  }
  // 0xAABBGGRR -> 0xRRGGBB.
  return ((abgr & 0xFF) << 16) | (abgr & 0xFF00) | ((abgr >> 16) & 0xFF);
}

LRESULT CALLBACK WatchProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
  if (msg == WM_DWMCOLORIZATIONCOLORCHANGED ||
      (msg == WM_SETTINGCHANGE && lparam &&
       std::wcscmp(reinterpret_cast<const wchar_t*>(lparam), L"ImmersiveColorSet") == 0)) {
    NotifySystemAccentChanged();
  }
  return DefWindowProcW(hwnd, msg, wparam, lparam);
}

}  // namespace

std::optional<uint32_t> ReadPlatformAccent() {
  if (auto c = ReadAbgr(L"Software\\Microsoft\\Windows\\DWM", L"AccentColor")) return c;
  return ReadAbgr(L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent", L"AccentColorMenu");
}

void StartPlatformAccentWatch() {
  // A hidden top-level window (never shown, no taskbar entry): broadcast setting changes reach only top-level
  // windows, not message-only ones. Lives as long as the process.
  WNDCLASSEXW wc = {sizeof(wc)};
  wc.lpfnWndProc = WatchProc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = kClass;
  RegisterClassExW(&wc);
  CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, wc.hInstance,
                  nullptr);
}

}  // namespace veyra::settings::internal
#endif  // defined(_WIN32)
