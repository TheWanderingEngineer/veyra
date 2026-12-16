// Split view (WS-001) native pieces: placing a tab's window in a part of the
// tab container, and the backdrop behind the two panes (the page area's
// background, the focused pane's ring, the divider the user drags and the
// drop zone of a tab dragged from the tab list). Platform-specific:
// app/platform/win/split_host_win.cc, app/platform/mac/split_host_mac.mm.
// The geometry comes from app/core/window_layout.h (LayoutSplit).

#pragma once

#include <cstdint>
#include <functional>
#include <memory>

#include "app/platform/tab_host.h"
#include "include/cef_browser.h"

namespace veyra::platform {

// Shows a tab browser's window at |rect_px|: pixels relative to its
// container; it may start left of the container (x < 0) while the collapsed
// panel peeks over the page (the page keeps its size, its left part is
// covered, like SetTabWindowVisible's |x_offset|). macOS own tab windows
// (TabsAreOwnWindows) are placed over that part of the container (clipped
// to it). SetTabWindowVisible puts a window back over the whole container.
void SetTabWindowRect(CefWindowHandle browser_window, const CefRect& rect_px);

// Its place in the container (pixels, tests/diagnostics).
CefRect TabWindowRect(CefWindowHandle browser_window);

// Puts a browser window of the container above its siblings (the link
// preview over the tabs). No-op for own tab windows (always above).
void RaiseTabWindow(CefWindowHandle browser_window);

// Rounds the bottom corners of a browser window of the container by
// |radius_px| (0: square again); the link preview's page in its card. Call
// again after the window changed size (Windows: a window region).
void SetTabWindowBottomRadius(CefWindowHandle browser_window, int radius_px);

class SplitBackdrop {
 public:
  struct Look {
    // Container pixels. |first| / |second|: the panes' pages (an empty one
    // is not drawn); |divider|: between them.
    CefRect first;
    CefRect second;
    CefRect divider;
    bool vertical = false;
    int focused = -1;  // 0 the first pane, 1 the second, -1 none.
    int ring_px = 2;
    // The drop zone of a tab dragged from the tab list over the page area
    // (empty: none): drawn as a calm tinted card where the tab will go.
    CefRect drop;
    uint32_t background = 0xFF111016;  // ARGB: the window's background.
    uint32_t accent = 0xFF4B3FD1;      // The focused pane's ring, the drop zone.
    uint32_t grip = 0x66808080;        // The divider's handle.
    float scale = 1.0f;
  };
  struct Callbacks {
    // The divider was dragged: the pointer at |pos_px| (x, or y when
    // vertical; container pixels); |done| on release.
    std::function<void(int pos_px, bool done)> drag;
    // Double-click on the divider: back to halves.
    std::function<void()> reset;
    // A click on a pane's ring (not on its page): that pane takes the focus.
    std::function<void(int pane)> focus;
    // macOS: a mouse press on the page of the pane that is not focused (Alloy-style pages report no focus
    // change for a click; Chrome-style ones are child windows). Windows: unused (the page's focus does it).
    std::function<void(int pane)> pressed;
  };

  // Null where the container is not live.
  static std::unique_ptr<SplitBackdrop> Create(const TabContainer& container, Callbacks callbacks);

  virtual ~SplitBackdrop() = default;

  // Fills the container below the tab windows with |look|.
  virtual void Show(const Look& look) = 0;
  virtual void Hide() = 0;
  virtual bool IsVisible() const = 0;
  // Tests: the pointer is dragging the divider.
  virtual bool IsDragging() const = 0;
};

}  // namespace veyra::platform
