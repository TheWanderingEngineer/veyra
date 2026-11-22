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

  // Moves/resizes the container to |screen_bounds_dip| (as returned by
  // CefView::GetBoundsInScreen()).
  virtual void SetBounds(const CefRect& screen_bounds_dip) = 0;

  // Current client size in pixels (the size tab browsers should have).
  virtual CefSize size() const = 0;

  // True if |browser_window| is inside this container (child or deeper).
  virtual bool Contains(CefWindowHandle browser_window) const = 0;
};

// Prepares |info| for a tab browser inside |container|.
void ConfigureTabWindow(CefWindowInfo& info,
                        const TabContainer& container,
                        bool visible);

// Shows (sized to the container) or hides a tab browser's window.
void SetTabWindowVisible(CefWindowHandle browser_window,
                         bool visible,
                         const CefSize& size);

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

}  // namespace veyra::platform
