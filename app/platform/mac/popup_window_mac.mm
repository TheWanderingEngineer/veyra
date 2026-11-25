// macOS side of app/platform/popup_window.h. The window styling (rounded
// corners, border, shadow, fade-in) is not implemented yet: the popup keeps
// the plain frameless window. The input/state queries are.

#include "app/platform/popup_window.h"

#import <AppKit/AppKit.h>

namespace veyra::platform {

std::string StylePopupWindow(CefWindowHandle, uint32_t, bool) { return "none"; }
bool SetPopupWindowOpacity(CefWindowHandle, double) { return false; }
void ClearPopupWindowOpacity(CefWindowHandle) {}
double PopupWindowOpacity(CefWindowHandle) { return 1; }

bool SystemPrefersReducedMotion() {
  return [NSWorkspace sharedWorkspace].accessibilityDisplayShouldReduceMotion;
}

// Not implemented: screen pixels in the window code's space need the
// display's scale and a flipped y; callers treat false as "unknown".
bool CursorScreenPointPx(CefPoint*) { return false; }

bool PrimaryMouseButtonDown() { return ([NSEvent pressedMouseButtons] & 1) != 0; }

bool IsActiveWindow(CefWindowHandle window) {
  NSView* view = (__bridge NSView*)window;
  return view && view.window && view.window.isKeyWindow;
}

bool CaptureScreenRectToBmp(const CefRect&, const std::string&) { return false; }

}  // namespace veyra::platform
