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
#include <string>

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

// macOS trackpad (core/finger_hold.h): two fingers resting on the trackpad, no press, for the hold time open the
// wheel at the pointer; sliding them picks a wedge; lifting them runs it. A local monitor of Veyra's own scroll /
// gesture / button / key events (it returns every event at once; only the scroll of an open ring and the momentum
// after it are swallowed). Windows: no-ops.
struct FingerHooks {
  // Two fingers came down with the pointer at (x, y) (screen DIPs) over native view |view| (the deepest view under
  // the pointer) of the key window: the hold time in ms, or 0 to leave this contact alone.
  std::function<int(CefWindowHandle view, double x, double y)> arm;
  // A little before the hold time ends (the fingers are still resting): wake the overlay page.
  std::function<void()> warm;
  // The hold time passed: open the wheel at (x, y), then answer with FingersOpened(gesture, ...).
  std::function<void(int gesture, double x, double y)> open;
  // While the ring is open: the virtual pointer's offset from its centre (DIPs, y down).
  std::function<void(double dx, double dy)> moved;
  // The fingers lifted with the ring open (run the selection; click mode keeps the ring).
  std::function<void()> lifted;
  // A press, a key, a third finger while the ring is open: close it, run nothing.
  std::function<void()> dismissed;
};
void InstallFingers(FingerHooks hooks);
// True while gesture |gesture| waits for its ring (false: the fingers moved or lifted meanwhile).
bool FingersPending(int gesture);
// The window's answer to FingerHooks::open.
void FingersOpened(int gesture, bool opened);
// A ring opened by the fingers was closed by other means (Esc, a click, focus lost): the rest of the contact is
// swallowed (no page scroll from those fingers).
void FingersClosed();

#if VEYRA_TEST_HOOKS
// Tests: posted input instead of the OS state (no physical button checks; TrackHold does not look at the
// hardware button). Posts a right press / move / release at |x|, |y| (screen DIPs) to Veyra's own window under
// it (Windows: the page window, or the window holding the mouse capture; macOS: NSEvents to |window|).
void SetTestMode(bool on);
bool TestMode();
void PostTestMouse(CefWindowHandle window, const char* type, double x, double y);
// macOS: posts a trackpad scroll event to Veyra's own queue (an NSEvent made from a CGEvent, never posted to the
// system) at (x, y) to |window|: "down" (two fingers touch: phase may-begin), "move" (the fingers moved by dx, dy
// points: began / changed), "up" (ended / cancelled), "flick" (momentum began / changed by dx, dy), "flickEnd",
// "wheel" (a mouse wheel: no phases). False on Windows.
bool PostTestFingers(CefWindowHandle window, const char* type, double x, double y, double dx, double dy);
// The recognizer's state ("idle", "arming", "held", "open", "draining", "ignored"; "" on Windows).
std::string FingerStateForTests();
// How many events the trackpad monitor saw and the slowest one's handling time (µs).
void FingerStatsForTests(int* events, int* max_us);
#endif

}  // namespace veyra::wheel::input
