// Native hosting of tab browsers (ADR-0002): every tab is a Chrome-style CEF
// browser created as a native child window inside a container that follows
// the tab area of the Views window. Platform-specific (PLT-008).

#pragma once

#include <memory>
#include <string>

#include "include/cef_browser.h"

namespace veyra::platform {

class TabContainer {
 public:
  // Creates the container as a child of the top-level Views window.
  // Returns nullptr if the platform does not support it yet.
  static std::unique_ptr<TabContainer> Create(CefWindowHandle top_level);

  virtual ~TabContainer() = default;

  virtual CefWindowHandle handle() const = 0;

  // Moves/resizes the container to |client_px|: pixels relative to the
  // top-level window's client area (PLT-007: the window code scales the tab
  // area by its own window's device scale factor).
  virtual void SetBounds(const CefRect& client_px) = 0;

  // Current client size in pixels (the size tab browsers should have).
  virtual CefSize size() const = 0;

  // True if |browser_window| is inside this container (child or deeper).
  virtual bool Contains(CefWindowHandle browser_window) const = 0;
};

// Whether tab browsers inside the container can be Chrome style (ADR-0002).
// Windows: yes. macOS: no, CEF always creates Alloy-style browsers for a
// native parent view (cef_types_mac.h), so tabs are Alloy style there.
bool TabWindowsCanBeChromeStyle();

// Prepares |info| for a tab browser inside |container|.
void ConfigureTabWindow(CefWindowInfo& info,
                        const TabContainer& container,
                        bool visible);

// Shows (at |size|, usually the container's) or hides a tab browser's
// window. |x_offset| (pixels, <= 0) shifts it left inside the container
// while the collapsed tab panel peeks over the page (VT-002): the page keeps
// its size and its left part is covered instead of reflowing.
void SetTabWindowVisible(CefWindowHandle browser_window,
                         bool visible,
                         const CefSize& size,
                         int x_offset = 0);

// True if the tab browser's window is currently shown (tests/diagnostics).
bool IsTabWindowVisible(CefWindowHandle browser_window);

// Size of a tab browser's window in pixels (tests/diagnostics).
CefSize TabWindowSize(CefWindowHandle browser_window);

// TAB-002: moves a live tab browser's window (hidden) into another window's
// container, keeping the page as it is. CanReparentTabWindows() tells whether
// the platform supports it; ReparentTabWindow() returns false on failure.
bool CanReparentTabWindows();
bool ReparentTabWindow(CefWindowHandle browser_window,
                       const TabContainer& container);

// Destroys a tab browser's window; CEF then closes the browser
// (OnBeforeClose). Used for closing a single tab.
void DestroyTabWindow(CefWindowHandle browser_window);

// PRF-004: gives a top-level window its own taskbar identity (Windows
// AppUserModelID; windows with the same id are grouped together). No-op
// elsewhere and for an empty |id|.
void SetWindowAppUserModelId(CefWindowHandle window, const std::string& id);

// Tests: true if the window with keyboard focus (on the thread that owns
// |window|) is |window| or one of its descendants. False on platforms
// without the check.
bool KeyboardFocusIsWithin(CefWindowHandle window);

// Gives the OS keyboard focus to |window| itself (the browser window that
// hosts the sidebar). Needed after a tab's native child window had the keys:
// a click on the sidebar only moves focus inside the window's views, so
// without this the keys keep going to the tab's child window.
void FocusNativeWindow(CefWindowHandle window);

// Tests (--veyra-reliability-test, SES-006): posts a click and a key press
// to the page's input window inside the tab browser's window (this
// process's own window; never system-wide input). False if not supported.
bool PostTestInputToTabWindow(CefWindowHandle browser_window);

}  // namespace veyra::platform
