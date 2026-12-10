// Quick Wheel (UI-060), macOS: the overlay's panel and the hold detection (wheel_platform.h).
//
// The menu of a page comes on the right press (macOS convention): RunContextMenu waits up to the hold time in an
// event tracking loop (TrackHold, as a menu's own tracking does) for the release or a move; held still, the wheel
// opens instead. While the wheel is open a local event monitor (Veyra's own events only) follows the pointer and
// takes the release / clicks / Esc. Nothing here changes VeyraApplication's sendEvent:.

#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>

#include <algorithm>
#include <cmath>
#include <string>

#include "app/features/wheel/wheel_platform.h"
#include "include/base/cef_logging.h"

namespace veyra::wheel {
namespace {

// CEF's screen coordinates on macOS: points, origin at the primary display's top-left corner, y down.
CGFloat PrimaryHeight() {
  NSArray<NSScreen*>* screens = [NSScreen screens];
  return screens.count ? NSMaxY(screens[0].frame) : 0;
}
NSPoint CefToCocoa(double x, double y) { return NSMakePoint(x, PrimaryHeight() - y); }
void CocoaToCef(NSPoint p, double* x, double* y) {
  *x = p.x;
  *y = PrimaryHeight() - p.y;
}

// Where an event happened, in screen points (Cocoa).
NSPoint ScreenPointOf(NSEvent* e) {
  if (e.window) return [e.window convertPointToScreen:e.locationInWindow];
  return e.locationInWindow;  // Already screen coordinates.
}

bool g_test_mode = false;
bool g_test_right_down = false;  // Test mode: the posted right button's state.
bool g_test_left_down = false;   // Test mode: the posted left button's state.

// The last right press (any of Veyra's windows): where and when.
id __strong g_press_monitor = nil;
NSPoint g_press_point = NSZeroPoint;
NSTimeInterval g_press_time = 0;
double g_press_travel = 0;  // Points the pointer went from g_press_point while pressed (the monitor's view).

}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// Surface

namespace platform {
namespace {

class SurfaceMac : public Surface {
 public:
  explicit SurfaceMac(SurfaceEvents events) : events_(std::move(events)) {
    panel_ = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, 10, 10)
                                        styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                                          backing:NSBackingStoreBuffered
                                            defer:YES];
    panel_.opaque = NO;
    panel_.backgroundColor = [NSColor clearColor];
    panel_.hasShadow = NO;  // The ring draws its own.
    panel_.ignoresMouseEvents = YES;
    panel_.releasedWhenClosed = NO;
    panel_.becomesKeyOnlyIfNeeded = YES;
    panel_.hidesOnDeactivate = NO;
    panel_.animationBehavior = NSWindowAnimationBehaviorNone;
    panel_.collectionBehavior = NSWindowCollectionBehaviorFullScreenAuxiliary | NSWindowCollectionBehaviorTransient |
                                NSWindowCollectionBehaviorIgnoresCycle;
    NSView* view = panel_.contentView;
    view.wantsLayer = YES;
    layer_ = view.layer;
    layer_.contentsGravity = kCAGravityResize;
  }

  ~SurfaceMac() override {
    StopMonitor();
    Hide();
    panel_ = nil;
  }

  void Place(CefWindowHandle owner, const CefRect& b, float scale) override {
    NSWindow* parent = owner ? ((__bridge NSView*)owner).window : nil;
    if (parent != parent_) {
      if (parent_ && visible_) [parent_ removeChildWindow:panel_];
      parent_ = parent;
    }
    const NSPoint origin = CefToCocoa(b.x, b.y + b.height);
    [panel_ setFrame:NSMakeRect(origin.x, origin.y, b.width, b.height) display:NO];
    scale_ = scale > 0 ? scale : 1;
    layer_.contentsScale = scale_;
  }

  void Paint(const void* bgra, int width, int height) override {
    if (width <= 0 || height <= 0) return;
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CFDataRef data = CFDataCreate(nullptr, static_cast<const UInt8*>(bgra), static_cast<CFIndex>(width) * height * 4);
    CGDataProviderRef provider = CGDataProviderCreateWithCFData(data);
    CGImageRef image = CGImageCreate(width, height, 8, 32, static_cast<size_t>(width) * 4, space,
                                     static_cast<CGBitmapInfo>(static_cast<uint32_t>(kCGImageAlphaPremultipliedFirst) |
                                                               static_cast<uint32_t>(kCGBitmapByteOrder32Little)),
                                     provider,
                                     nullptr, false, kCGRenderingIntentDefault);
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    layer_.contents = (__bridge id)image;
    [CATransaction commit];
    CGImageRelease(image);
    CGDataProviderRelease(provider);
    CFRelease(data);
    CGColorSpaceRelease(space);
  }

  void Show() override {
    if (visible_) return;
    visible_ = true;
    if (parent_) {
      [parent_ addChildWindow:panel_ ordered:NSWindowAbove];
    } else {
      [panel_ orderFront:nil];
    }
  }

