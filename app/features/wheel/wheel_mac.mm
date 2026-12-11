// Quick Wheel (UI-060), macOS: the overlay's panel and the hold detection (wheel_platform.h).
//
// The menu of a page comes on the right press (macOS convention): RunContextMenu waits up to the hold time in an
// event tracking loop (TrackHold, as a menu's own tracking does) for the release or a move; held still, the wheel
// opens instead. While the wheel is open a local event monitor (Veyra's own events only) follows the pointer and
// takes the release / clicks / Esc. Nothing here changes VeyraApplication's sendEvent:.
//
// Trackpad (InstallFingers): two fingers resting without a press for the hold time open the wheel at the pointer
// (core/finger_hold.h). Another local monitor reads the trackpad's scroll phases (may begin / began / ended),
// pinches, presses and keys; it decides at once for every event, and swallows only the scroll of a ring the
// fingers hold open and the momentum after it.

#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>

#include <dlfcn.h>

#include <algorithm>
#include <cmath>
#include <string>

#include "app/features/wheel/core/finger_hold.h"
#include "app/features/wheel/wheel_platform.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"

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

bool WindowContains(CefWindowHandle outer, CefWindowHandle inner) {
  NSView* o = (__bridge NSView*)outer;
  NSView* i = (__bridge NSView*)inner;
  return o && i && (i == o || [i isDescendantOf:o]);
}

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

// ---------------------------------------------------------------------------------------------------------------
// Trackpad: two fingers resting, no press (core/finger_hold.h decides; this feeds it and does what it says).

