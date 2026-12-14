// macOS side of app/platform/popup_window.h. Extension popups get the look of
// a macOS popover panel: the frameless window turns non-opaque with a clear
// background, its content view's layer gets continuous rounded corners
// (10 pt) and a one-pixel border in the theme color, and AppKit draws the
// window shadow from that rounded shape (re-read once the page has its size,
// ClearPopupWindowOpacity). The open animation fades the whole window
// (alphaValue).
//
// Screen "pixels" here are Chromium's screen coordinates on macOS: points
// with the origin at the primary display's top-left corner
// (CefDisplay::ConvertScreenPointFromPixels passes them through unchanged).

#include "app/platform/popup_window.h"

#include "app/platform/tab_host.h"

#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>

#include <algorithm>
#include <cmath>

namespace veyra::platform {
namespace {

constexpr CGFloat kCornerRadius = 10;

NSWindow* WindowOf(CefWindowHandle handle) {
  NSView* view = (__bridge NSView*)handle;
  return view.window;
}

}  // namespace

std::string StylePopupWindow(CefWindowHandle handle, uint32_t border_argb, bool dark) {
  NSWindow* w = WindowOf(handle);
  NSView* content = w.contentView;
  if (!w || !content) return "none";
  w.opaque = NO;
  w.backgroundColor = [NSColor clearColor];
  w.hasShadow = YES;
  // Shadows and window chrome in the theme's appearance.
  w.appearance = [NSAppearance appearanceNamed:dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
  content.wantsLayer = YES;
  CALayer* layer = content.layer;
  layer.cornerRadius = kCornerRadius;
  layer.cornerCurve = kCACornerCurveContinuous;
  layer.masksToBounds = YES;
  const CGFloat scale = w.backingScaleFactor > 0 ? w.backingScaleFactor : 1;
  layer.borderWidth = 1 / scale;  // One device pixel, like the Windows border.
  NSColor* border = [NSColor colorWithSRGBRed:((border_argb >> 16) & 0xFF) / 255.0
                                        green:((border_argb >> 8) & 0xFF) / 255.0
                                         blue:(border_argb & 0xFF) / 255.0
                                        alpha:1];
  layer.borderColor = border.CGColor;
  [w invalidateShadow];
  return "round+border+shadow";
}

bool SetPopupWindowOpacity(CefWindowHandle handle, double opacity) {
  NSWindow* w = WindowOf(handle);
  if (!w) return false;
  w.alphaValue = std::clamp(opacity, 0.0, 1.0);
  return true;
}

void ClearPopupWindowOpacity(CefWindowHandle handle) {
  NSWindow* w = WindowOf(handle);
  if (!w) return;
  w.alphaValue = 1;
  [w invalidateShadow];  // The page has its final size and shape now.
}

double PopupWindowOpacity(CefWindowHandle handle) {
  NSWindow* w = WindowOf(handle);
  return w ? w.alphaValue : 1;
}

bool SystemPrefersReducedMotion() {
  return [NSWorkspace sharedWorkspace].accessibilityDisplayShouldReduceMotion;
}

bool CursorScreenPointPx(CefPoint* out) {
  if (!out) return false;
  NSArray<NSScreen*>* screens = [NSScreen screens];
  if (screens.count == 0) return false;
  // Cocoa: y up from the primary display's bottom edge.
  const NSPoint p = [NSEvent mouseLocation];
  *out = CefPoint(static_cast<int>(std::floor(p.x)),
                  static_cast<int>(std::floor(NSMaxY(screens[0].frame) - p.y)));
  return true;
}

bool PrimaryMouseButtonDown() { return ([NSEvent pressedMouseButtons] & 1) != 0; }

void SetPreciseTimers(bool) {}  // macOS timers are precise already.

bool IsActiveWindow(CefWindowHandle window) {
  NSView* view = (__bridge NSView*)window;
  // A tab's own window being key counts for its browser window (tab_host.h).
  return view && view.window && (view.window.isKeyWindow || TabWindowHasKeys(window));
}

bool CaptureScreenRectToBmp(const CefRect&, const std::string&) { return false; }

bool SampleWindowTopRightPixel(CefWindowHandle, int, uint32_t*) { return false; }

}  // namespace veyra::platform
