// Two-finger swipe between pages on macOS (OSM-002, docs/bridge/gestures.md). A local event monitor follows the
// trackpad's scroll gestures over a tab's page (never the sidebar: the spaces' own swipe lives there). When the
// fingers move sideways and the page says it cannot use that movement (core/swipe_model.h), an arrow comes in from
// the page's edge and follows the fingers; letting go past the threshold goes Back or Forward (nav.back /
// nav.forward of the tab's window). Pinch to zoom and smart zoom (two-finger double tap) are Chromium's own.
//
// The monitor only looks at scroll events (no timer, no work while the fingers are still) and honours the system
// setting "Swipe between pages" (NSEvent.isSwipeTrackingFromScrollEventsEnabled). The page is asked once per
// gesture, over the DevTools protocol in-process (Runtime.evaluate, a few milliseconds); until it answers the events
// go to the page as usual.
//
// Covers: OSM-002

#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>

#include "app/core/devtools_call.h"
#include "app/core/veyra_window.h"
#include "app/features/feature.h"
#include "app/features/gestures/core/swipe_model.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"

#if VEYRA_TEST_HOOKS
#include "app/features/wheel/wheel_platform.h"
#include "include/base/cef_callback.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#endif

// The arrow: a round badge at the page's left (Back) or right (Forward) edge, sliding in with the fingers; it fills
// with the accent color once letting go would navigate.
@interface VeyraSwipeArrow : NSView
@property(nonatomic) BOOL back;
@property(nonatomic) BOOL armed;
@end

@implementation VeyraSwipeArrow {
  CAShapeLayer* disc_;
  CAShapeLayer* glyph_;
}

- (instancetype)initWithFrame:(NSRect)frame {
  if ((self = [super initWithFrame:frame])) {
    self.wantsLayer = YES;
    disc_ = [CAShapeLayer layer];
    glyph_ = [CAShapeLayer layer];
    disc_.shadowOpacity = 0.25;
    disc_.shadowRadius = 6;
    disc_.shadowOffset = CGSizeMake(0, -1);
    glyph_.fillColor = nil;
    glyph_.lineWidth = 2.5;
    glyph_.lineCap = kCALineCapRound;
    glyph_.lineJoin = kCALineJoinRound;
    [self.layer addSublayer:disc_];
    [self.layer addSublayer:glyph_];
  }
  return self;
}

- (BOOL)isFlipped {
  return YES;
}
- (NSView*)hitTest:(NSPoint)point {
  return nil;  // Never takes a click.
}

- (void)updateLayer {
  const CGFloat d = NSWidth(self.bounds);
  disc_.frame = self.bounds;
  glyph_.frame = self.bounds;
  CGPathRef circle = CGPathCreateWithEllipseInRect(CGRectMake(0, 0, d, d), nullptr);
  disc_.path = circle;
  CGPathRelease(circle);
  CGMutablePathRef arrow = CGPathCreateMutable();
  const CGFloat c = d / 2, s = d * 0.18;
  const CGFloat dir = self.back ? -1 : 1;
  CGPathMoveToPoint(arrow, nullptr, c - dir * s * 1.2, c);
  CGPathAddLineToPoint(arrow, nullptr, c + dir * s * 1.2, c);
  CGPathMoveToPoint(arrow, nullptr, c + dir * s * 0.1, c - s);
  CGPathAddLineToPoint(arrow, nullptr, c + dir * s * 1.2, c);
  CGPathAddLineToPoint(arrow, nullptr, c + dir * s * 0.1, c + s);
  glyph_.path = arrow;
  CGPathRelease(arrow);
  [self.effectiveAppearance performAsCurrentDrawingAppearance:^{
    disc_.fillColor = (self.armed ? NSColor.controlAccentColor : NSColor.windowBackgroundColor).CGColor;
    disc_.strokeColor = [NSColor.separatorColor CGColor];
    disc_.lineWidth = self.armed ? 0 : 0.5;
    glyph_.strokeColor = (self.armed ? NSColor.whiteColor : NSColor.labelColor).CGColor;
  }];
}

- (BOOL)wantsUpdateLayer {
  return YES;
}
@end