namespace {

// The overlay page is woken this long before the hold time ends (a renderer wakes in ~150 ms), not at the touch:
// most two-finger touches are scrolls that begin sooner and never need it.
constexpr int64_t kWarmBeforeMs = 160;

FingerHold& Fingers() {
  static FingerHold* const f = new FingerHold([] {
    FingerConfig c;
    c.gain = 1.0;
    c.reach = 96;  // Between the dead zone (24) and the ring's edge (146): a short slide picks a wedge.
    return c;
  }());
  return *f;
}
FingerHooks& Hooks() {
  static FingerHooks* const h = new FingerHooks();
  return *h;
}
id __strong g_finger_monitor = nil;
int g_finger_gesture = 0;  // The current hold's number (FingersOpened answers it).
int g_finger_timer = 0;    // Only the newest scheduled tick runs.
bool g_finger_warmed = false;
double g_finger_x = 0, g_finger_y = 0;  // Where the contact armed (screen DIPs): the ring's centre.
#if VEYRA_TEST_HOOKS
bool g_test_scrolled = false;  // Test posting: this contact has begun scrolling.
bool g_test_flicking = false;  // Test posting: momentum began.
int g_monitor_events = 0;      // Events the monitor handled, and the slowest (µs).
int g_monitor_max_us = 0;
std::string g_test_note;  // The last arming decision (tests).
#endif

int64_t UptimeMs() { return static_cast<int64_t>([NSProcessInfo processInfo].systemUptime * 1000.0); }

ScrollPhase PhaseOf(NSEventPhase p) {
  if (p & NSEventPhaseMayBegin) return ScrollPhase::kMayBegin;
  if (p & NSEventPhaseBegan) return ScrollPhase::kBegan;
  if (p & NSEventPhaseChanged) return ScrollPhase::kChanged;
  if (p & NSEventPhaseStationary) return ScrollPhase::kStationary;
  if (p & NSEventPhaseEnded) return ScrollPhase::kEnded;
  if (p & NSEventPhaseCancelled) return ScrollPhase::kCancelled;
  return ScrollPhase::kNone;
}
MomentumPhase MomentumOf(NSEventPhase p) {
  if (p & (NSEventPhaseBegan | NSEventPhaseMayBegin)) return MomentumPhase::kBegan;
  if (p & (NSEventPhaseChanged | NSEventPhaseStationary)) return MomentumPhase::kChanged;
  if (p & (NSEventPhaseEnded | NSEventPhaseCancelled)) return MomentumPhase::kEnded;
  return MomentumPhase::kNone;
}

void Apply(const FingerHold::Out& out) {
  FingerHooks& h = Hooks();
  if (out.moved && h.moved) h.moved(Fingers().dx(), Fingers().dy());
  if (out.lifted && h.lifted) h.lifted();
  if (out.dismissed && h.dismissed) h.dismissed();
}

void ScheduleTick();

void Tick(int timer) {
  if (timer != g_finger_timer) return;
  FingerHold& f = Fingers();
  if (f.state() != FingerHold::State::kArming) return;
  const int64_t now = UptimeMs();
  if (!g_finger_warmed && f.RemainingMs(now) <= kWarmBeforeMs) {
    g_finger_warmed = true;
    if (Hooks().warm) Hooks().warm();
  }
  if (f.Tick(now).open) {
    const int gesture = ++g_finger_gesture;
    if (Hooks().open) {
      Hooks().open(gesture, g_finger_x, g_finger_y);
    } else {
      f.Opened(false);
    }
    return;
  }
  ScheduleTick();
}

void ScheduleTick() {
  const int64_t left = Fingers().RemainingMs(UptimeMs());
  if (left < 0) return;
  const int64_t wait = !g_finger_warmed && left > kWarmBeforeMs ? left - kWarmBeforeMs : left;
  const int timer = ++g_finger_timer;
  CefPostDelayedTask(TID_UI, base::BindOnce(&Tick, timer), wait);
}

// Veyra is the active app and the event's window is its key window (tests: any of Veyra's windows).
bool KeyWindowEvent(NSEvent* e) {
  if (!e.window) return false;
  if (g_test_mode) return true;
  return NSApp.isActive && e.window.isKeyWindow;
}

bool AnyButtonDown() {
  if (g_test_mode) return g_test_left_down || g_test_right_down;
  return [NSEvent pressedMouseButtons] != 0;
}

// The deepest view under the event's location in its window.
NSView* ViewUnder(NSEvent* e) {
  NSView* root = e.window.contentView;
  if (!root) return nil;
  if (root.superview) root = root.superview;  // The window's frame view: its own superview is the window.
  NSPoint p = e.locationInWindow;
  if (root.superview) p = [root.superview convertPoint:p fromView:nil];
  return [root hitTest:p];
}

// Returns the event to pass it on, nil to swallow it. Every path returns at once (no waiting, no page round trip).
NSEvent* HandleFingers(NSEvent* e) {
  FingerHold& f = Fingers();
  FingerHold::Out out;
  switch (e.type) {
    case NSEventTypeScrollWheel: {
      const ScrollPhase phase = PhaseOf(e.phase);
      const MomentumPhase momentum = MomentumOf(e.momentumPhase);
      // The fingers' movement in screen directions (x right, y down), whatever "natural scrolling" says: with it,
      // content (and the deltas) follow the fingers.
      double dx = 0, dy = 0;
      if (e.hasPreciseScrollingDeltas) {
        const double sign = e.isDirectionInvertedFromDevice ? 1.0 : -1.0;
        dx = e.scrollingDeltaX * sign;
        dy = e.scrollingDeltaY * sign;
      }
      const int64_t now = UptimeMs();
      out = f.Scroll(now, phase, momentum, dx, dy);
      if (out.arm) {
        int hold = 0;
        if (Hooks().arm && KeyWindowEvent(e) && !AnyButtonDown()) {
          if (NSView* view = ViewUnder(e)) {
            double x = 0, y = 0;
            CocoaToCef(ScreenPointOf(e), &x, &y);
            hold = Hooks().arm((__bridge CefWindowHandle)view, x, y);
            if (hold > 0) {
              g_finger_x = x;
              g_finger_y = y;
            }
          }
        }
#if VEYRA_TEST_HOOKS
        g_test_note = "arm window=" + std::to_string(e.window ? 1 : 0) + " num=" + std::to_string(e.windowNumber) +
                      " key=" + std::to_string(KeyWindowEvent(e) ? 1 : 0) + " hold=" + std::to_string(hold);
#endif
        f.Arm(now, hold);
        if (f.state() == FingerHold::State::kArming) {
          g_finger_warmed = false;
          ScheduleTick();
        }
      }
      break;
    }
    case NSEventTypeMagnify:
    case NSEventTypeRotate:
      if (e.phase == NSEventPhaseMayBegin) return e;
      out = f.Interrupt();  // A pinch or a rotation.
      break;
    case NSEventTypeSwipe:
    case NSEventTypeSmartMagnify:
    case NSEventTypeLeftMouseDown:
    case NSEventTypeRightMouseDown:
    case NSEventTypeOtherMouseDown:
      out = f.Interrupt();  // A two-finger click or tap is a right press: its own menu / hold path.
      break;
    case NSEventTypeKeyDown:
      out = f.Key(UptimeMs());
      if (out.dismissed && e.keyCode != 53 /* Esc closes the ring and stops there */) out.pass = true;
      break;
    default:
      return e;
  }
  Apply(out);
  return out.pass ? e : nil;
}

#if VEYRA_TEST_HOOKS
const char* StateName(FingerHold::State s) {
  switch (s) {
    case FingerHold::State::kIdle: return "idle";
    case FingerHold::State::kArming: return "arming";
    case FingerHold::State::kHeld: return "held";
    case FingerHold::State::kOpen: return "open";
    case FingerHold::State::kDraining: return "draining";
    case FingerHold::State::kIgnored: return "ignored";
  }
  return "";
}
#endif

}  // namespace

void InstallFingers(FingerHooks hooks) {
  Hooks() = std::move(hooks);
  if (g_finger_monitor) return;
  const NSEventMask mask = NSEventMaskScrollWheel | NSEventMaskMagnify | NSEventMaskRotate | NSEventMaskSwipe |
                           NSEventMaskSmartMagnify | NSEventMaskLeftMouseDown | NSEventMaskRightMouseDown |
                           NSEventMaskOtherMouseDown | NSEventMaskKeyDown;
  g_finger_monitor = [NSEvent addLocalMonitorForEventsMatchingMask:mask
                                                           handler:^NSEvent*(NSEvent* e) {
                                                             if (!e) return e;
#if VEYRA_TEST_HOOKS
                                                             const CFTimeInterval t0 = CACurrentMediaTime();
                                                             NSEvent* r = HandleFingers(e);
                                                             const int us = static_cast<int>(
                                                                 (CACurrentMediaTime() - t0) * 1e6);
                                                             ++g_monitor_events;
                                                             g_monitor_max_us = std::max(g_monitor_max_us, us);
                                                             return r;
#else
                                                             return HandleFingers(e);
#endif
                                                           }];
}

