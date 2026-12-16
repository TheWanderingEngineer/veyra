// Split view backdrop on macOS (app/platform/split_host.h): a flipped view at
// the back of the tab container. Alloy-style tab pages are subviews of the
// container above it; Chrome-style tabs' own windows lie over the container,
// so the gaps between them show this view and take its mouse events.
// SetTabWindowRect / TabWindowRect live in tab_host_mac.mm (they need the own
// tab windows' bookkeeping).

#include "app/platform/split_host.h"

#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>

#include <algorithm>
#include <cmath>

namespace {

NSColor* Color(uint32_t argb, CGFloat alpha = -1) {
  return [NSColor colorWithSRGBRed:((argb >> 16) & 0xFF) / 255.0
                             green:((argb >> 8) & 0xFF) / 255.0
                              blue:(argb & 0xFF) / 255.0
                             alpha:alpha >= 0 ? alpha : ((argb >> 24) & 0xFF) / 255.0];
}

NSRect Points(const CefRect& px, CGFloat scale) {
  return NSMakeRect(px.x / scale, px.y / scale, px.width / scale, px.height / scale);
}

}  // namespace

@interface VeyraSplitBackdropView : NSView
@property(nonatomic) veyra::platform::SplitBackdrop::Look look;
@property(nonatomic) veyra::platform::SplitBackdrop::Callbacks callbacks;
@property(nonatomic) BOOL hover;
@property(nonatomic) BOOL dragging;
@property(nonatomic) CGFloat grabOffset;
@property(nonatomic) int lastPos;
@property(nonatomic, strong) NSTrackingArea* tracking;
- (void)pressFrom:(NSEvent*)event;
@end

@implementation VeyraSplitBackdropView

- (BOOL)isFlipped {
  return YES;  // Like the container: top-left origin.
}

- (BOOL)acceptsFirstMouse:(NSEvent*)event {
  return YES;
}

- (CGFloat)scale {
  const CGFloat s = self.window ? self.window.backingScaleFactor : 1;
  return s > 0 ? s : 1;
}

// The divider's grab area in points: the gap and the rings next to it.
- (NSRect)grabRect {
  const auto& l = self.look;
  NSRect r = Points(l.divider, [self scale]);
  const CGFloat pad = (l.ring_px / [self scale]) + 2;
  return l.vertical ? NSInsetRect(r, 0, -pad) : NSInsetRect(r, -pad, 0);
}

- (void)updateTrackingAreas {
  if (self.tracking) [self removeTrackingArea:self.tracking];
  self.tracking = [[NSTrackingArea alloc]
      initWithRect:self.bounds
           options:NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited | NSTrackingActiveInKeyWindow |
                   NSTrackingInVisibleRect | NSTrackingCursorUpdate
             owner:self
          userInfo:nil];
  [self addTrackingArea:self.tracking];
  [super updateTrackingAreas];
}

- (void)resetCursorRects {
  [self addCursorRect:[self grabRect]
               cursor:self.look.vertical ? NSCursor.resizeUpDownCursor : NSCursor.resizeLeftRightCursor];
}

- (void)setHoverFrom:(NSEvent*)event {
  const NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
  const BOOL on = NSPointInRect(p, [self grabRect]);
  if (on != self.hover) {
    self.hover = on;
    [self setNeedsDisplay:YES];
  }
}

- (void)mouseMoved:(NSEvent*)event {
  [self setHoverFrom:event];
}

- (void)mouseExited:(NSEvent*)event {
  if (self.hover) {
    self.hover = NO;
    [self setNeedsDisplay:YES];
  }
}

- (void)mouseDown:(NSEvent*)event {
  const NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
  const auto& l = self.look;
  const CGFloat s = [self scale];
  if (NSPointInRect(p, [self grabRect])) {
    if (event.clickCount == 2) {
      if (self.callbacks.reset) self.callbacks.reset();
      return;
    }
    const NSRect d = Points(l.divider, s);
    const CGFloat middle = l.vertical ? NSMidY(d) : NSMidX(d);
    self.grabOffset = (l.vertical ? p.y : p.x) - middle;
    self.lastPos = static_cast<int>(std::lround(middle * s));
    self.dragging = YES;
    [self setNeedsDisplay:YES];
    return;
  }
  if (self.callbacks.focus) {
    const NSRect a = Points(l.first, s);
    const CGFloat split = l.vertical ? NSMaxY(a) : NSMaxX(a);
    self.callbacks.focus((l.vertical ? p.y : p.x) < split ? 0 : 1);
  }
}

// A mouse press anywhere in the window or its child windows (a Chrome-style
// tab's own window), from the local event monitor: on the page of the pane
// that is not focused, that pane takes the focus (after the press reached
// the page). Alloy-style pages report no focus change for a click.
- (void)pressFrom:(NSEvent*)event {
  NSWindow* own = self.window;
  NSWindow* w = event.window;
  if (self.hidden || !own || !w || (w != own && w.parentWindow != own) || !self.callbacks.pressed) return;
  const NSPoint screen = [w convertPointToScreen:event.locationInWindow];
  const NSPoint p = [self convertPoint:[own convertPointFromScreen:screen] fromView:nil];
  const auto& l = self.look;
  const CGFloat s = [self scale];
  int pane = -1;
  if (!l.first.IsEmpty() && NSPointInRect(p, Points(l.first, s))) pane = 0;
  else if (!l.second.IsEmpty() && NSPointInRect(p, Points(l.second, s))) pane = 1;
  if (pane < 0 || pane == l.focused) return;
  __weak VeyraSplitBackdropView* weak = self;
  dispatch_async(dispatch_get_main_queue(), ^{
    VeyraSplitBackdropView* view = weak;
    if (view && !view.hidden && view.callbacks.pressed) view.callbacks.pressed(pane);
  });
}

