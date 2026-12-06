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
// thread. macOS: not available (Chromium draws the page in a remote layer
// that only a screen capture reads, which needs the screen recording
// permission; Veyra never asks for it), so the cards show the site's icon.
//
// Covers: TAB-008

#pragma once

#include <cstdint>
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

// |pixels| scaled down to fit |max_width| x |max_height| (aspect kept),
// as JPEG at |quality| (1..100). Empty on failure. Any thread.
std::string EncodeThumbnailJpeg(const CapturedPixels& pixels, int max_width, int max_height,
                                int quality);

}  // namespace veyra::platform
