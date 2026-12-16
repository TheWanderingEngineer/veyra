// Follow the system accent (THM-004): the OS accent color (Windows: Settings > Personalization > Colors > Accent
// color; macOS: System Settings > Appearance > Accent color) and a signal when it changes. Read-only: Veyra never
// changes a system setting. UI thread only. The derivation is core/accent_derive.h; SettingsFeature serves it.
//
// Windows: the DWORD HKCU\Software\Microsoft\Windows\DWM\AccentColor (0xAABBGGRR), read when asked (microseconds);
// changes arrive as WM_SETTINGCHANGE "ImmersiveColorSet" / WM_DWMCOLORIZATIONCOLORCHANGED at a hidden top-level
// window, created only once something follows the system accent. macOS: NSColor.controlAccentColor in sRGB, changes
// from NSSystemColorsDidChangeNotification. Nothing polls; bursts of change messages are folded into one (200 ms).
//
// Covers: THM-004

#pragma once

#include <cstdint>
#include <functional>
#include <optional>

namespace veyra::settings {

// 0xRRGGBB, or nullopt where the OS has none (or it cannot be read).
std::optional<uint32_t> SystemAccentColor();

// |changed| runs on the UI thread after the OS accent changed. Starts watching the OS on the first call. Returns an id
// for RemoveSystemAccentObserver.
int AddSystemAccentObserver(std::function<void()> changed);
void RemoveSystemAccentObserver(int id);

namespace internal {
// Platform parts (system_accent_win.cc, system_accent_mac.mm): read the color; start watching (once), calling
// NotifySystemAccentChanged on the UI thread at every change.
std::optional<uint32_t> ReadPlatformAccent();
void StartPlatformAccentWatch();
void NotifySystemAccentChanged();
}  // namespace internal

}  // namespace veyra::settings