- (void)mouseDragged:(NSEvent*)event {
  if (!self.dragging) return;
  const NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
  const CGFloat pos = (self.look.vertical ? p.y : p.x) - self.grabOffset;
  self.lastPos = static_cast<int>(std::lround(pos * [self scale]));
  if (self.callbacks.drag) self.callbacks.drag(self.lastPos, false);
}

- (void)mouseUp:(NSEvent*)event {
  if (!self.dragging) return;
  self.dragging = NO;
  if (self.callbacks.drag) self.callbacks.drag(self.lastPos, true);
  [self setNeedsDisplay:YES];
}

- (void)drawRect:(NSRect)dirty {
  const auto& l = self.look;
  const CGFloat s = [self scale];
  [Color(l.background, 1) setFill];
  NSRectFill(dirty);
  // The focused pane's ring.
  const CefRect* pane = l.focused == 0 ? &l.first : l.focused == 1 ? &l.second : nullptr;
  if (pane && pane->width > 0 && pane->height > 0 && l.ring_px > 0) {
    const CGFloat r = l.ring_px / s;
    const NSRect p = Points(*pane, s);
    NSBezierPath* ring = [NSBezierPath bezierPathWithRect:NSInsetRect(p, -r / 2, -r / 2)];
    ring.lineWidth = r;
    [Color(l.accent, 0.85) setStroke];
    [ring stroke];
  }
  // The divider's handle.
  if (l.divider.width > 0 && l.divider.height > 0 && l.drop.IsEmpty()) {
    const NSRect d = Points(l.divider, s);
    const CGFloat thick = 4;
    const CGFloat len = 32;
    const NSRect bar = l.vertical ? NSMakeRect(NSMidX(d) - len / 2, NSMidY(d) - thick / 2, len, thick)
                                  : NSMakeRect(NSMidX(d) - thick / 2, NSMidY(d) - len / 2, thick, len);
    [(self.hover || self.dragging ? Color(l.accent, 1) : Color(l.grip)) setFill];
    [[NSBezierPath bezierPathWithRoundedRect:bar xRadius:thick / 2 yRadius:thick / 2] fill];
  }
  // A tab dragged from the tab list: where it would go.
  if (!l.drop.IsEmpty()) {
    const NSRect r = NSInsetRect(Points(l.drop, s), 0.75, 0.75);
    NSBezierPath* card = [NSBezierPath bezierPathWithRoundedRect:r xRadius:12 yRadius:12];
    [Color(l.accent, 0.14) setFill];
    [card fill];
    card.lineWidth = 1.5;
    [Color(l.accent, 0.7) setStroke];
    [card stroke];
  }
}

@end

namespace veyra::platform {
namespace {

class SplitBackdropMac : public SplitBackdrop {
 public:
  SplitBackdropMac(NSView* container, VeyraSplitBackdropView* view) : container_(container), view_(view) {}
  ~SplitBackdropMac() override {
    StopWatchingPresses();
    [view_ removeFromSuperview];
  }

  void Show(const Look& look) override {
    NSView* container = container_;
    if (!container) return;
    const bool vertical_changed = view_.look.vertical != look.vertical;
    const CefRect old_divider = view_.look.divider;
    view_.look = look;
    if (view_.superview != container) {
      [container addSubview:view_ positioned:NSWindowBelow relativeTo:nil];
    } else if (container.subviews.firstObject != view_) {
      // At the back: tab pages (Alloy style) and overlays lie above it.
      [container addSubview:view_ positioned:NSWindowBelow relativeTo:container.subviews.firstObject];
    }
    if (!NSEqualRects(view_.frame, container.bounds)) [view_ setFrame:container.bounds];
    if (view_.hidden) [view_ setHidden:NO];
    WatchPresses();
    if (vertical_changed || old_divider != look.divider) [view_.window invalidateCursorRectsForView:view_];
    [view_ setNeedsDisplay:YES];
  }

  void Hide() override {
    view_.dragging = NO;
    StopWatchingPresses();
    if (!view_.hidden) [view_ setHidden:YES];
  }

  bool IsVisible() const override { return view_.superview && !view_.hidden; }
  bool IsDragging() const override { return view_.dragging; }

 private:
  // While the split view shows: presses in the window (its pages included) go by the backdrop first. No
  // monitor otherwise (nothing runs while no split view shows).
  void WatchPresses() {
    if (monitor_) return;
    __weak VeyraSplitBackdropView* weak = view_;
    monitor_ = [NSEvent
        addLocalMonitorForEventsMatchingMask:NSEventMaskLeftMouseDown | NSEventMaskRightMouseDown | NSEventMaskOtherMouseDown
                                     handler:^NSEvent*(NSEvent* event) {
                                       [weak pressFrom:event];
                                       return event;
                                     }];
  }
  void StopWatchingPresses() {
    if (!monitor_) return;
    [NSEvent removeMonitor:monitor_];
    monitor_ = nil;
  }

  NSView* __weak container_;
  VeyraSplitBackdropView* __strong view_;
  id __strong monitor_ = nil;
};

}  // namespace

// static
std::unique_ptr<SplitBackdrop> SplitBackdrop::Create(const TabContainer& container, Callbacks callbacks) {
  NSView* parent = (__bridge NSView*)container.handle();
  if (!parent) return nullptr;
  VeyraSplitBackdropView* view = [[VeyraSplitBackdropView alloc] initWithFrame:parent.bounds];
  view.callbacks = std::move(callbacks);
  view.hidden = YES;
  [parent addSubview:view positioned:NSWindowBelow relativeTo:nil];
  return std::make_unique<SplitBackdropMac>(parent, view);
}

}  // namespace veyra::platform
