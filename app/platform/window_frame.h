// Veyra's own title area on a top-level browser window (WIN-002, WIN-003,
// OSW-001, OSW-002; decision in docs/adr/0012-custom-window-frame.md).
//
// Windows: the CEF Views window keeps its native frame (Windows 11 rounded
// corners, shadow, resize borders, Aero Snap, Snap Layouts, system menu and
// animations all come from the OS) but its window procedure is subclassed:
// WM_NCCALCSIZE removes the caption so the client area reaches the top
// edge, WM_NCHITTEST answers HTCAPTION / HTMINBUTTON / HTMAXBUTTON / HTCLOSE
// / HTTOP for Veyra's own strip and sidebar, and the non-client mouse
// messages over the caption buttons are handled here (hover/press state,
// click) so Windows never paints its classic buttons. The buttons
// themselves are Views label buttons the window code paints.
// macOS: the window is frameless with the standard traffic lights (CEF's
// IsFrameless + WithStandardWindowButtons); this layer has nothing to do
// there (stub).
//
// Platform-specific (PLT-008): win/window_frame_win.cc, mac/window_frame_mac.mm.

#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "app/core/window_layout.h"
#include "include/cef_browser.h"

namespace veyra::platform {

// Supplied by the window code; called on the UI thread from the window
// procedure.
class WindowFrameDelegate {
 public:
  virtual ~WindowFrameDelegate() = default;
  // What the point of the client area (client-relative pixels) is over:
  // kCaption, a caption button or kClient (resize bands are handled here).
  virtual window::FrameHit FrameHitTest(const CefPoint& client_px) = 0;
  // Caption button visual state: the hovered and the pressed button
  // (kClient: none).
  virtual void OnCaptionButtonsChanged(window::FrameHit hovered,
                                       window::FrameHit pressed) = 0;
  // A caption button was clicked (pressed and released over it).
  virtual void OnCaptionButtonClicked(window::FrameHit button) = 0;
};

class WindowFrame {
 public:
  // Takes over the title area of |window| (null if the platform does not
  // need to, e.g. macOS). |delegate| must outlive the returned object.
  static std::unique_ptr<WindowFrame> Install(CefWindowHandle window,
                                              WindowFrameDelegate* delegate);
  virtual ~WindowFrame() = default;

  // OSW-001: dark or light system-drawn parts (border, system menu, Snap
  // Layouts flyout) to match Veyra's theme.
  virtual void SetDarkMode(bool dark) = 0;

  // Tests (--veyra-window-test): the hit-test code (Win32 HT*) the OS would
  // get for a point in screen pixels, routed like a real mouse message
  // (deepest child window first, HTTRANSPARENT goes to the parent); and a
  // synthetic non-client click at a point (screen pixels) sent to this
  // window only (never global input): press/release on a caption button, or
  // the double-click sequence anywhere (caption: maximize/restore).
  virtual int HitTestForTest(const CefPoint& screen_px) = 0;
  virtual void ClickForTest(const CefPoint& screen_px, bool double_click) = 0;
  // The window rectangle and client origin in screen pixels.
  virtual CefRect WindowRectPx() = 0;
  virtual CefPoint ClientOriginPx() = 0;
  // Width of the resize band inside the client area at the top (pixels).
  virtual int TopResizeBandPx() = 0;
};

// The CEF Views window should be created frameless (macOS: traffic lights
// over Veyra's own content) instead of with the native frame Install()
// adapts (Windows).
bool UseFramelessCefWindow();
// Veyra paints minimize/maximize/close itself (Windows); false where the
// OS draws them (macOS traffic lights).
bool DrawsOwnCaptionButtons();
// Space the OS-drawn window buttons take at the top-left of the window
// (macOS traffic lights), in DIP; 0 elsewhere. The sidebar keeps it free.
int SystemButtonsInset();
// The user's OS-level light/dark app theme (Windows: AppsUseLightTheme).
bool SystemPrefersDark();
// PLT-007: how the process is DPI aware ("per-monitor-v2", ...), for tests.
std::string DescribeDpiAwareness(CefWindowHandle window);

}  // namespace veyra::platform
