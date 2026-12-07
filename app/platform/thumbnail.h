// Page thumbnails for the tab hover cards (TAB-008): a small JPEG of what a
// window shows in one of its regions, taken from the OS compositor's copy of
// this process's own window. No DevTools (a DevTools client attached to a
// tab stays attached for the browser's life and turns off the hung-page
// notice, SES-006; app/core/veyra_window_memory.cc), nothing sent to the
// page, nothing on screen changes. Platform-specific (PLT-008).
//
// Windows: PrintWindow(PW_RENDERFULLCONTENT) of the top-level window (the
// DirectComposition content of Chrome-style tabs included) on the UI thread;
// the region is then scaled with WIC (Fant) and encoded as JPEG off the UI
// thread. macOS 14.4 and later: ScreenCaptureKit's screenshot of the app's
// own window, listed by SCShareableContent's current-process content, which
// the system lets an app capture without the screen recording permission
// (no prompt; Chromium draws the page in a remote layer that only the window
// server's copy has). The window server scales it to the picture's size;
// ImageIO encodes the JPEG. Older macOS: the cards show the site's icon.
//
// Covers: TAB-008

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "include/cef_browser.h"

namespace veyra::platform {

// True where CaptureWindowRegion can work.
bool CanCaptureThumbnails();

// Pixels of a captured region: 32-bit BGRX rows, top-down, no padding.
struct CapturedPixels {
  std::vector<uint8_t> bgrx;
  int width = 0;
  int height = 0;
};

// The |region_px| part (client pixels) of top-level window |window| as it is
// shown now. False for a minimized or hidden window, a region smaller than
// 16 x 16 px, and where not available. UI thread.
bool CaptureWindowRegion(CefWindowHandle window, const CefRect& region_px, CapturedPixels* out);

// The same, for every platform: |done| gets the pixels (null on failure) on
// the UI thread, at once (Windows: CaptureWindowRegion) or later (macOS,
// where the window server answers asynchronously and already scales the
// region down to fit |max_width| x |max_height|). UI thread.
using CaptureDone = std::function<void(std::shared_ptr<CapturedPixels> pixels)>;
void CaptureWindowRegionAsync(CefWindowHandle window, const CefRect& region_px, int max_width,
                              int max_height, CaptureDone done);

// |pixels| scaled down to fit |max_width| x |max_height| (aspect kept),
// as JPEG at |quality| (1..100). Empty on failure. Any thread.
std::string EncodeThumbnailJpeg(const CapturedPixels& pixels, int max_width, int max_height,
                                int quality);

}  // namespace veyra::platform