  void Hide() override {
    if (!visible_) return;
    visible_ = false;
    if (parent_) [parent_ removeChildWindow:panel_];
    [panel_ orderOut:nil];
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    layer_.contents = nil;
    [CATransaction commit];
  }

  bool visible() const override { return visible_; }

  void TrackRightButton(bool on) override {
    tracking_ = on;
    UpdateMonitor();
  }

  void SetClickMode(bool on) override {
    click_mode_ = on;
    UpdateMonitor();
  }

 private:
  void UpdateMonitor() {
    if (tracking_ || click_mode_) {
      StartMonitor();
    } else {
      StopMonitor();
    }
  }

  void StartMonitor() {
    if (monitor_) return;
    const NSEventMask mask = NSEventMaskMouseMoved | NSEventMaskRightMouseDragged | NSEventMaskLeftMouseDragged |
                             NSEventMaskRightMouseUp | NSEventMaskRightMouseDown | NSEventMaskLeftMouseDown |
                             NSEventMaskLeftMouseUp | NSEventMaskOtherMouseDown | NSEventMaskKeyDown;
    SurfaceMac* self = this;
    monitor_ = [NSEvent addLocalMonitorForEventsMatchingMask:mask
                                                     handler:^NSEvent*(NSEvent* e) {
                                                       return self->Handle(e);
                                                     }];
  }

  void StopMonitor() {
    if (monitor_) [NSEvent removeMonitor:monitor_];
    monitor_ = nil;
  }

  // Returns the event to let it through, nil to swallow it.
  NSEvent* Handle(NSEvent* e) {
    double x = 0, y = 0;
    CocoaToCef(ScreenPointOf(e), &x, &y);
    switch (e.type) {
      case NSEventTypeMouseMoved:
      case NSEventTypeRightMouseDragged:
      case NSEventTypeLeftMouseDragged:
        if (events_.moved) events_.moved(x, y);
        return tracking_ ? nil : e;
      case NSEventTypeRightMouseUp:
        if (tracking_) {
          if (g_test_mode) g_test_right_down = false;
          if (events_.released) events_.released(x, y);
          return nil;
        }
        return e;
      case NSEventTypeLeftMouseDown:
        if (click_mode_ && !tracking_) {
          if (NSPointInRect(ScreenPointOf(e), panel_.frame)) return nil;  // Decided on the release.
          if (events_.dismissed) events_.dismissed();
          return e;
        }
        return tracking_ ? nil : e;
      case NSEventTypeLeftMouseUp:
        if (click_mode_ && !tracking_) {
          if (events_.clicked) events_.clicked(x, y);
          return nil;
        }
        return tracking_ ? nil : e;
      case NSEventTypeRightMouseDown:
      case NSEventTypeOtherMouseDown:
        if (!tracking_ && events_.dismissed) events_.dismissed();
        return nil;
      case NSEventTypeKeyDown:
        if (e.keyCode == 53 /* Esc */) {
          if (events_.dismissed) events_.dismissed();
          return nil;
        }
        return e;
      default:
        return e;
    }
  }

  SurfaceEvents events_;
  NSPanel* __strong panel_ = nil;
  CALayer* __strong layer_ = nil;
  NSWindow* __weak parent_ = nil;
  id __strong monitor_ = nil;
  float scale_ = 1;
  bool visible_ = false;
  bool tracking_ = false;
  bool click_mode_ = false;
};

}  // namespace

// static
std::unique_ptr<Surface> Surface::Create(SurfaceEvents events) {
  return std::make_unique<SurfaceMac>(std::move(events));
}

bool PointerPosition(double* x, double* y) {
  CocoaToCef([NSEvent mouseLocation], x, y);
  return true;
}

float ScaleAt(double x, double y, CefRect* work_area) {
  const NSPoint p = CefToCocoa(x, y);
  NSScreen* best = nil;
  for (NSScreen* s in [NSScreen screens]) {
    if (NSPointInRect(p, s.frame)) {
      best = s;
      break;
    }
  }
  if (!best) best = [NSScreen mainScreen];
  if (!best) {
    if (work_area) *work_area = CefRect();
    return 1.0f;
  }
  if (work_area) {
    const NSRect v = best.visibleFrame;
    double left = 0, top = 0;
    CocoaToCef(NSMakePoint(NSMinX(v), NSMaxY(v)), &left, &top);
    *work_area = CefRect(static_cast<int>(left), static_cast<int>(top), static_cast<int>(NSWidth(v)),
                         static_cast<int>(NSHeight(v)));
  }
  return best.backingScaleFactor > 0 ? static_cast<float>(best.backingScaleFactor) : 1.0f;
}

bool RightButtonHeld() {
  if (g_test_mode) return g_test_right_down;
  return ([NSEvent pressedMouseButtons] & (1u << 1)) != 0;
}

bool WindowContains(CefWindowHandle, CefWindowHandle) { return false; }

}  // namespace platform

// ---------------------------------------------------------------------------------------------------------------
// Input