namespace veyra {
namespace {

constexpr CGFloat kArrowSize = 44;

struct SwipeState {
  gestures::SwipeTracker tracker;
  bool active = false;     // a gesture over a page is being followed
  bool swallow_momentum = false;  // the flick after a swipe
  int window_id = 0;
  int tab_id = 0;
  int probe = 0;           // the probe of the current gesture (late answers of older ones are dropped)
  __weak NSView* page = nil;
  CefRefPtr<CefBrowser> browser;  // the page's browser during a gesture
  bool probed = false;
  VeyraSwipeArrow* arrow = nil;
  id monitor = nil;
#if VEYRA_TEST_HOOKS
  bool force_enabled = false;  // tests: swipe even when the system setting "Swipe between pages" is off
  int swipes_started = 0;
  int navigations = 0;
  std::string last;
#endif
};
SwipeState& S() {
  static SwipeState* s = new SwipeState();  // main thread; process lifetime
  return *s;
}

int64_t NowMs() { return static_cast<int64_t>([NSProcessInfo processInfo].systemUptime * 1000); }

// The active tab whose page view is under the event, if any.
bool PageUnder(NSEvent* e, VeyraWindow::PageBrowser* out, NSView** view) {
  if (!e.window) return false;
  for (VeyraWindow::PageBrowser& p : VeyraWindow::PageBrowsers()) {
    if (!p.is_tab || !p.active || !p.browser) continue;
    NSView* v = (__bridge NSView*)p.browser->GetHost()->GetWindowHandle();
    if (!v || v.window != e.window || v.hiddenOrHasHiddenAncestor) continue;
    const NSPoint at = [v convertPoint:e.locationInWindow fromView:nil];
    if (!NSPointInRect(at, v.bounds)) continue;
    *out = p;
    *view = v;
    return true;
  }
  return false;
}

// What the page under (x, y) (view points, top-left) can do with horizontal scrolling: [left, right, wheel].
std::string ProbeScript(double x, double y, double view_width) {
  return "(() => { const s = innerWidth / " + std::to_string(view_width) + "; const x = " + std::to_string(x) +
         " * s, y = " + std::to_string(y) +
         " * s;"
         " let left = false, right = false, wheel = false;"
         " const takes = (t) => { try { const l = getEventListeners(t);"
         "   return ['wheel', 'mousewheel'].some((k) => (l[k] || []).some((e) => !e.passive)); } catch { return false; } };"
         " const root = document.scrollingElement || document.documentElement;"
         " for (let e = document.elementFromPoint(x, y); e; e = e.parentElement) {"
         "   if (e.tagName === 'IFRAME' || e.tagName === 'EMBED' || e.tagName === 'OBJECT') wheel = true;"
         "   if (takes(e)) wheel = true;"
         "   if (e === root || e === document.body) break;"
         "   const ox = getComputedStyle(e).overflowX;"
         "   if ((ox === 'auto' || ox === 'scroll') && e.scrollWidth > e.clientWidth + 1) {"
         "     if (e.scrollLeft > 0) left = true;"
         "     if (e.scrollLeft + e.clientWidth < e.scrollWidth - 1) right = true; } }"
         " if (takes(document) || takes(window)) wheel = true;"
         " if (root && getComputedStyle(root).overflowX !== 'hidden') {"
         "   if (root.scrollLeft > 0) left = true;"
         "   if (root.scrollLeft + root.clientWidth < root.scrollWidth - 1) right = true; }"
         " return [left, right, wheel]; })()";
}

void HideArrow(bool animated) {
  SwipeState& s = S();
  VeyraSwipeArrow* arrow = s.arrow;
  s.arrow = nil;
  if (!arrow) return;
  if (!animated) {
    [arrow removeFromSuperview];
    return;
  }
  [NSAnimationContext
      runAnimationGroup:^(NSAnimationContext* ctx) {
        ctx.duration = 0.18;
        arrow.animator.alphaValue = 0;
      }
      completionHandler:^{
        [arrow removeFromSuperview];
      }];
}

void UpdateArrow() {
  SwipeState& s = S();
  NSView* page = s.page;
  if (!page || s.tracker.state() != gestures::SwipeTracker::State::kSwiping) return;
  NSView* host = page.superview ?: page;
  if (!s.arrow) {
    s.arrow = [[VeyraSwipeArrow alloc] initWithFrame:NSMakeRect(0, 0, kArrowSize, kArrowSize)];
    s.arrow.back = s.tracker.back();
    [host addSubview:s.arrow positioned:NSWindowAbove relativeTo:nil];
  }
  const double p = std::abs(s.tracker.progress());
  const NSRect r = [host convertRect:page.bounds fromView:page];
  // From just outside the edge to 24 points inside it.
  const CGFloat travel = kArrowSize + 24;
  const CGFloat inset = -kArrowSize + travel * static_cast<CGFloat>(std::min(1.0, p / gestures::SwipeTracker::kCommitFraction));
  const CGFloat x = s.tracker.back() ? NSMinX(r) + inset : NSMaxX(r) - inset - kArrowSize;
  const CGFloat y = NSMidY(r) - kArrowSize / 2;
  s.arrow.frame = NSMakeRect(x, y, kArrowSize, kArrowSize);
  s.arrow.alphaValue = static_cast<CGFloat>(std::min(1.0, p * 4));
  const BOOL armed = s.tracker.committed_if_released();
  if (armed != s.arrow.armed) {
    s.arrow.armed = armed;
    s.arrow.needsDisplay = YES;
  }
}

void Navigate(bool back) {
  SwipeState& s = S();
  VeyraWindow* w = VeyraWindow::FromId(s.window_id);
  if (!w) return;
#if VEYRA_TEST_HOOKS
  ++s.navigations;
  s.last = back ? "back" : "forward";
#endif
  w->RunCommand(back ? "nav.back" : "nav.forward");
}

void StartGesture(NSEvent* e) {
  SwipeState& s = S();
  s.active = false;
  HideArrow(false);
  VeyraWindow::PageBrowser page;
  NSView* view = nil;
  bool enabled = NSEvent.isSwipeTrackingFromScrollEventsEnabled;
#if VEYRA_TEST_HOOKS
  enabled = enabled || s.force_enabled;
#endif
  if (!enabled || !PageUnder(e, &page, &view)) return;
  s.active = true;
  s.window_id = page.window_id;
  s.tab_id = page.tab_id;
  s.page = view;
  s.tracker.Start(page.can_go_back, page.can_go_forward);
  s.browser = page.browser;
  s.probed = false;
  ++s.probe;
}

// Asks the page under |e| whether it can use a sideways movement (once per gesture, only once the fingers clearly
// move sideways with history that way: vertical scrolling never asks).
void AskPage(NSEvent* e) {
  SwipeState& s = S();
  NSView* view = s.page;
  if (s.probed || !view || !s.browser) return;
  s.probed = true;
  const int probe = s.probe;
  const NSPoint at = [view convertPoint:e.locationInWindow fromView:nil];
  const double y = view.isFlipped ? at.y : NSHeight(view.bounds) - at.y;
  CefRefPtr<CefDictionaryValue> params = CefDictionaryValue::Create();
  params->SetString("expression", ProbeScript(at.x, y, NSWidth(view.bounds)));
  params->SetBool("returnByValue", true);
  params->SetBool("includeCommandLineAPI", true);  // getEventListeners
  params->SetBool("silent", true);
  devtools::Call(s.browser, "Runtime.evaluate", params, [probe](CefRefPtr<CefDictionaryValue> result) {
    SwipeState& st = S();
    if (st.probe != probe || !st.active) return;
    gestures::PageAnswer answer;
    answer.takes_wheel = true;  // no answer (a crashed or busy page): leave the gesture to the page
    CefRefPtr<CefDictionaryValue> r = result && result->GetType("result") == VTYPE_DICTIONARY
                                          ? result->GetDictionary("result")
                                          : nullptr;
    CefRefPtr<CefListValue> v = r && r->GetType("value") == VTYPE_LIST ? r->GetList("value") : nullptr;
    if (v && v->GetSize() == 3) {
      answer.can_scroll_left = v->GetBool(0);
      answer.can_scroll_right = v->GetBool(1);
      answer.takes_wheel = v->GetBool(2);
    }
    st.tracker.SetPageAnswer(answer);
#if VEYRA_TEST_HOOKS
    if (st.tracker.state() == gestures::SwipeTracker::State::kSwiping) ++st.swipes_started;
#endif
    UpdateArrow();
  });
}

// Returns the event to pass it on, nil to swallow it.
NSEvent* OnScroll(NSEvent* e) {
  SwipeState& s = S();
  if (e.momentumPhase != NSEventPhaseNone) {
    // The flick after a swipe belongs to it: the page must not scroll from the movement that went Back.
    if (!s.swallow_momentum) return e;
    if (e.momentumPhase & (NSEventPhaseEnded | NSEventPhaseCancelled)) s.swallow_momentum = false;
    return nil;
  }
  if (!e.hasPreciseScrollingDeltas) return e;  // a mouse wheel
  s.swallow_momentum = false;
  const NSEventPhase phase = e.phase;
  if (phase & (NSEventPhaseMayBegin | NSEventPhaseBegan)) {
    if ((phase & NSEventPhaseMayBegin) || !s.active) StartGesture(e);
    if (phase & NSEventPhaseMayBegin) return e;
  }
  if (!s.active) return e;
  if (phase & (NSEventPhaseEnded | NSEventPhaseCancelled)) {
    const bool swiping = s.tracker.state() == gestures::SwipeTracker::State::kSwiping;
    const gestures::SwipeTracker::Result r = s.tracker.End((phase & NSEventPhaseCancelled) != 0);
    s.active = false;
    s.browser = nullptr;
    s.swallow_momentum = swiping;
    if (r != gestures::SwipeTracker::Result::kNone) Navigate(r == gestures::SwipeTracker::Result::kBack);
    HideArrow(true);
    return swiping ? nil : e;
  }
  // The direction the content would scroll (positive x: toward its left edge, which is Back), as Chromium's history
  // swipe does: with "natural scrolling" that is the fingers' direction, without it the opposite.
  const bool swallow = s.tracker.Move(e.scrollingDeltaX, e.scrollingDeltaY, NowMs());
  if (s.tracker.needs_answer()) AskPage(e);
  if (swallow) UpdateArrow();
  return swallow ? nil : e;
}

class GesturesFeature : public Feature {
 public:
  std::string_view name() const override { return "gestures"; }

