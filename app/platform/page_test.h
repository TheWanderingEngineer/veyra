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

}  // namespace veyra::platform
