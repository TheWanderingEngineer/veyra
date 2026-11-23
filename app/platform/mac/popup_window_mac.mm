// macOS side of app/platform/popup_window.h: not implemented yet (the
// popup keeps the plain frameless window there).

#include "app/platform/popup_window.h"

namespace veyra::platform {

std::string StylePopupWindow(CefWindowHandle, uint32_t, bool) { return "none"; }
bool SetPopupWindowOpacity(CefWindowHandle, double) { return false; }
void ClearPopupWindowOpacity(CefWindowHandle) {}
double PopupWindowOpacity(CefWindowHandle) { return 1; }
bool SystemPrefersReducedMotion() { return false; }
bool CursorScreenPointPx(CefPoint*) { return false; }
bool PrimaryMouseButtonDown() { return false; }
bool IsActiveWindow(CefWindowHandle) { return false; }
bool CaptureScreenRectToBmp(const CefRect&, const std::string&) { return false; }

}  // namespace veyra::platform