  void Start(FeatureHost& host) override {
    SwipeState& s = S();
    if (s.monitor) return;  // one monitor for every profile
    s.monitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskScrollWheel
                                                      handler:^NSEvent*(NSEvent* e) {
                                                        return e ? OnScroll(e) : e;
                                                      }];
  }

#if VEYRA_TEST_HOOKS
  // gestures.test (test builds; tests/mac/gestures_e2e_mac.sh): {swipe: dx, dy?, steps?, gapMs?, y?} posts a two-finger swipe
  // that scrolls the content by dx, dy points (dx > 0: toward its left edge, Back)
  // over the active page of the caller's window (scroll events with phases, made from CGEvents and posted to
  // Veyra's own queue, never to the system) and replies at once; {force: true} swipes even with the system setting
  // off; {} reads the counters.
  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override {
    if (request.cmd != "gestures.test") return ReplyError(callback, 404, "unknown command");
    CefRefPtr<CefDictionaryValue> args = request.args;
    SwipeState& s = S();
    if (args->GetType("force") == VTYPE_BOOL) s.force_enabled = args->GetBool("force");
    if (args->GetType("swipe") == VTYPE_INT || args->GetType("swipe") == VTYPE_DOUBLE) {
      auto num = [&](const char* key) {
        return args->GetType(key) == VTYPE_INT ? args->GetInt(key) : args->GetType(key) == VTYPE_DOUBLE ? args->GetDouble(key) : 0.0;
      };
      double dx = num("swipe");
      double dy = num("dy");
      const int steps = args->GetType("steps") == VTYPE_INT ? std::max(2, args->GetInt("steps")) : 12;
      const int gap = args->GetType("gapMs") == VTYPE_INT ? std::max(1, args->GetInt("gapMs")) : 16;
      CefRefPtr<CefBrowser> page;
      for (const VeyraWindow::PageBrowser& p : VeyraWindow::PageBrowsers()) {
        if (p.is_tab && p.active && p.window_id == request.window_id) page = p.browser;
      }
      if (!page) return ReplyError(callback, 409, "no page");
      NSView* v = (__bridge NSView*)page->GetHost()->GetWindowHandle();
      const NSRect screen = [v.window convertRectToScreen:[v convertRect:v.bounds toView:nil]];
      const double primary = NSHeight(NSScreen.screens.firstObject.frame);
      const double x = NSMidX(screen);
      const double y = primary - (NSMaxY(screen) - (args->GetType("y") == VTYPE_INT ? args->GetInt("y") : 200));
      CefWindowHandle handle = page->GetHost()->GetWindowHandle();
      // PostTestFingers takes the fingers' movement; made events say whether "natural scrolling" is on.
      CGEventRef probe = CGEventCreateScrollWheelEvent2(nullptr, kCGScrollEventUnitPixel, 1, 0, 0, 0);
      const bool natural = probe && [NSEvent eventWithCGEvent:probe].isDirectionInvertedFromDevice;
      if (probe) CFRelease(probe);
      const double fingers = natural ? 1.0 : -1.0;
      dx *= fingers;
      dy *= fingers;
      wheel::input::PostTestFingers(handle, "down", x, y, 0, 0);
      for (int i = 0; i < steps; ++i) {
        CefPostDelayedTask(TID_UI, base::BindOnce([](CefWindowHandle h, double px, double py, double mx, double my) {
                             wheel::input::PostTestFingers(h, "move", px, py, mx, my);
                           }, handle, x, y, dx / steps, dy / steps),
                           static_cast<int64_t>(gap) * (i + 1));
      }
      CefPostDelayedTask(TID_UI, base::BindOnce([](CefWindowHandle h, double px, double py) {
                           wheel::input::PostTestFingers(h, "up", px, py, 0, 0);
                         }, handle, x, y),
                         static_cast<int64_t>(gap) * (steps + 1));
    }
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetInt("swipes", s.swipes_started);
    d->SetInt("navigations", s.navigations);
    d->SetString("last", s.last);
    d->SetBool("enabled", NSEvent.isSwipeTrackingFromScrollEventsEnabled);
    d->SetString("state", s.active ? "active" : "idle");
    ReplyDictionary(callback, d);
  }
#endif
};

VEYRA_REGISTER_FEATURE(GesturesFeature);

}  // namespace
}  // namespace veyra
