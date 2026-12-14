// Native hosting of tab browsers (ADR-0002): every tab is a Chrome-style CEF
// browser created as a native child window inside a container that follows
// the tab area of the Views window. Platform-specific (PLT-008).

#pragma once

#include <memory>
#include <string>

#include "include/cef_browser.h"
#include "include/views/cef_window.h"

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

// Veyra's own UI over the page area: a small native view above the tab
// container that hosts one Alloy-style browser (the find bar of Alloy-style
// tabs, app/core/find_bar.h). Its browser is created like a tab's (as a
// child of handle(), see ConfigureBrowser), so it gets the same input
// treatment as a tab's page: real clicks reach it, the keys go to it when it
// is focused (CefBrowserHost::SetFocus), and it keeps them when the window
// loses and regains key status. The window stays the key window throughout
// (no second window takes activation, so the traffic lights, the sidebar's
// menus and Views' focus are untouched).
//
// Why not a CEF Views overlay (CefWindow::AddOverlayView) or a separate
// popup window like the command palette: both are separate NSWindows on
// macOS, so typing into them makes the browser window resign key status
// (sidebar menus close, the page's key restore logic runs) and posted test
// input has to target another window; the tabs' own container already has
// the input routing these pages need.
class PageOverlay {
 public:
  // Null where not supported (Windows: Chrome-style tabs use Chromium's own
  // find bar). |tabs| is the window's tab container: the overlay sits above it.
  static std::unique_ptr<PageOverlay> Create(const TabContainer& tabs);

  virtual ~PageOverlay() = default;

  // Prepares |info| for the overlay's browser: a child of the overlay, sized
  // to its current bounds.
  virtual void ConfigureBrowser(CefWindowInfo& info) = 0;

  // Moves/resizes the overlay (and the browser in it) to |client_px|:
  // pixels relative to the top-level window's client area, like
  // TabContainer::SetBounds.
  virtual void SetBounds(const CefRect& client_px) = 0;

  // Hidden overlays take no clicks (the page under them gets them).
  virtual void SetVisible(bool visible) = 0;
  virtual bool IsVisible() const = 0;

  // Colors of the rounded frame (ARGB, alpha ignored): its 1 px border and
  // the background shown before the page paints; |dark| makes the shadow
  // stronger (a light one vanishes on dark pages).
  virtual void SetStyle(uint32_t border_argb, uint32_t background_argb, bool dark) = 0;

  // True if the keys go to the overlay's browser right now.
  virtual bool HasKeyboardFocus() const = 0;

  virtual CefWindowHandle handle() const = 0;
};

// Whether tab browsers inside the container can be Chrome style (ADR-0002).
// Windows: yes (native child windows). macOS: only as their own windows
// (TabsAreOwnWindows, opt-in with --veyra-chrome-tabs), since CEF always
// creates Alloy-style browsers for a native parent view (cef_types_mac.h).
bool TabWindowsCanBeChromeStyle();

// macOS (ADR-0002, "macOS" section): a Chrome-style tab browser cannot be a
// child of an NSView, so it gets its own frameless Chrome-style CefWindow
// holding one BrowserView (app/core/tab_browser.h), a Views child widget of
// the browser window (an NSWindow child window) that the platform keeps
// exactly over the container. This is what CEF itself does for SetAsChild on
// Windows (one Views widget per child browser), done by Veyra on macOS.
// macOS: true with --veyra-chrome-tabs (release builds too; without it tabs
// stay Alloy style, as up to 0.3.8). Windows: false (CreateBrowser + ConfigureTabWindow).
bool TabsAreOwnWindows();

// Registers |tab_window| (made for one Chrome-style tab browser) with the live
// container whose handle() is |container| before its BrowserView is added, so
// Contains() and the functions below know the browser's window handle (the
// tab window's content view), and gives it the look of the page area (no
// shadow, the window's rounded corners where it reaches them, not in the
// Window menu). macOS only; no-op elsewhere.
void AdoptTabWindow(CefWindowHandle container, CefRefPtr<CefWindow> tab_window);
// Forgets a tab window again (its OnWindowDestroyed). No-op elsewhere.
void ForgetTabWindow(CefRefPtr<CefWindow> tab_window);

// The container's bounds in CEF screen coordinates (DIP, top-left origin of
// the primary display): the initial bounds of a tab's own window. Empty where
// not needed (Windows) or when |container| is not live.
CefRect TabContainerScreenRect(CefWindowHandle container);

// True if one of the own tab windows of the browser window |window| (its
// GetWindowHandle()) has the keys: the browser window counts as active then
// (its look and its features), though AppKit made the tab window key.
// False where tabs are not own windows.
bool TabWindowHasKeys(CefWindowHandle window);

// Gives the keys to the own window of the tab browser |browser_window| (a
// shown one) after CefBrowserHost::SetFocus moved Views' focus into it: the
// keys go to the key window only. Only while its browser window (or one of
// its tab windows) is key in the active app: never brings Veyra to the front.
// No-op where tabs are not own windows.
void FocusTabWindow(CefWindowHandle browser_window);

// How many own tab windows the browser window |window| has (shown or not;
// 0 where tabs are not own windows).
int OwnTabWindowCount(CefWindowHandle window);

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

// True if the tab browser's window is shown and no other shown window of
// its container lies above it: the tab the user sees (tests: a tab opened in
// the background never is, not even for a moment).
bool IsTabWindowOnTop(CefWindowHandle browser_window);

// Size of a tab browser's window in pixels (tests/diagnostics).
CefSize TabWindowSize(CefWindowHandle browser_window);
// Its left edge in pixels relative to its container (<= 0 while the panel
// covers the page, SetTabWindowVisible's |x_offset|; tests/diagnostics).
int TabWindowX(CefWindowHandle browser_window);

// TAB-002: moves a live tab browser's window (hidden) into another window's
// container, keeping the page as it is. CanReparentTabWindows() tells whether
// the platform supports it; ReparentTabWindow() returns false on failure.
bool CanReparentTabWindows();
bool ReparentTabWindow(CefWindowHandle browser_window,
                       const TabContainer& container);

// Destroys a tab browser's window; CEF then closes the browser
// (OnBeforeClose). Used for closing a single tab.
void DestroyTabWindow(CefWindowHandle browser_window);

// Chromium's dropdown popups of a page (autofill::PopupViewViews: <datalist>,
// form suggestions, password / passkey lists) must be gone before the tab's
// browser closes: CEF then closes the tab's widget itself, and a popup that
// is still fading out would touch the freed widget (2026-11-26 crash; see
// app/platform/win/tab_close_guard_win.h). Windows only (macOS tabs are
// Alloy style, without these popups): false / no-op elsewhere.
//
// True if such a popup is open or still closing in |window|'s top-level
// window (|window|: the top-level window or a tab browser's window).
bool PagePopupsOpen(CefWindowHandle window);
// Makes such a popup of the tab start closing: moves the keyboard focus out
// of the tab browser's window and hides it (Chromium hides the popup when
// the page is hidden or loses the focus). For a tab that is about to close.
void HideTabWindowForClose(CefWindowHandle browser_window);
// How often and how long a close waits for those popups (fade-out ~150 ms,
// then one posted task). After the limit it goes ahead anyway.
inline constexpr int kPagePopupPollMs = 25;
inline constexpr int kPagePopupWaitLimitMs = 1500;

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
