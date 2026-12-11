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
// IsFrameless + WithStandardWindowButtons + GetTitlebarHeight); AppKit
// draws and handles the buttons, full screen and resizing. This layer (an
// NSEvent local monitor) moves the window from Veyra's drag areas (the
// same FrameHitTest answers: title strip, the sidebar's drag regions) with
// -[NSWindow performWindowDragWithEvent:], runs the user's double-click
// action there (zoom / minimize / nothing), watches presses for sidebar
// menus and gives the window the theme's light or dark appearance.
// "Screen pixels" on macOS are screen points (top-left origin of the
// primary display) times the window's backing scale factor.
//
// Platform-specific (PLT-008): win/window_frame_win.cc, mac/window_frame_mac.mm.

#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "app/core/window_layout.h"
#include "include/cef_browser.h"
#include "veyra_build_config.h"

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
  // The middle (1) or right (2) mouse button went up over the window's own
  // client area (client-relative pixels): Views buttons only report left
  // clicks, so the bookmarks bar (TB-004) takes these here. Return true to
  // consume the message.
  virtual bool OnClientMouseUp(int button, const CefPoint& client_px) { return false; }
  // While WatchOutsidePresses(true) (a sidebar menu or popover is open): a
  // mouse button (or touch/pen contact) went down somewhere in this process
  // outside the sidebar: in the page, on the title strip or the window
  // frame, on the bookmarks bar, in another Veyra window. The press itself
  // is delivered as usual. Presses in popups this window owns (a <select>
  // list, an extension popup) do not count. Called from inside the message
  // loop: post anything heavier than setting state.
  virtual void OnOutsidePress() {}
  // Whether a client-area press at |client_px| (client-relative pixels of
  // the top-level window) that went to |target| (the window or one of its
  // child windows) is inside the sidebar view.
  virtual bool IsSidebarPress(CefWindowHandle target, const CefPoint& client_px) {
    return false;
  }
};

class WindowFrame {
 public:
  // Takes over the title area of |window| (null if it cannot, e.g. no
  // native window yet). |delegate| must outlive the returned object.
  static std::unique_ptr<WindowFrame> Install(CefWindowHandle window,
                                              WindowFrameDelegate* delegate);
  virtual ~WindowFrame() = default;

  // OSW-001: dark or light system-drawn parts (border, system menu, Snap
  // Layouts flyout; macOS: the window's appearance, i.e. inactive traffic
  // lights and sheets) to match Veyra's theme.
  virtual void SetDarkMode(bool dark) = 0;

#if VEYRA_TEST_HOOKS
  // Tests (--veyra-window-test): the hit-test code (Win32 HT*) the OS would
  // get for a point in screen pixels, routed like a real mouse message
  // (deepest child window first, HTTRANSPARENT goes to the parent); and a
  // synthetic non-client click at a point (screen pixels) sent to this
  // window only (never global input): press/release on a caption button, or
  // the double-click sequence anywhere (caption: maximize/restore).
  virtual int HitTestForTest(const CefPoint& screen_px) = 0;
  virtual void ClickForTest(const CefPoint& screen_px, bool double_click) = 0;
  // A synthetic middle (1) or right (2) button release at a client point
  // (pixels), sent to this window only (--veyra-bookmarksbar-test).
  virtual void ClientMouseUpForTest(const CefPoint& client_px, int button) {}
  // Where the OS window buttons are (macOS: "close=x,y,w,h ..." in window
  // DIP, top-left origin), for test logs; empty where Veyra draws them.
  virtual std::string DescribeButtonsForTest() { return {}; }
  // The center of an OS-drawn window button (kClose, kMinimize, kMaximize:
  // the traffic lights) in screen pixels; (-1, -1) where Veyra draws them.
  virtual CefPoint OsButtonCenterForTest(window::FrameHit which) { return CefPoint(-1, -1); }
#endif  // VEYRA_TEST_HOOKS
  // Reports presses outside the sidebar to the delegate (OnOutsidePress)
  // while on. Windows: a thread-local message hook (WH_GETMESSAGE); macOS:
  // an NSEvent local monitor for mouse-down events. Either is present only
  // while at least one window watches.
  virtual void WatchOutsidePresses(bool on) {}
#if VEYRA_TEST_HOOKS
  // Tests: a synthetic left press and release at |screen_px| posted to
  // |target| (a window of this process; never global input), so it takes
  // the real message path, hook included. Test builds only (audit F7).
  virtual void PostPressForTest(CefWindowHandle target, const CefPoint& screen_px) {}
#endif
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
// What a double-click on a drag area does: macOS follows System Settings >
// Desktop & Dock; Windows always maximizes / restores.
window::TitleDoubleClick SystemTitleDoubleClick();
// Modifier keys held while the current input event is handled, as CEF
// EVENTFLAG_* bits (Ctrl, Shift, Alt, Command): a bookmarks bar click with
// Ctrl opens a background tab (TB-004).
uint32_t CurrentEventModifiers();
// AGT: a window shown while this is on does not take the focus (Windows: WS_EX_NOACTIVATE, so Chromium shows
// it with SW_SHOWNOACTIVATE); turned off again right after showing, so clicks activate it as usual. macOS: no-op
// (the caller re-activates the previous window).
void SetShowWithoutActivating(CefWindowHandle window, bool on);
// PLT-007: how the process is DPI aware ("per-monitor-v2", ...), for tests.
std::string DescribeDpiAwareness(CefWindowHandle window);

}  // namespace veyra::platform
