// Quick Wheel (UI-060): the per-platform parts. Screen coordinates here are CEF's screen DIPs (Windows: DIPs of
// the virtual screen, CefDisplay::ConvertScreenPointFromPixels; macOS: points with the origin at the primary
// display's top-left corner).
//
// Surface: the overlay's native window. A borderless, non-activating, per-pixel transparent window owned by the
// browser window (so it stays above it and never gets a taskbar button / Dock entry), showing the off-screen
// rendered wheel page (premultiplied BGRA). Windows: a layered WS_POPUP window (UpdateLayeredWindow); macOS: a
// non-opaque NSPanel child window whose layer shows the frame. While the right button is held it takes the mouse
// (Windows: SetCapture; macOS: an NSEvent local monitor on Veyra's own events) and reports moves and the release;
// in click mode it reports clicks (and a press elsewhere, which closes the wheel).
//
// Input (how a hold starts):
//  - Windows (wheel_input_win.cc): a WH_GETMESSAGE hook on the browser's UI thread (Veyra's own windows only,
//    never a desktop-wide hook) watches right presses on page windows. Held still for the hold time, it posts a
//    right release to that same window, so Chromium raises the context menu for the press now; RunContextMenu then
//    asks TakeHold() and opens the wheel instead of the menu (the menu's parameters give the context: link, image,
//    selection, video). The user's real release later is the wheel's.
//  - macOS (wheel_input_mac.mm): the menu already comes on the press (macOS convention), so RunContextMenu itself
//    waits: TrackHold() follows the mouse for up to the hold time in an event tracking loop (as a menu does) and
//    says whether the button came up (show the normal menu), moved away (the normal menu too) or stayed (the wheel).

#pragma once

#include <functional>
#include <memory>

#include "include/cef_base.h"
#include "include/internal/cef_types_wrappers.h"
#include "veyra_build_config.h"

namespace veyra::wheel::platform {

struct SurfaceEvents {
  std::function<void(double x, double y)> moved;     // pointer moved (screen DIPs)
  std::function<void(double x, double y)> released;  // the right button came up
  std::function<void(double x, double y)> clicked;   // a left press on the wheel (click mode)
  std::function<void()> dismissed;                   // Esc, a press elsewhere, focus lost, capture lost
};

class Surface {
 public:
  static std::unique_ptr<Surface> Create(SurfaceEvents events);
  virtual ~Surface() = default;

  // Puts the window at |dip_bounds| (screen DIPs) above |owner| (the browser window's handle); |scale| is the
  // display's device scale factor the frames are rendered at.
  virtual void Place(CefWindowHandle owner, const CefRect& dip_bounds, float scale) = 0;
  // A new frame: |width| x |height| device pixels, premultiplied BGRA, top-down.
  virtual void Paint(const void* bgra, int width, int height) = 0;
  virtual void Show() = 0;
  virtual void Hide() = 0;
  virtual bool visible() const = 0;
  // Release mode: follow the pointer and report the right release (|on| while the button is held).
  virtual void TrackRightButton(bool on) = 0;
  // Click mode: report left clicks on the wheel and dismiss on presses elsewhere.
  virtual void SetClickMode(bool on) = 0;
};

// The pointer's position (screen DIPs).
bool PointerPosition(double* x, double* y);
// The display scale factor and work area (screen DIPs) at a point.
float ScaleAt(double x, double y, CefRect* work_area);
// True while the right mouse button is physically held (the release check behind the surface's own events).
bool RightButtonHeld();
// True if native window |inner| is |outer| or inside it (Windows; false elsewhere).
bool WindowContains(CefWindowHandle outer, CefWindowHandle inner);

}  // namespace veyra::wheel::platform

namespace veyra::wheel::input {

// Windows: who owns a native window: the browser id of the page (a tab of a Veyra window) and that window's
// hold time; false for anything else (the sidebar, menus, other windows) or when the wheel is off there.
using Resolver = std::function<bool(CefWindowHandle hwnd, int* browser_id, int* hold_ms)>;
// Starts watching (idempotent; UI thread). Windows only (macOS needs no hook).
void Install(Resolver resolver);
void Uninstall();
// RunContextMenu: true (once) if this menu comes from a hold on |browser_id|; |x|, |y| = the press (screen DIPs).
bool TakeHold(int browser_id, double* x, double* y);
// After TakeHold: the wheel opened (true) or the normal menu is showing instead (false).
void HoldHandled(bool wheel_opened);

// macOS: called from RunContextMenu while the mouse button that raised it may still be down.
enum class HoldResult { kReleased, kMoved, kHeld };
HoldResult TrackHold(int hold_ms, double tolerance_dip, double* x, double* y);

#if VEYRA_TEST_HOOKS
// Tests: posted input instead of the OS state (no physical button checks; TrackHold does not look at the
// hardware button). Posts a right press / move / release at |x|, |y| (screen DIPs) to Veyra's own window under
// it (Windows: the page window, or the window holding the mouse capture; macOS: NSEvents to |window|).
void SetTestMode(bool on);
bool TestMode();
void PostTestMouse(CefWindowHandle window, const char* type, double x, double y);
#endif

}  // namespace veyra::wheel::input
