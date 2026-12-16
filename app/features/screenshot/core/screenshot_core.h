// Screenshot tool (PG-007): the CEF-free parts. File names, the geometry between the overlay (CSS pixels of the
// page area), the captured picture (device pixels) and the page (its own CSS pixels, zoomed), and the plan of a
// full-page capture. Unit tested in tests/unit/screenshot_core_test.cc.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace veyra::screenshot {

// The largest picture Veyra captures or edits: Chromium's canvas and texture limits (16384 px per side), and about
// 120 million pixels (480 MB as RGBA while the editor holds it).
inline constexpr int kMaxSidePx = 16384;
inline constexpr int64_t kMaxAreaPx = 120'000'000;

struct LocalTime {
  int year = 1970, month = 1, day = 1, hour = 0, minute = 0, second = 0;
};

// "Screenshot 2026-12-16 at 10.42 – example.com.png": the local date and time (24 h, '.' between hour and minute
// as ':' is not allowed in Windows file names), then the page's site (no "www.") when it has one, then |ext| ("png"
// or "jpg"). |site| comes from the page's address (SiteForFileName); characters not allowed in file names on
// Windows or macOS are replaced; the name stays under 120 bytes (UTF-8 kept whole).
std::string FileName(const LocalTime& t, std::string_view site, std::string_view ext);

// The part of |url| the file name shows: the host of an http(s) address without "www." (IDN hosts stay in their
// punycode form), "" for anything else (internal pages, files, data:).
std::string SiteForFileName(std::string_view url);

// A file name that is safe on Windows and macOS: no control characters, no \ / : * ? " < > |, no leading or trailing
// dots or spaces, at most |max_bytes| bytes without cutting a UTF-8 sequence. "Screenshot" if nothing is left.
std::string SafeFileName(std::string_view name, size_t max_bytes = 120);

struct Rect {
  double x = 0, y = 0, width = 0, height = 0;
  bool empty() const { return !(width > 0) || !(height > 0); }
};
struct PixelRect {
  int x = 0, y = 0, width = 0, height = 0;
  bool empty() const { return width <= 0 || height <= 0; }
};

// The rectangle between two points of a drag (any direction).
Rect FromPoints(double x1, double y1, double x2, double y2);

// |r| (overlay CSS pixels; the overlay shows the whole picture in |view_width| x |view_height| CSS pixels) as pixels
// of a |image_width| x |image_height| picture: scaled, rounded outward to whole pixels and clipped to the picture.
// Empty when |r| is outside the picture or a size is not positive.
PixelRect ToImagePixels(const Rect& r, double view_width, double view_height, int image_width, int image_height);

// The size readout of a selection: "1280 × 720" in picture pixels (what the saved file will have).
std::string SizeLabel(const PixelRect& r);

// A rectangle of the page (its CSS pixels, relative to the viewport, as getBoundingClientRect gives it) in overlay
// CSS pixels: times the page zoom factor (the overlay itself is never zoomed).
Rect PageToOverlay(const Rect& page_css, double zoom);
// An overlay point in the page's CSS pixels (for elementFromPoint).
void OverlayToPage(double x, double y, double zoom, double* page_x, double* page_y);

// A full-page capture: the page's content size (CSS pixels at the page's zoom, as Page.getLayoutMetrics'
// cssContentSize gives it) and the device scale factor (picture pixels per CSS pixel). Captures the whole width and
// as much height as the limits allow, from the top.
struct FullPagePlan {
  double clip_width = 0, clip_height = 0;  // CSS pixels for Page.captureScreenshot's clip.
  int image_width = 0, image_height = 0;   // The picture this gives (device pixels).
  bool truncated = false;                  // The page is longer than the limits: only its top part.
  bool ok = false;
};
FullPagePlan PlanFullPage(double content_width, double content_height, double device_scale);

// The width and height in a PNG file's header (its IHDR chunk). False if |data| does not start like a PNG.
bool PngSize(const unsigned char* data, size_t size, int* width, int* height);

}  // namespace veyra::screenshot
