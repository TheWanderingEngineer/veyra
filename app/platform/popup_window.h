// Native look of Veyra's frameless popup windows (extension action popups,
// EXT-003 / EXT-009): the OS frame a first-class browser gives its bubbles.
//
// Windows 11: DWM rounded corners (DWMWA_WINDOW_CORNER_PREFERENCE) and a
// 1 px DWM border in Veyra's theme color (DWMWA_BORDER_COLOR); a soft drop
// shadow drawn by a click-through companion window that follows the popup
// (DWM draws its own only for framed windows); whole-window opacity for the
// open animation (a layered window while it fades in, the shadow fades
// along). Windows 10 keeps square corners and no border color.
// macOS: a non-opaque window whose content layer has 10 pt continuous
// rounded corners and a one-pixel border; AppKit draws the shadow from that
// shape; the fade is the window's alphaValue.
//
// Covers: EXT-003, EXT-009

#pragma once

#include <cstdint>
#include <string>

#include "include/cef_browser.h"

namespace veyra::platform {

// Rounded corners, a 1 px border in |border_argb| (alpha ignored) and a soft
// drop shadow (stronger on |dark| themes, where a light one would vanish).
// Call once, right after the window was created and before it is shown.
// The shadow appears with the first SetPopupWindowOpacity / ClearPopupWindowOpacity.
// Returns what was applied, for logs and tests ("round+border+shadow").
std::string StylePopupWindow(CefWindowHandle window, uint32_t border_argb, bool dark);

// Whole-window opacity (0..1) for the open animation. False if the window
// cannot be made translucent (then it just appears).
bool SetPopupWindowOpacity(CefWindowHandle window, double opacity);
// Ends the animation: fully opaque, ordinary (non-layered) window again.
void ClearPopupWindowOpacity(CefWindowHandle window);
// Current whole-window opacity (1 when not translucent), for tests.
double PopupWindowOpacity(CefWindowHandle window);

// The user turned animations off (Windows: Settings > Accessibility >
// Visual effects > Animation effects; macOS: Reduce motion).
bool SystemPrefersReducedMotion();

// Mouse position in screen pixels (macOS: Chromium's screen points, origin
// at the primary display's top-left); false if unknown.
bool CursorScreenPointPx(CefPoint* out);
// The primary mouse button is down right now.
bool PrimaryMouseButtonDown();
// Windows: 1 ms timer resolution while |on| (a short native animation,
// VT-006), so 16 ms delayed tasks run at 60 fps instead of on 15.6 ms ticks;
// off again right after. macOS: nothing to do.
void SetPreciseTimers(bool on);

// Whether |window| is the active (foreground-input) window of this process.
bool IsActiveWindow(CefWindowHandle window);

// Tests: copies what is on screen in |screen_px| (screen pixels) to a 24-bit
// BMP file at |path| (UTF-8). Reads the screen only, sends no input.
bool CaptureScreenRectToBmp(const CefRect& screen_px, const std::string& path);

// Tests: the color (0xFFRRGGBB) of the pixel |inset_px| screen pixels in
// from the top-right corner of |window|, as its top-level window shows it
// (Windows: PrintWindow with PW_RENDERFULLCONTENT, so windows of other apps
// covering it do not matter). False if it cannot be read (macOS: always).
bool SampleWindowTopRightPixel(CefWindowHandle window, int inset_px, uint32_t* argb);

}  // namespace veyra::platform
