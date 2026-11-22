#include "app/platform/tab_host.h"

// macOS tab hosting (child NSViews inside the Views window) is not
// implemented yet: Windows comes first (2026-11-21 decision). ADR-0002 lists
// the macOS verification still to do.

namespace veyra::platform {

// static
std::unique_ptr<TabContainer> TabContainer::Create(CefWindowHandle) {
  return nullptr;
}

void ConfigureTabWindow(CefWindowInfo&, const TabContainer&, bool) {}

void SetTabWindowVisible(CefWindowHandle, bool, const CefSize&, int) {}

bool IsTabWindowVisible(CefWindowHandle) { return false; }

CefSize TabWindowSize(CefWindowHandle) { return CefSize(); }

// Not implemented: moved tabs are reopened by URL (TAB-002 gap on macOS).
bool CanReparentTabWindows() { return false; }

bool ReparentTabWindow(CefWindowHandle, const TabContainer&) { return false; }

void DestroyTabWindow(CefWindowHandle) {}

void SetWindowAppUserModelId(CefWindowHandle, const std::string&) {}

bool KeyboardFocusIsWithin(CefWindowHandle) { return false; }
void FocusNativeWindow(CefWindowHandle) {}
bool PostTestInputToTabWindow(CefWindowHandle) { return false; }

}  // namespace veyra::platform
