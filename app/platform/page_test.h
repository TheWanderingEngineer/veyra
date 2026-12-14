// Test-only OS helpers for --veyra-basics-test (app/core/basics_selftest.cc):
// look at this process's own top-level windows (context menus, JavaScript
// dialogs, stray Chromium windows) and drop data onto a window through the
// same OLE drop target a real drag from Explorer reaches. Nothing here sends
// input to the desktop: the drop calls the drop target object Chromium
// registered for its own window, in this process (PLT-008).
//
// Covers: DND-001, DND-002, UI-032 (test support)

#pragma once

#include <memory>
#include <string>
#include <vector>

#include "include/cef_browser.h"

namespace veyra::platform {

struct OwnWindowInfo {
  CefWindowHandle handle = nullptr;
  std::string class_name;
  std::string title;  // UTF-8.
  bool visible = false;
  CefRect bounds;     // Screen pixels.
  CefWindowHandle owner = nullptr;
};

// Visible and hidden top-level windows of this process (EnumWindows), in
// z-order (topmost first). Empty where not implemented.
std::vector<OwnWindowInfo> ListOwnTopLevelWindows();

// What a simulated drop carries.
struct DropPayload {
  std::vector<std::string> files;  // Absolute paths (UTF-8).
  std::string text;                // Plain text (CF_UNICODETEXT), optional.
  std::string url;                 // A URL (CFSTR_INETURLW + text), optional.
};

// A drag over one of this process's windows, driven like the OS drives a
// real drag from Explorer: Begin() finds the OLE drop target registered for
// |root| or the first of its descendants that has one (Chromium registers it
// on its widget window) and calls DragEnter; Over() calls DragOver (call it
// a few times with the message loop running in between: Chromium answers
// asynchronously, after the page saw dragover); Drop() or Leave() ends it.
class SimulatedDrag {
 public:
  // Null if there is no drop target or the data object cannot be built
  // (and on platforms without the helper).
  static std::unique_ptr<SimulatedDrag> Begin(CefWindowHandle root,
                                              const DropPayload& payload,
                                              const CefPoint& screen_px);
  virtual ~SimulatedDrag() = default;
  // True while the target accepts the drop (any drop effect but none).
  virtual bool Over() = 0;
  // True if the target performed the drop.
  virtual bool Drop() = 0;
  virtual void Leave() = 0;
};

// Screen position (pixels) of the client-area point |client_px| of |window|.
CefPoint ClientToScreenPx(CefWindowHandle window, const CefPoint& client_px);

// Posts WM_KEYDOWN/WM_KEYUP for |key| (a Windows virtual-key code) to
// |window| (one of this process's own windows, e.g. a menu or dialog).
void PostKeyToOwnWindow(CefWindowHandle window, int key);

// The rectangle (screen pixels) of the monitor |window| is on; empty where
// not implemented.
CefRect MonitorRectPx(CefWindowHandle window);

// Minimizes (|minimized|) or restores one of this process's own top-level
// windows through the OS directly, as the taskbar or another app does
// (Windows: ShowWindow SW_MINIMIZE / SW_RESTORE), not through Views. False
// where not implemented or not this process's window.
bool SetOwnWindowMinimized(CefWindowHandle window, bool minimized);

// This process's explicit AppUserModelID (empty if none was set).
std::string ProcessAppUserModelId();

// macOS (--veyra-mac-input-test, app/core/mac_input_selftest.cc): input as
// NSEvents posted to this application's own event queue for |window| (the
// top-level window's handle), so they take the real path through
// -[NSApplication sendEvent:] and the window's own routing (hit testing,
// first responder, key equivalents). Never global input: the user's cursor
// and other apps are untouched. macOS only (page_test_mac.mm).
//
// Makes |window| the key window of the active application (key events go
// to the key window only). True if it is key afterwards.
bool ActivateOwnWindowForTest(CefWindowHandle window);
// Shows a small window of this application and makes it the key window
// (|window| loses key status, as when the user goes to another window);
// false if the application is not active (no key window changes then).
// EndOtherKeyWindowForTest closes it and makes |window| key again.
bool BeginOtherKeyWindowForTest();
void EndOtherKeyWindowForTest(CefWindowHandle window);
// A left click (press and release) at |client_px| (client pixels of
// |window|, top-left origin).
void PostClickToOwnWindow(CefWindowHandle window, const CefPoint& client_px);
// Two clicks at |client_px| as a double-click (click counts 1 and 2).
void PostDoubleClickToOwnWindow(CefWindowHandle window, const CefPoint& client_px);
// Key presses for |text| (letters, digits, space, . / : - and '\n' for
// Return, '\x1b' for Esc), each with |modifiers| (EVENTFLAG_COMMAND_DOWN etc.).
void PostKeysToOwnWindow(CefWindowHandle window, const std::string& text, uint32_t modifiers);
// Where key events go now (active app, key window, the first responder's
// class and its ancestors), for the test log.
std::string DescribeKeyFocusForTest(CefWindowHandle window);
// A right click (press and release, as a real mouse sends it) at
// |client_px|; no activation, so the user's front app keeps the focus.
void PostRightClickToOwnWindow(CefWindowHandle window, const CefPoint& client_px);
// A mouse move (no button) to |client_px|, to the window under it (hover).
void PostMouseMoveToOwnWindow(CefWindowHandle window, const CefPoint& client_px);
// macOS Chrome-style tabs' own windows (tab_host.h TabsAreOwnWindows) of
// |window|, as JSON: the browser window's key/main state and key look, and
// per tab window whether it is shown, key, a child of |window|, exactly over
// the tab container, its shadow, corner radius, its child windows (a
// permission bubble) and whether it is in the Window menu.
std::string DescribeTabWindowsForTest(CefWindowHandle window, CefWindowHandle container);
// While on, every pop-up menu this application shows (NSMenu tracking: a
// page's context menu) is recorded and closed again after |close_after_ms|.
void WatchMenusForTest(bool on, int close_after_ms = 400);
// The item titles ("|"-separated, "-" for a separator) of the menus shown
// since the last call, one line per menu; cleared by the call.
std::string TakeShownMenusForTest();
// The next menu shown runs its item titled |title| (as a click on it would)
// instead of only closing; empty: none.
void PickMenuItemForTest(const std::string& title);
// The general pasteboard's change count (reading it never shows macOS's
// paste alert).
long PasteboardChangeCountForTest();
// The image on the general pasteboard: "png=<w>x<h> tiff=<0|1>
// rgb=<r>,<g>,<b>" (pixel size, a TIFF copy present, the color of the
// middle pixel), or "none". Call it only when this application wrote the
// pasteboard last (PasteboardChangeCountForTest moved): reading another
// app's data could make macOS ask the user.
std::string DescribePasteboardImageForTest();

}  // namespace veyra::platform