bool FingersPending(int gesture) {
  return gesture == g_finger_gesture && Fingers().state() == FingerHold::State::kHeld;
}

void FingersOpened(int gesture, bool opened) {
  if (gesture != g_finger_gesture) {
    if (opened && Hooks().dismissed) Hooks().dismissed();  // An old gesture's ring: never stays.
    return;
  }
  Apply(Fingers().Opened(opened));
}

void FingersClosed() { Fingers().Closed(); }

#if VEYRA_TEST_HOOKS
void SetTestMode(bool on) {
  g_test_mode = on;
  g_test_right_down = false;
  Fingers().Reset();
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

bool PostTestFingers(CefWindowHandle window, const char* type, double x, double y, double dx, double dy) {
  NSWindow* w = window ? ((__bridge NSView*)window).window : nil;
  if (!w) return false;
  const std::string t = type;
  // CGScrollPhase / CGMomentumScrollPhase values.
  int64_t phase = 0, momentum = 0;
  if (t == "down") {
    phase = kCGScrollPhaseMayBegin;
    g_test_scrolled = false;
    dx = dy = 0;
  } else if (t == "move") {
    phase = g_test_scrolled ? kCGScrollPhaseChanged : kCGScrollPhaseBegan;
    g_test_scrolled = true;
  } else if (t == "up") {
    phase = g_test_scrolled ? kCGScrollPhaseEnded : kCGScrollPhaseCancelled;
    g_test_scrolled = false;
    dx = dy = 0;
  } else if (t == "flick") {
    momentum = g_test_flicking ? kCGMomentumScrollPhaseContinue : kCGMomentumScrollPhaseBegin;
    g_test_flicking = true;
  } else if (t == "flickEnd") {
    momentum = kCGMomentumScrollPhaseEnd;
    g_test_flicking = false;
    dx = dy = 0;
  } else {
    return false;
  }
  // The content deltas a trackpad reports for that finger movement (see HandleFingers): with "natural scrolling"
  // they follow the fingers, without it they are reversed. The flag of a made event is read from a first one.
  using SetWindowLocation = void (*)(CGEventRef, CGPoint);
  static const SetWindowLocation set_window_location =
      reinterpret_cast<SetWindowLocation>(dlsym(RTLD_DEFAULT, "CGEventSetWindowLocation"));
  auto make = [&](int32_t content_y, int32_t content_x) -> CGEventRef {
    CGEventRef cg = CGEventCreateScrollWheelEvent2(nullptr, kCGScrollEventUnitPixel, 2, content_y, content_x, 0);
    if (!cg) return nullptr;
    CGEventSetLocation(cg, CGPointMake(x, y));  // Global display coordinates: top-left origin, as CEF's.
    // NSEvent takes an event's window from a field the public API does not name (51, the event record's window)
    // and its location in the window from the record's window location (CoreGraphics SPI): without both a made
    // scroll event has no window and AppKit never dispatches it to the page. Test builds only.
    CGEventSetIntegerValueField(cg, static_cast<CGEventField>(51), w.windowNumber);
    if (set_window_location) {
      const NSPoint in_window = [w convertPointFromScreen:CefToCocoa(x, y)];
      set_window_location(cg, CGPointMake(in_window.x, NSHeight(w.frame) - in_window.y));
    }
    CGEventSetIntegerValueField(cg, kCGScrollWheelEventIsContinuous, 1);
    CGEventSetIntegerValueField(cg, kCGScrollWheelEventScrollPhase, phase);
    CGEventSetIntegerValueField(cg, kCGScrollWheelEventMomentumPhase, momentum);
    return cg;
  };
  CGEventRef probe = make(0, 0);
  if (!probe) return false;
  NSEvent* probe_event = [NSEvent eventWithCGEvent:probe];
  const double sign = probe_event.isDirectionInvertedFromDevice ? 1.0 : -1.0;
  CFRelease(probe);
  CGEventRef cg = make(static_cast<int32_t>(std::lround(dy * sign)), static_cast<int32_t>(std::lround(dx * sign)));
  if (!cg) return false;
  NSEvent* e = [NSEvent eventWithCGEvent:cg];
  CFRelease(cg);
  if (!e) return false;
  [NSApp postEvent:e atStart:NO];
  return true;
}

std::string FingerStateForTests() { return std::string(StateName(Fingers().state())) + "|" + g_test_note; }
void FingerStatsForTests(int* events, int* max_us) {
  *events = g_monitor_events;
  *max_us = g_monitor_max_us;
}
#endif

}  // namespace input
}  // namespace veyra::wheel
