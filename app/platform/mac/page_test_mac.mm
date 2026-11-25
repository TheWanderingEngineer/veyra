#include "app/platform/page_test.h"

// Test helpers for --veyra-basics-test are Windows-only for now (tab
// hosting on macOS is not implemented yet, ADR-0002); the test skips the
// checks that need them.

namespace veyra::platform {

std::vector<OwnWindowInfo> ListOwnTopLevelWindows() { return {}; }

// static
std::unique_ptr<SimulatedDrag> SimulatedDrag::Begin(CefWindowHandle, const DropPayload&,
                                                    const CefPoint&) {
  return nullptr;
}

CefPoint ClientToScreenPx(CefWindowHandle, const CefPoint& client_px) { return client_px; }

void PostKeyToOwnWindow(CefWindowHandle, int) {}

CefRect MonitorRectPx(CefWindowHandle) { return CefRect(); }

bool SetOwnWindowMinimized(CefWindowHandle, bool) { return false; }

std::string ProcessAppUserModelId() { return {}; }

}  // namespace veyra::platform