namespace input {

void Install(Resolver) {
  if (g_press_monitor) return;
  // Only remembers where and when the last right press was and how far the pointer went since (RunContextMenu comes
  // a renderer round trip later: moves dispatched before it are seen here, not by TrackHold's loop).
  g_press_monitor = [NSEvent
      addLocalMonitorForEventsMatchingMask:NSEventMaskRightMouseDown | NSEventMaskRightMouseDragged
                                   handler:^NSEvent*(NSEvent* e) {
                                     const NSPoint p = ScreenPointOf(e);
                                     if (e.type == NSEventTypeRightMouseDown) {
                                       g_press_point = p;
                                       g_press_time = e.timestamp;
                                       g_press_travel = 0;
                                     } else {
                                       g_press_travel = std::max(
                                           g_press_travel, std::hypot(p.x - g_press_point.x, p.y - g_press_point.y));
                                     }
                                     return e;
                                   }];
}

void Uninstall() {
  if (g_press_monitor) [NSEvent removeMonitor:g_press_monitor];
  g_press_monitor = nil;
}

bool TakeHold(int, double*, double*) { return false; }
void HoldHandled(bool) {}

HoldResult TrackHold(int hold_ms, double tolerance_dip, double* x, double* y) {
  if (!platform::RightButtonHeld()) return HoldResult::kReleased;  // A keyboard menu, Ctrl+click, or already up.
  // The left button held too (a text selection or a drag going on): the normal menu.
  if (g_test_mode ? g_test_left_down : ([NSEvent pressedMouseButtons] & 1u) != 0) return HoldResult::kMoved;
  const NSTimeInterval now = [NSProcessInfo processInfo].systemUptime;
  // The press: the monitor's when it is recent, else now (where the pointer is).
  NSPoint start = [NSEvent mouseLocation];
  NSTimeInterval pressed_at = now;
  if (g_press_time > 0 && now - g_press_time < 2.0) {
    start = g_press_point;
    pressed_at = g_press_time;
    if (g_press_travel > tolerance_dip) return HoldResult::kMoved;  // Moved before the menu request came.
  }
  CocoaToCef(start, x, y);
  const double wait = std::max(0.0, hold_ms / 1000.0 - (now - pressed_at));
  NSDate* deadline = [NSDate dateWithTimeIntervalSinceNow:wait];
  const NSEventMask mask = NSEventMaskRightMouseUp | NSEventMaskRightMouseDragged | NSEventMaskMouseMoved |
                           NSEventMaskLeftMouseDown | NSEventMaskOtherMouseDown | NSEventMaskKeyDown;
  while (true) {
    NSEvent* e = [NSApp nextEventMatchingMask:mask untilDate:deadline inMode:NSEventTrackingRunLoopMode dequeue:YES];
    if (!e) break;  // The hold time passed.
    switch (e.type) {
      case NSEventTypeRightMouseUp:
        if (g_test_mode) g_test_right_down = false;
        return HoldResult::kReleased;
      case NSEventTypeRightMouseDragged:
      case NSEventTypeMouseMoved: {
        const NSPoint p = ScreenPointOf(e);
        if (std::hypot(p.x - start.x, p.y - start.y) > tolerance_dip) return HoldResult::kMoved;
        break;
      }
      default:
        return HoldResult::kMoved;  // Another button or a key: the normal menu.
    }
  }
  return platform::RightButtonHeld() ? HoldResult::kHeld : HoldResult::kReleased;
}

#if VEYRA_TEST_HOOKS
void SetTestMode(bool on) {
  g_test_mode = on;
  g_test_right_down = false;
}
bool TestMode() { return g_test_mode; }

void PostTestMouse(CefWindowHandle window, const char* type, double x, double y) {
  NSWindow* w = window ? ((__bridge NSView*)window).window : nil;
  if (!w) return;
  const std::string t = type;
  NSEventType et;
  if (t == "down") {
    et = NSEventTypeRightMouseDown;
    g_test_right_down = true;
  } else if (t == "move") {
    et = g_test_right_down ? NSEventTypeRightMouseDragged : NSEventTypeMouseMoved;
  } else if (t == "up") {
    et = NSEventTypeRightMouseUp;
    g_test_right_down = false;
  } else if (t == "ldown") {
    et = NSEventTypeLeftMouseDown;
    g_test_left_down = true;
  } else if (t == "lup") {
    et = NSEventTypeLeftMouseUp;
    g_test_left_down = false;
  } else {
    return;
  }
  const NSPoint loc = [w convertPointFromScreen:CefToCocoa(x, y)];
  NSEvent* e = [NSEvent mouseEventWithType:et
                                  location:loc
                             modifierFlags:0
                                 timestamp:[NSProcessInfo processInfo].systemUptime
                              windowNumber:w.windowNumber
                                   context:nil
                               eventNumber:0
                                clickCount:1
                                  pressure:(et == NSEventTypeRightMouseDown || et == NSEventTypeLeftMouseDown) ? 1.0f
                                                                                                             : 0.0f];
  if (e) [NSApp postEvent:e atStart:NO];
}
#endif

}  // namespace input
}  // namespace veyra::wheel
