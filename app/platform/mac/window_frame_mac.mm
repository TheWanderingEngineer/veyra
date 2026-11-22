// macOS title area (WIN-002, OSW-001): not built yet (Windows first,
// 2026-11-21 decision); this keeps the code path in place.
//
// Plan (docs/adr/0012-custom-window-frame.md): the CEF Views window is created
// frameless with the standard window buttons (CefWindowDelegate::IsFrameless
// + WithStandardWindowButtons), GetTitlebarHeight centers the traffic lights
// in Veyra's top row, and the sidebar keeps SystemButtonsInset() free at its
// top-left. Dragging uses the same -webkit-app-region regions the sidebar
// already declares (CEF forwards them to frameless windows itself). Light/dark
// window chrome follows NSApp's effective appearance, which Chromium sets from
// the request context's color scheme, so SetDarkMode has nothing to do.

#include "app/platform/window_frame.h"

#import <AppKit/AppKit.h>

namespace veyra::platform {

// static
std::unique_ptr<WindowFrame> WindowFrame::Install(CefWindowHandle,
                                                  WindowFrameDelegate*) {
  return nullptr;  // AppKit draws the traffic lights; nothing to subclass.
}

bool UseFramelessCefWindow() { return true; }

bool DrawsOwnCaptionButtons() { return false; }

// Three traffic lights (12 pt each, 8 pt apart) plus margins.
int SystemButtonsInset() { return 72; }

bool SystemPrefersDark() { return false; }  // Chromium follows NSApp itself.

uint32_t CurrentEventModifiers() {
  const NSEventModifierFlags m = [NSEvent modifierFlags];
  uint32_t flags = 0;
  if (m & NSEventModifierFlagControl) flags |= EVENTFLAG_CONTROL_DOWN;
  if (m & NSEventModifierFlagShift) flags |= EVENTFLAG_SHIFT_DOWN;
  if (m & NSEventModifierFlagOption) flags |= EVENTFLAG_ALT_DOWN;
  if (m & NSEventModifierFlagCommand) flags |= EVENTFLAG_COMMAND_DOWN;
  return flags;
}  // Chromium follows NSApp itself.

std::string DescribeDpiAwareness(CefWindowHandle) { return "retina"; }

}  // namespace veyra::platform
