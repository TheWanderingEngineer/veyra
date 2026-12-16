// CEF-free geometry of a browser window's own chrome (unit tested in
// tests/unit/window_layout_test.cc):
//  - caption hit testing for Veyra's custom title area (WIN-002, WIN-003):
//    which part of the window a point is over — caption buttons, the drag
//    area (title strip and the sidebar's -webkit-app-region: drag regions),
//    the top resize band or ordinary client area;
//  - the vertical tab panel's width rules (VT-002);
//  - window placement (WIN-004): validating and parsing saved bounds,
//    cascading new windows and moving off-screen windows back onto a
//    visible monitor;
//  - theme colors reported by the sidebar (OSW-001).
// Every rectangle is in one coordinate space chosen by the caller (the app
// uses screen DIP for placement and hit testing, physical pixels for the top
// resize band).
//
//  - split view panes, their divider and the link preview card (WS-001).
// Covers: WIN-002, WIN-003, WIN-004, VT-002, OSW-001, PLT-007, WS-001

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::window {

struct Rect {
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;

  int right() const { return x + width; }
  int bottom() const { return y + height; }
  bool empty() const { return width <= 0 || height <= 0; }
  bool Contains(int px, int py) const {
    return px >= x && py >= y && px < right() && py < bottom();
  }
  bool operator==(const Rect&) const = default;
};

// The overlap of |a| and |b| (empty if they do not overlap).
Rect Intersect(const Rect& a, const Rect& b);
int64_t Area(const Rect& r);

// ---------------------------------------------------------------- hit test

// What a point of the window is over. Mirrors the Win32 HT* codes Veyra
// returns from WM_NCHITTEST (the platform layer maps them).
enum class FrameHit {
  kNowhere,  // Outside the window.
  kClient,   // Ordinary content: the sidebar's controls, the page.
  kCaption,  // Drag area: moves the window, double-click maximizes.
  kMinimize,
  kMaximize,  // Also the Windows 11 Snap Layouts anchor (HTMAXBUTTON).
  kClose,
  kTop,
  kTopLeft,
  kTopRight,
};

bool IsCaptionButton(FrameHit hit);

// A -webkit-app-region rectangle of the sidebar page (CefDraggableRegion).
struct DragRegion {
  Rect bounds;
  bool draggable = true;
};

// Later regions win over earlier ones where they overlap (Chromium builds
// the draggable area as union/difference in document order).
bool InDragRegions(const std::vector<DragRegion>& regions, int x, int y);

struct FrameGeometry {
  // The window's client area; points outside it are kNowhere.
  Rect client;
  // The title strip above the page and its caption buttons (empty rects
  // where a platform draws no buttons, e.g. macOS traffic lights).
  Rect strip;
  Rect minimize;
  Rect maximize;
  Rect close;
  // The sidebar's position and its drag regions (relative to |sidebar|).
  Rect sidebar;
  std::vector<DragRegion> sidebar_regions;
};

// Client-area hit test: caption buttons, then the strip and the sidebar's
// drag regions (kCaption), else kClient. Resize borders are separate
// (TopResizeHit) because the platform measures them in physical pixels.
FrameHit HitTestFrame(const FrameGeometry& g, int x, int y);

// The top resize band inside the client area (the OS frame above it is
// removed): kTop/kTopLeft/kTopRight within |band| of the top edge, corners
// within |corner| of the left/right edge; kClient elsewhere. No band while
// maximized or full screen. Coordinates are client-relative.
FrameHit TopResizeHit(int x, int y, int client_width, int band, int corner,
                      bool maximized_or_fullscreen);

// ------------------------------------------------------------ tab panel

// VT-002: the vertical tab panel (sidebar) width in DIP.
inline constexpr int kSidebarDefaultWidth = 264;
inline constexpr int kSidebarMinWidth = 200;
inline constexpr int kSidebarMaxWidth = 480;
// Icon-only rail of a collapsed panel: pinned tiles and favicons.
inline constexpr int kRailWidth = 52;
// WIN-007: in focus mode the panel is a thin edge at the window's left;
// hovering it opens the panel over the page (like the rail's peek).
inline constexpr int kFocusEdgeWidth = 6;
// A menu opened from the rail opens the panel over the page; after the last
// menu closes the rail comes back after this long (ms), unless another opens.
inline constexpr int kPopupPeekLingerMs = 150;
// The title strip above the page (caption buttons are 46 x 32 DIP, the
// Windows 11 caption button size).
inline constexpr int kStripHeight = 32;
inline constexpr int kCaptionButtonWidth = 46;

bool IsValidSidebarWidth(int64_t width);
int ClampSidebarWidth(int64_t width);

// ------------------------------------------------------ OS window buttons

// macOS: the frameless window's titlebar height (CefWindowDelegate::
// GetTitlebarHeight), which puts the traffic lights' centers at half of it:
// 21 DIP, the center of the sidebar's navigation row (4 DIP padding above a
// 34 DIP row, ui/src/components/NavBar.svelte), so they line up with Back /
// Forward / Reload.
inline constexpr int kMacTitlebarHeight = 42;

// What a double-click on a drag area does on macOS (System Settings >
// Desktop & Dock > "Double-click a window's title bar to").
enum class TitleDoubleClick { kZoom, kMinimize, kNone };

// From the AppleActionOnDoubleClick default ("Maximize" or "Fill": zoom to
// the screen's visible area, "Minimize", "None"; empty when unset) and the
// older AppleMiniaturizeOnDoubleClick, which counts only while the first is
// unset. Unknown values zoom, like AppKit's own default.
TitleDoubleClick ParseTitleDoubleClick(std::string_view action, bool legacy_minimize);

// The room (DIP) the sidebar keeps free at its top-left for OS-drawn window
// buttons (|buttons_inset|: platform::SystemButtonsInset()); none in full
// screen, where the OS hides them.
int SidebarButtonsInset(int buttons_inset, bool fullscreen);

// The room (DIP) the title strip keeps free at its left edge so the page
// title does not run under the window buttons: what the buttons need beyond
// the sidebar's laid-out width (the 52 DIP rail of a collapsed panel).
int StripLeadForButtons(int buttons_inset, int sidebar_width, bool fullscreen);

// -------------------------------------------------------------- placement

enum class ShowState { kNormal = 0, kMaximized = 1, kFullscreen = 2 };

// A window's restorable placement: its normal (restored) bounds in screen
// DIP and whether it was maximized or full screen. Minimized windows are
// saved with the state they had before.
struct Placement {
  Rect bounds;
  ShowState state = ShowState::kNormal;

  bool valid() const;
  bool operator==(const Placement&) const = default;
};

inline constexpr int kMinWindowWidth = 480;
inline constexpr int kMinWindowHeight = 360;
// Larger values are corrupt data, not a window.
inline constexpr int kMaxWindowExtent = 100000;
// Cascade step for new windows (Chrome uses a similar offset).
inline constexpr int kCascadeStep = 32;

std::optional<ShowState> ShowStateFromInt(int64_t value);

// "x,y,width,height,state" (the per-profile "window.lastPlacement" pref).
std::string SerializePlacement(const Placement& placement);
std::optional<Placement> ParsePlacement(std::string_view text);

// A centered default window on |work_area| (at most 1320 x 860).
Rect DefaultBounds(const Rect& work_area);

// |anchor| moved one cascade step down-right; starts again at the top-left
// of |work_area| when the result would leave it.
Rect CascadeBounds(const Rect& anchor, const Rect& work_area);

// Makes saved bounds usable on the current monitors (WIN-004): the window is
// kept on the work area it overlaps most (none: the one nearest to its
// center, else |work_areas[0]|), never larger than that work area and never
// smaller than the minimum size, its top strip below the work area's top
// edge and enough of it visible to grab (at least kMinVisible wide and the
// whole strip high). Bounds that already satisfy this are returned as they
// are. |work_areas| must not be empty (the primary display first).
inline constexpr int kMinVisible = 160;
Rect FitOnScreen(const Rect& bounds, const std::vector<Rect>& work_areas);

// ------------------------------------------------------- caption glyphs

// Minimize / maximize / restore / close drawn like the Windows 11 caption
// glyphs (a 10 DIP box, hairline strokes). Views cannot render the Segoe
// Fluent Icons glyphs (Chromium replaces private-use code points with
// U+FFFD), so the window code draws them as bitmaps for each scale factor.
enum class CaptionGlyph { kMinimize, kMaximize, kRestore, kClose };

inline constexpr int kCaptionGlyphDip = 10;

// Box and stroke size in pixels at |scale| (strokes stay one pixel up to
// 200 %, like the system's own buttons).
int CaptionGlyphPixels(float scale);
int CaptionGlyphStroke(float scale);

// Premultiplied 32-bit pixels, row-major, |size| x |size|, each
// 0xAARRGGBB (= BGRA bytes in memory on little-endian machines), coverage
// anti-aliased (4 x 4 samples) and tinted with |argb|.
std::vector<uint32_t> DrawCaptionGlyph(CaptionGlyph glyph, int size, int stroke,
                                       uint32_t argb);

// ------------------------------------------------------------- split view

// WS-001 (app/core/veyra_window_split.cc): two tabs side by side (or one above
// the other) in the page area. Each pane sits in a slot with a thin ring
// around the page (the focused pane's ring is the accent color, the other's
// the page area's background); between the two slots is the divider, the
// gap the user drags. Sizes in DIP; the functions take pixels and the
// window's device scale so the native windows line up exactly.
inline constexpr int kSplitGapDip = 8;    // The divider (grab area) between the slots.
inline constexpr int kSplitRingDip = 2;   // Around each pane's page.
inline constexpr int kSplitMinPaneDip = 320;        // Narrowest pane (left / right).
inline constexpr int kSplitMinPaneHeightDip = 200;  // Lowest pane (top / bottom).
// The first (left / top) slot's share of the room, in permille.
inline constexpr int kSplitRatioDefault = 500;
inline constexpr int kSplitRatioMin = 100;
inline constexpr int kSplitRatioMax = 900;

struct SplitGeometry {
  Rect first_slot;   // The first pane with its ring.
  Rect second_slot;
  Rect first;        // The first pane's page (the slot without its ring).
  Rect second;
  Rect divider;      // Between the slots, as tall (wide) as the area.
};

// |ratio| (permille) kept where both panes stay at least the minimum size in
// an area |extent_px| wide (high, |vertical|), and within kSplitRatioMin..
// kSplitRatioMax. An area too small for two minimum panes gets halves.
int ClampSplitRatio(int ratio, int extent_px, bool vertical, float scale);
// The panes of |area| (pixels) split at |ratio| (clamped as above).
SplitGeometry LayoutSplit(const Rect& area, int ratio, bool vertical, float scale);
// The ratio that puts the divider's middle at |pos_px| (x, or y when
// |vertical|, relative to |area|'s origin), clamped.
int SplitRatioAt(int pos_px, const Rect& area, bool vertical, float scale);

// Dragging a tab from the tab list over the page area: the outer parts of the
// area (kSplitDropEdgePermille of its width on each side) open the tab in a
// split on that side; the middle does nothing.
enum class SplitZone { kNone, kLeft, kRight };
inline constexpr int kSplitDropEdgePermille = 350;
SplitZone SplitDropZoneAt(int x, int y, const Rect& area);

// Link preview card (WS-001's link preview, app/core/veyra_window_preview.cc):
// about 75 % of the page area, centered, never closer than kPreviewMarginDip
// to its edges; a header strip at its top holds the site, the title and the
// buttons; the page fills the rest. Rects in DIP relative to the page area.
inline constexpr int kPreviewMarginDip = 24;
inline constexpr int kPreviewHeaderDip = 48;
inline constexpr int kPreviewMinWidthDip = 360;
inline constexpr int kPreviewMinHeightDip = 280;
struct PreviewGeometry {
  Rect card;  // The whole card (header and page).
  Rect page;  // The page below the header.
};
PreviewGeometry LayoutPreview(int area_width_dip, int area_height_dip);

// ------------------------------------------------------------------ theme

// "#rrggbb" (case-insensitive) as opaque ARGB 0xFFrrggbb.
std::optional<uint32_t> ParseHexColor(std::string_view text);
// |color| with its alpha replaced.
uint32_t WithAlpha(uint32_t argb, uint8_t alpha);

}  // namespace veyra::window
