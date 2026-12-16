// macOS tab hosting (ADR-0002): the container is an NSView placed over the
// tab area of the CEF Views window, above its content view (a sibling in the
// window's frame view, see Create); every tab browser is
// created inside it (CefWindowInfo::SetAsChild with the container view) and
// CEF adds its own host view as a subview. Only the active tab's view is
// shown.
//
// Chrome-style tabs (opt-in with --veyra-chrome-tabs, ChromeTabsChosen; ADR-0002 "macOS"): CEF creates Alloy-style
// browsers whenever a parent view is given (cef_types_mac.h,
// cef_window_info_t::runtime_style), so a Chrome-style tab is its own
// frameless Chrome-style CefWindow (app/core/tab_browser.h), a Views child
// widget of the browser window: an NSWindow child window, which AppKit moves
// with its parent and Views keeps above it. This file registers those
// windows with their container (AdoptTabWindow) and keeps the shown one
// exactly over the container (PlaceOwnWindow): on SetTabWindowVisible, a
// container move, and when the window comes back from the Dock or changes
// full screen. Their handle (the browser's GetWindowHandle()) is the tab
// window's content view. The container stays as the background of the tab
// area. Alloy-style tabs (the default) are hosted as below.
//
// Differences from Windows (tab_host_win.cc), Alloy-style tabs:
// - Geometry: the window code works in client-relative pixels (PLT-007);
//   AppKit works in points, so values are divided by the window's backing
//   scale factor, and y is flipped where a superview is not flipped.
// - Closing one tab removes its host view from the container: CEF destroys
//   the browser when that view goes away (then OnBeforeClose).
// - Handles passed in for tab windows are matched against the subviews of
//   the live containers before use, so a handle of a view that is already
//   gone is ignored (Windows checks IsWindow()).
// - Moving a live tab to another window (TAB-002) is not implemented: moved
//   tabs are reopened by URL there.
// - Input: the pages' views live outside Chromium's Views content view, and
//   Views does not know about them. Three things keep real clicks and typing
//   working (checked by --veyra-mac-input-test, app/core/
//   mac_input_selftest.cc): the pages' own mouse-event filter gets a second
//   opinion (KeepPageMouseEventsInTabs), FocusNativeWindow hands the keys
//   back to Views the way Views expects, and a page keeps the keys when the
//   window becomes key again (TabContainerMac::WatchKeyStatus).

#include "app/platform/tab_host.h"
#include "app/platform/split_host.h"

#include "include/cef_command_line.h"
#include "veyra_build_config.h"
#include "include/views/cef_box_layout.h"
#include "include/views/cef_fill_layout.h"

#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
#import <objc/message.h>
#import <objc/runtime.h>

#include <cmath>
#include <vector>

#include "include/base/cef_logging.h"

@interface VeyraTabContainerView : NSView
// The page view (inside this container) that had the keys when the window
// last lost key status; see TabContainerMac::WatchKeyStatus.
@property(weak) NSView* pageWithKeys;
@end

@implementation VeyraTabContainerView
- (BOOL)isFlipped {
  return YES;  // Tabs sit at the top-left, like the window code expects.
}
@end

namespace veyra::platform {
namespace {

// Live containers (weak: a container goes away with its window).
NSHashTable<NSView*>* Containers() {
  static NSHashTable<NSView*>* table = [NSHashTable weakObjectsHashTable];
  return table;
}

NSView* ViewOf(CefWindowHandle handle) {
  return (__bridge NSView*)handle;
}

bool InTabContainer(NSView* view) {
  for (NSView* v = view.superview; v; v = v.superview) {
    if ([Containers() containsObject:v]) return true;
  }
  return false;
}

// --- Own tab windows (Chrome-style tabs, see the top of this file).

struct OwnTabWindow {
  NSView* __weak container = nil;  // Kept over this container.
  NSWindow* __weak window = nil;
  CefRefPtr<CefWindow> cef;
  bool shown = false;  // What Veyra wants (SetTabWindowVisible).
  int page_offset = 0;  // DIP of the page hidden left of the window (under the panel).
  bool had_keys = false;  // The page had the keys when another window took them (WatchKeyWindows).
  bool page_fullscreen = false;  // Chromium believes the window is in full screen (KeepTabWindowsOutOfFullScreen).
  // WS-001 split view (SetTabWindowRect): over this part of the container (pixels) instead of all of it.
  bool in_pane = false;
  CefRect pane_px;
  int bottom_radius_px = 0;  // WS-001 link preview: its page's rounded bottom corners (SetTabWindowBottomRadius).
  id __strong observer = nil;  // NSWindowDidChangeOcclusionStateNotification.
};

std::vector<OwnTabWindow>& OwnWindows() {
  static std::vector<OwnTabWindow>* windows = new std::vector<OwnTabWindow>();
  return *windows;
}

void PlaceOwnWindow(const OwnTabWindow& o);

// Keeps an own tab window as Veyra set it when something else orders it in or
// out. Chromium shows a background tab's hidden window itself when that tab
// asks for a permission (its bubble is a child of the tab window), and it
// does so with AppKit calls that do not attach it to the browser window: the
// page appeared over the active one, detached (did not follow the window).
// A hidden tab's window is hidden again (its bubble waits, Views shows it
// with the window when the tab is chosen); a shown one is attached again.
void ReconcileOwnWindow(OwnTabWindow& o) {
  NSWindow* w = o.window;
  NSView* container = o.container;
  NSWindow* parent = container.window;
  if (!w || !parent || !o.cef || o.cef->IsClosed()) return;
  if (!o.shown) {
    if (w.visible) o.cef->Hide();
    return;
  }
  if (w.visible && w.parentWindow != parent && parent.visible) {
    [parent addChildWindow:w ordered:NSWindowAbove];
    PlaceOwnWindow(o);
  }
}

OwnTabWindow* OwnWindowOf(NSWindow* window) {
  if (!window) return nullptr;
  for (OwnTabWindow& o : OwnWindows()) {
    if (o.window == window) return &o;
  }
  return nullptr;
}

// The own tab window whose content view is |handle| (a browser's
// GetWindowHandle()); compares pointers only, so a stale handle is safe.
OwnTabWindow* OwnWindowFor(CefWindowHandle handle) {
  if (!handle) return nullptr;
  for (OwnTabWindow& o : OwnWindows()) {
    NSWindow* w = o.window;
    if (w && (__bridge void*)w.contentView == handle) return &o;
  }
  return nullptr;
}

bool IsOwnTabWindow(NSWindow* window) { return OwnWindowOf(window) != nullptr; }

bool HasOwnTabWindows(NSWindow* parent) {
  for (const OwnTabWindow& o : OwnWindows()) {
    NSWindow* w = o.window;
    if (w && w.parentWindow == parent) return true;
  }
  return false;
}

// The container's frame in Cocoa screen coordinates.
NSRect ContainerScreenFrame(NSView* container) {
  NSWindow* w = container.window;
  if (!w) return NSZeroRect;
  return [w convertRectToScreen:[container convertRect:container.bounds toView:nil]];
}

// WS-001: the part |px| (pixels, top-left origin, clipped to the container) of
// the (flipped) container in Cocoa screen coordinates.
NSRect ContainerPartScreenFrame(NSView* container, const CefRect& px) {
  NSWindow* w = container.window;
  if (!w) return NSZeroRect;
  const CGFloat s = w.backingScaleFactor > 0 ? w.backingScaleFactor : 1;
  const NSRect part = NSIntersectionRect(NSMakeRect(px.x / s, px.y / s, px.width / s, px.height / s), container.bounds);
  if (NSIsEmptyRect(part)) return NSZeroRect;
  return [w convertRectToScreen:[container convertRect:part toView:nil]];
}

// Cocoa screen rect -> CEF screen DIP (top-left origin of the primary
// display; app/platform/mac/popup_window_mac.mm).
CefRect CefScreenRect(NSRect r) {
  const CGFloat top = NSMaxY(NSScreen.screens.firstObject.frame);
  return CefRect(static_cast<int>(std::lround(NSMinX(r))), static_cast<int>(std::lround(top - NSMaxY(r))),
                 static_cast<int>(std::lround(NSWidth(r))), static_cast<int>(std::lround(NSHeight(r))));
}

// The corner radius AppKit gives |window| (16 pt for Veyra's window on
// macOS 26; private, so read where it exists), 0 in full screen.
CGFloat WindowCornerRadius(NSWindow* window) {
  if (!window || (window.styleMask & NSWindowStyleMaskFullScreen)) return 0;
  SEL sel = NSSelectorFromString(@"_cornerRadius");
  if ([window respondsToSelector:sel]) {
    const CGFloat r = reinterpret_cast<CGFloat (*)(id, SEL)>(objc_msgSend)(window, sel);
    if (r >= 0 && r < 64) return r;
  }
  return 16;
}

// A tab window reaching a corner of its parent window gets that corner's
// rounding (the parent's own page area was clipped by it; a child window is
// not): the content view's layer is masked, the window is not opaque.
void UpdateCorners(NSWindow* w) {
  NSWindow* parent = w.parentWindow;
  CALayer* layer = w.contentView.layer;
  if (!parent || !layer) return;
  const CGFloat radius = WindowCornerRadius(parent);
  const NSRect f = w.frame;
  const NSRect p = parent.frame;
  const bool left = std::fabs(NSMinX(f) - NSMinX(p)) < 1;
  const bool right = std::fabs(NSMaxX(f) - NSMaxX(p)) < 1;
  const bool bottom = std::fabs(NSMinY(f) - NSMinY(p)) < 1;
  const bool top = std::fabs(NSMaxY(f) - NSMaxY(p)) < 1;
  CACornerMask mask = 0;  // The content view is not flipped: MinY is the bottom.
  if (left && bottom) mask |= kCALayerMinXMinYCorner;
  if (right && bottom) mask |= kCALayerMaxXMinYCorner;
  if (left && top) mask |= kCALayerMinXMaxYCorner;
  if (right && top) mask |= kCALayerMaxXMaxYCorner;
  const CGFloat want = mask ? radius : 0;
  if (layer.cornerRadius == want && layer.maskedCorners == mask) return;
  layer.cornerRadius = want;
  layer.cornerCurve = kCACornerCurveContinuous;
  layer.maskedCorners = mask ? mask : (kCALayerMinXMinYCorner | kCALayerMaxXMinYCorner);
  layer.masksToBounds = want > 0;
}

// WS-001: rounds the bottom corners of |view|'s layer by |radius| points.
void ApplyBottomRadius(NSView* view, CGFloat radius) {
  if (!view) return;
  view.wantsLayer = YES;
  CALayer* layer = view.layer;
  if (!layer) return;
  const CACornerMask bottom = view.isFlipped ? (kCALayerMinXMaxYCorner | kCALayerMaxXMaxYCorner)
                                             : (kCALayerMinXMinYCorner | kCALayerMaxXMinYCorner);
  if (layer.cornerRadius == radius && layer.maskedCorners == bottom) return;
  layer.cornerRadius = radius;
  layer.cornerCurve = kCACornerCurveContinuous;
  layer.maskedCorners = bottom;
  layer.masksToBounds = radius > 0;
}

// Moves the own tab window |o| exactly over its container.
void PlaceOwnWindow(const OwnTabWindow& o) {
  NSView* container = o.container;
  NSWindow* w = o.window;
  if (!container || !w || !container.window || !o.cef) return;
  const NSRect target = o.in_pane ? ContainerPartScreenFrame(container, o.pane_px) : ContainerScreenFrame(container);
  if (NSIsEmptyRect(target)) return;
  if (!NSEqualRects(w.frame, target)) o.cef->SetBounds(CefScreenRect(target));
  UpdateCorners(w);
  if (o.bottom_radius_px > 0) {
    const CGFloat s = container.window.backingScaleFactor > 0 ? container.window.backingScaleFactor : 1;
    ApplyBottomRadius(w.contentView, o.bottom_radius_px / s);
  }
}

// Shows a hidden own tab window without making it key (CefWindow::Show()
// activates: a tab chosen in the sidebar took the keys from the sidebar, e.g.
// from the field of a tab being renamed). Ordered in as AppKit does for a
// window made visible from outside Views, which Views follows
// (NativeWidgetNSWindowBridge::OnVisibilityChanged); the caller gives the
// page the keys when it should (VeyraWindow::FocusActiveTab, FocusTabWindow).
void ShowOwnWindowInactive(const OwnTabWindow& o) {
  NSView* container = o.container;
  NSWindow* parent = container.window;
  NSWindow* w = o.window;
  if (!parent || !w) return;
  if (!parent.visible || parent.miniaturized) {
    o.cef->Show();  // Views attaches it when the parent shows again.
    return;
  }
  [w orderWindow:NSWindowAbove relativeTo:parent.windowNumber];
  if (w.parentWindow != parent) [parent addChildWindow:w ordered:NSWindowAbove];
}

// The keys go back to the page. A browser window's page lives in its own tab
// window; when a window outside the family (another Veyra window, a dialog)
// gives up the keys, AppKit often makes the browser window key, not the tab
// window that had them, and the keys went to the sidebar. Views restores its
// focus inside one window only, so the family does it here: the browser
// window becoming key from outside its family, not by a click into it, hands
// the keys to the shown tab window that had them last.
NSWindow* __weak g_last_key_window = nil;

void WatchKeyWindows() {
  static bool watching = false;
  if (watching) return;
  watching = true;
  [[NSNotificationCenter defaultCenter]
      addObserverForName:NSWindowDidBecomeKeyNotification
                  object:nil
                   queue:nil
              usingBlock:^(NSNotification* note) {
                NSWindow* now = note.object;
                NSWindow* before = g_last_key_window;
                g_last_key_window = now;
                if (OwnTabWindow* own = OwnWindowOf(now)) {
                  own->had_keys = true;
                  return;
                }
                const OwnTabWindow* before_own = OwnWindowOf(before);
                NSView* before_container = before_own ? before_own->container : nil;
                const bool from_family = before && (before == now || before.parentWindow == now ||
                                                    (before_own && before_container.window == now));
                NSEvent* event = NSApp.currentEvent;
                const NSEventType type = event ? event.type : NSEventTypeApplicationDefined;
                const bool by_click = event && event.window == now &&
                                      (type == NSEventTypeLeftMouseDown || type == NSEventTypeRightMouseDown ||
                                       type == NSEventTypeOtherMouseDown);
                for (OwnTabWindow& o : OwnWindows()) {
                  NSView* container = o.container;
                  NSWindow* w = o.window;
                  if (!w || container.window != now || !o.had_keys) continue;
                  o.had_keys = false;
                  if (from_family || by_click || !o.shown || !w.visible) continue;
                  NSWindow* __weak weak_tab = w;
                  NSWindow* __weak weak_parent = now;
                  dispatch_async(dispatch_get_main_queue(), ^{
                    NSWindow* tab = weak_tab;
                    NSWindow* parent = weak_parent;
                    const OwnTabWindow* still = OwnWindowOf(tab);
                    if (still && still->shown && tab.visible && parent.keyWindow) [tab makeKeyWindow];
                  });
                }
              }];
}

void PlaceShownOwnWindows(NSView* container) {
  for (const OwnTabWindow& o : OwnWindows()) {
    NSWindow* w = o.window;
    if (o.container == container && w.visible) PlaceOwnWindow(o);
  }
}

// --- Mouse events of the pages.
//
// The containers sit next to the window's content view (Chromium's
// BridgedContentView), not inside it. AppKit delivers a press to the view
// its frame view hit-tests, the page's RenderWidgetHostViewCocoa; but that
// view checks the event again in -shouldIgnoreMouseEvent: with
// -[window.contentView hitTest:] and drops every press, release and move
// for which the content view does not name it or one of its subviews. The
// content view answers for the Views root view over the tab area, so every
// click into a page was dropped (scroll events have no such check, and CDP
// input does not go through the view at all). Replacing the content view's
// -hitTest: instead sent AppKit's own responder forwarding (cursorUpdate:)
// round in circles.
//
// So the check gets a second opinion for page views inside a tab container
// only: an event Chromium would drop is kept when the frame view (the hit
// test AppKit itself routes by) lands on this page view before any other
// page view. Mouse moves of an inactive window stay ignored, as Chromium
// does. Every other page view (the sidebar's, popups, other windows) keeps
// Chromium's answer unchanged.

using ShouldIgnoreImp = BOOL (*)(id, SEL, NSEvent*);
ShouldIgnoreImp g_should_ignore_mouse_event = nullptr;
Class g_page_view_class = nil;

BOOL TabAwareShouldIgnoreMouseEvent(id self, SEL cmd, NSEvent* event) {
  if (!g_should_ignore_mouse_event(self, cmd, event)) return NO;
  NSView* view = self;
  NSWindow* w = view.window;
  // A page in a tab's own window: Chromium drops mouse moves unless that
  // window is key or main, and it is neither while the sidebar has the keys
  // (a child window never becomes main), so hovering the page did nothing.
  // The browser window being the active one is what counts.
  if (w && event.type == NSEventTypeMouseMoved && IsOwnTabWindow(w)) {
    NSWindow* parent = w.parentWindow;
    if (!parent || !(parent.keyWindow || parent.mainWindow)) return YES;
    // Chromium's other check, unchanged: the move is over this page view.
    NSView* content = w.contentView;
    NSView* hit = [content hitTest:[content.superview convertPoint:event.locationInWindow fromView:nil]];
    for (NSView* v = hit; v; v = v.superview) {
      if (v == view) return NO;
    }
    return YES;
  }
  if (!w || !InTabContainer(view)) return YES;
  if (event.type == NSEventTypeMouseMoved && !w.keyWindow && !w.mainWindow) return YES;
  // -hitTest: takes the point in the receiver's superview's coordinates:
  // window coordinates for the frame view (it has no superview).
  NSView* root = w.contentView.superview ?: w.contentView;
  NSPoint point = event.locationInWindow;
  if (root.superview) point = [root.superview convertPoint:point fromView:nil];
  NSView* hit = [root hitTest:point];
  for (NSView* v = hit; v; v = v.superview) {
    if (v == view) return NO;
    if ([v isKindOfClass:g_page_view_class]) return YES;  // Another page in front.
  }
  return YES;
}

void KeepPageMouseEventsInTabs() {
  if (g_should_ignore_mouse_event) return;
  Class cls = NSClassFromString(@"RenderWidgetHostViewCocoa");
  Method method = cls ? class_getInstanceMethod(cls, NSSelectorFromString(@"shouldIgnoreMouseEvent:")) : nullptr;
  if (!method) {
    // A CEF update renamed it: pages in tabs then miss clicks again
    // (--veyra-mac-input-test fails).
    LOG(ERROR) << "RenderWidgetHostViewCocoa -shouldIgnoreMouseEvent: not found: clicks in tabs will not work";
    return;
  }
  g_page_view_class = cls;
  g_should_ignore_mouse_event = reinterpret_cast<ShouldIgnoreImp>(
      method_setImplementation(method, reinterpret_cast<IMP>(&TabAwareShouldIgnoreMouseEvent)));
}


// --- A page's full screen.
//
// With Chrome style Chromium makes the browser's own window full screen when
// the page asks (cef_display_handler.h OnFullscreenModeChange): here the tab
// window, a child window, which AppKit does not take to full screen. Chromium
// then gave the page's full screen up at once. Veyra takes its browser window
// to full screen itself (VeyraWindow::EnterPageFullscreen, as for Alloy tabs:
// the panel hides, the tab area and its tab window cover the window), so a tab
// window answers -toggleFullScreen: with AppKit's delegate calls and stays
// where it is: Chromium sees the transition it asked for (its full screen
// controller, components/remote_cocoa/app_shim/views_nswindow_delegate.mm) and
// the page stays in full screen until it, Esc or Veyra ends it. Every other
// window keeps AppKit's -toggleFullScreen:.
using ToggleFullScreenImp = void (*)(id, SEL, id);
std::vector<std::pair<Class, ToggleFullScreenImp>>& ToggleFullScreenOriginals() {
  static auto* originals = new std::vector<std::pair<Class, ToggleFullScreenImp>>();
  return *originals;
}

void FakeFullScreenTransition(NSWindow* window, bool enter) {
  id<NSWindowDelegate> delegate = window.delegate;
  NSNotification* will = [NSNotification
      notificationWithName:enter ? NSWindowWillEnterFullScreenNotification : NSWindowWillExitFullScreenNotification
                    object:window];
  if (enter && [delegate respondsToSelector:@selector(windowWillEnterFullScreen:)]) {
    [delegate windowWillEnterFullScreen:will];
  } else if (!enter && [delegate respondsToSelector:@selector(windowWillExitFullScreen:)]) {
    [delegate windowWillExitFullScreen:will];
  }
  // The end of the transition comes later, as from AppKit.
  NSWindow* __weak weak = window;
  dispatch_async(dispatch_get_main_queue(), ^{
    NSWindow* w = weak;
    const OwnTabWindow* o = OwnWindowOf(w);
    if (!o || o->page_fullscreen != enter) return;  // Turned around meanwhile.
    id<NSWindowDelegate> d = w.delegate;
    NSNotification* did = [NSNotification
        notificationWithName:enter ? NSWindowDidEnterFullScreenNotification : NSWindowDidExitFullScreenNotification
                      object:w];
    if (enter && [d respondsToSelector:@selector(windowDidEnterFullScreen:)]) {
      [d windowDidEnterFullScreen:did];
    } else if (!enter && [d respondsToSelector:@selector(windowDidExitFullScreen:)]) {
      [d windowDidExitFullScreen:did];
    }
  });
}

void TabAwareToggleFullScreen(id self, SEL cmd, id sender) {
  if (OwnTabWindow* o = OwnWindowOf(self)) {
    o->page_fullscreen = !o->page_fullscreen;
    FakeFullScreenTransition(self, o->page_fullscreen);
    return;
  }
  for (Class c = object_getClass(self); c; c = class_getSuperclass(c)) {
    for (const auto& [cls, original] : ToggleFullScreenOriginals()) {
      if (cls == c) return original(self, cmd, sender);
    }
  }
}

void KeepTabWindowsOutOfFullScreen(NSWindow* window) {
  Class cls = object_getClass(window);
  for (const auto& [installed, original] : ToggleFullScreenOriginals()) {
    if (installed == cls) return;
  }
  const SEL sel = @selector(toggleFullScreen:);
  Method method = class_getInstanceMethod(cls, sel);
  if (!method) return;
  // An override in this class only (the class may inherit NSWindow's).
  ToggleFullScreenImp original = reinterpret_cast<ToggleFullScreenImp>(method_getImplementation(method));
  if (!class_addMethod(cls, sel, reinterpret_cast<IMP>(&TabAwareToggleFullScreen), method_getTypeEncoding(method))) {
    original = reinterpret_cast<ToggleFullScreenImp>(
        method_setImplementation(method, reinterpret_cast<IMP>(&TabAwareToggleFullScreen)));
  }
  ToggleFullScreenOriginals().emplace_back(cls, original);
}

// True if |responder| is a view inside |content| (not |content| itself).
bool IsViewInside(NSResponder* responder, NSView* content) {
  return [responder isKindOfClass:[NSView class]] && responder != content &&
         [(NSView*)responder isDescendantOf:content];
}

// The tab browser view |handle| if it is a direct subview of a live
// container, else nil. Compares pointers only, so a stale handle is safe.
NSView* FindTabView(CefWindowHandle handle) {
  if (!handle) return nil;
  for (NSView* container in Containers()) {
    for (NSView* child in container.subviews) {
      if ((__bridge void*)child == handle) return child;
    }
  }
  return nil;
}

CGFloat ScaleOf(NSView* view) {
  NSWindow* window = view.window;
  const CGFloat scale = window ? window.backingScaleFactor
                               : NSScreen.mainScreen.backingScaleFactor;
  return scale > 0 ? scale : 1;
}

CefSize PixelSize(NSView* view) {
  const CGFloat s = ScaleOf(view);
  const NSSize size = view.bounds.size;
  return CefSize(static_cast<int>(std::lround(size.width * s)),
                 static_cast<int>(std::lround(size.height * s)));
}

// |px| (pixels, top-left origin, relative to |parent|) as a frame in
// |parent|'s coordinates.
NSRect FrameInParent(NSView* parent, const CefRect& px, CGFloat scale) {
  NSRect r = NSMakeRect(px.x / scale, px.y / scale, px.width / scale, px.height / scale);
  if (parent && !parent.isFlipped) r.origin.y = NSHeight(parent.bounds) - NSMaxY(r);
  return r;
}

class TabContainerMac : public TabContainer {
 public:
  explicit TabContainerMac(VeyraTabContainerView* view) : view_(view) {
    [Containers() addObject:view_];
    WatchKeyStatus();
    WatchWindowState();
  }
  ~TabContainerMac() override {
    for (id observer in observers_) [[NSNotificationCenter defaultCenter] removeObserver:observer];
    [Containers() removeObject:view_];
    [view_ removeFromSuperview];
  }

  CefWindowHandle handle() const override { return (__bridge void*)view_; }

  void SetBounds(const CefRect& client_px) override {
    NSView* parent = view_.superview;
    if (!parent) return;
    [view_ setFrame:FrameInParent(parent, client_px, ScaleOf(view_))];
    PlaceShownOwnWindows(view_);
  }

  CefSize size() const override { return PixelSize(view_); }

  bool Contains(CefWindowHandle browser_window) const override {
    if (!browser_window) return false;
    // Tab views are direct subviews (CEF's host view); compare pointers
    // before touching the object.
    for (NSView* child in view_.subviews) {
      if ((__bridge void*)child == browser_window) return true;
    }
    const OwnTabWindow* own = OwnWindowFor(browser_window);
    return own && own->container == view_;
  }

 private:
  // The own tab windows follow the container where AppKit does not move them
  // with the parent: back from the Dock (AppKit/Views put a child window at a
  // place of its own then; spike), and into or out of full screen (no layout
  // change may follow when the tab area keeps its size).
  void WatchWindowState() {
    NSWindow* window = view_.window;
    if (!window) return;
    NSNotificationCenter* center = [NSNotificationCenter defaultCenter];
    VeyraTabContainerView* __weak weak = view_;
    for (NSNotificationName name in @[
           NSWindowDidDeminiaturizeNotification, NSWindowDidEnterFullScreenNotification,
           NSWindowDidExitFullScreenNotification, NSWindowDidChangeScreenNotification
         ]) {
      [observers_ addObject:[center addObserverForName:name
                                               object:window
                                                queue:nil
                                           usingBlock:^(NSNotification*) {
                                             if (VeyraTabContainerView* c = weak) PlaceShownOwnWindows(c);
                                           }]];
    }
  }

  // A page that had the keys keeps them across a change of key window (the
  // user went to another window or app and came back). When the window
  // becomes key again, Views restores the focus it stored, which is still
  // the sidebar's page: Views never saw the keys go to a tab's view (outside
  // its content view), so it would hand them to the sidebar. This observer
  // is registered after the window's own delegate (Views), so it runs after
  // that restore and gives the keys back to the page. A click that made the
  // window key is handled afterwards and still moves them where it lands.
  void WatchKeyStatus() {
    NSWindow* window = view_.window;
    if (!window) return;
    NSNotificationCenter* center = [NSNotificationCenter defaultCenter];
    VeyraTabContainerView* __weak weak = view_;
    id resign_key_observer = [center addObserverForName:NSWindowDidResignKeyNotification
                                               object:window
                                                queue:nil
                                           usingBlock:^(NSNotification*) {
                                             VeyraTabContainerView* c = weak;
                                             NSResponder* r = c.window.firstResponder;
                                             const bool page = [r isKindOfClass:[NSView class]] &&
                                                               [(NSView*)r isDescendantOf:c];
                                             c.pageWithKeys = page ? (NSView*)r : nil;
                                           }];
    id become_key_observer = [center addObserverForName:NSWindowDidBecomeKeyNotification
                                               object:window
                                                queue:nil
                                           usingBlock:^(NSNotification*) {
                                             VeyraTabContainerView* c = weak;
                                             NSView* page = c.pageWithKeys;
                                             c.pageWithKeys = nil;
                                             NSWindow* w = c.window;
                                             if (!page || !w || w.firstResponder == page ||
                                                 ![page isDescendantOf:c] || page.hiddenOrHasHiddenAncestor) {
                                               return;
                                             }
                                             [w makeFirstResponder:page];
                                           }];
    [observers_ addObject:resign_key_observer];
    [observers_ addObject:become_key_observer];
  }

  VeyraTabContainerView* __strong view_;
  NSMutableArray* __strong observers_ = [NSMutableArray array];  // Block observers.
};

NSColor* ColorOf(uint32_t argb) {
  return [NSColor colorWithSRGBRed:((argb >> 16) & 0xFF) / 255.0
                             green:((argb >> 8) & 0xFF) / 255.0
                              blue:(argb & 0xFF) / 255.0
                             alpha:1];
}

constexpr CGFloat kOverlayCornerRadius = 10;

// The page overlay (tab_host.h PageOverlay): an outer view that draws the
// shadow (so it must not clip) and, filling it, an inner flipped view with
// rounded corners that clips the browser's page view to them and draws the
// 1 px border on top. The inner view is a container of its own
// (TabContainerMac): registered with the live containers, so the page view
// inside gets the same mouse-event second opinion as tab pages
// (KeepPageMouseEventsInTabs: a click on the bar lands on the bar's page,
// never on the tab page under it, and the tab page does not get it too),
// and with its own key status watch (the bar keeps the keys when the window
// becomes key again).
class PageOverlayMac : public PageOverlay {
 public:
  PageOverlayMac(NSView* outer, VeyraTabContainerView* inner)
      : outer_(outer), inner_(inner), container_(std::make_unique<TabContainerMac>(inner)) {}
  ~PageOverlayMac() override {
    container_.reset();  // Removes the inner view: CEF then closes the browser.
    [outer_ removeFromSuperview];
  }

  void ConfigureBrowser(CefWindowInfo& info) override {
    const NSSize size = inner_.bounds.size;  // Points, like ConfigureTabWindow.
    info.SetAsChild((__bridge void*)inner_,
                    CefRect(0, 0, static_cast<int>(std::lround(size.width)),
                            static_cast<int>(std::lround(size.height))));
  }

  void SetBounds(const CefRect& client_px) override {
    NSView* parent = outer_.superview;
    if (!parent) return;
    [outer_ setFrame:FrameInParent(parent, client_px, ScaleOf(outer_))];
    const NSRect bounds = outer_.bounds;
    [inner_ setFrame:bounds];
    for (NSView* child in inner_.subviews) [child setFrame:inner_.bounds];
    CGPathRef path = CGPathCreateWithRoundedRect(NSRectToCGRect(bounds), kOverlayCornerRadius,
                                                 kOverlayCornerRadius, nullptr);
    outer_.layer.shadowPath = path;
    CGPathRelease(path);
  }

  void SetVisible(bool visible) override {
    if (outer_.hidden != !visible) [outer_ setHidden:!visible];
  }

  bool IsVisible() const override { return outer_.window && !outer_.hiddenOrHasHiddenAncestor; }

  void SetStyle(uint32_t border_argb, uint32_t background_argb, bool dark) override {
    inner_.layer.borderColor = ColorOf(border_argb).CGColor;
    inner_.layer.backgroundColor = ColorOf(background_argb).CGColor;
    outer_.layer.shadowOpacity = dark ? 0.5f : 0.2f;
  }

  bool HasKeyboardFocus() const override {
    NSResponder* r = inner_.window.firstResponder;
    return [r isKindOfClass:[NSView class]] && [(NSView*)r isDescendantOf:inner_];
  }

  CefWindowHandle handle() const override { return (__bridge void*)inner_; }

 private:
  NSView* __strong outer_;
  VeyraTabContainerView* __strong inner_;
  std::unique_ptr<TabContainerMac> container_;
};

}  // namespace

// static
std::unique_ptr<TabContainer> TabContainer::Create(CefWindowHandle top_level) {
  NSView* content = ViewOf(top_level);
  if (!content) return nullptr;
  VeyraTabContainerView* view = [[VeyraTabContainerView alloc] initWithFrame:NSZeroRect];
  view.autoresizingMask = NSViewNotSizable;  // The window code sets the bounds.
  // The dark theme's --bg (#111016, ui/src/styles/tokens.css): visible only
  // before the first tab paints.
  view.wantsLayer = YES;
  view.layer.backgroundColor =
      [NSColor colorWithSRGBRed:0x11 / 255.0 green:0x10 / 255.0 blue:0x16 / 255.0 alpha:1].CGColor;
  // A sibling right above the Views content view (in the window's frame
  // view, still below the titlebar with the traffic lights), not a child of
  // it: Chromium's BridgedContentView answers -hitTest: itself for every
  // point that is not one of its own hosted views, so mouse presses on a
  // page inside it went to Views and never reached the page. The frameless
  // window's content view fills its frame view, so client coordinates are
  // the same in both. The pages' own check of their mouse events needs a
  // second opinion then (KeepPageMouseEventsInTabs).
  NSView* parent = content.superview ?: content;
  [parent addSubview:view
          positioned:NSWindowAbove
          relativeTo:parent == content ? nil : content];
  KeepPageMouseEventsInTabs();
  return std::make_unique<TabContainerMac>(view);
}

// --veyra-chrome-tabs (release builds too): Chrome-style tabs in their own
// windows. Without it macOS tabs stay Alloy style, as up to 0.3.8, until the
// owner has tried them by hand (ADR-0002 "macOS", KNOWN_GAPS #14). Test
// builds: --veyra-alloy-tabs wins.
namespace {
bool ChromeTabsChosen() {
  CefRefPtr<CefCommandLine> command_line = CefCommandLine::GetGlobalCommandLine();
  if (!command_line || !command_line->HasSwitch("veyra-chrome-tabs")) return false;
#if VEYRA_TEST_HOOKS
  if (command_line->HasSwitch("veyra-alloy-tabs")) return false;
#endif
  return true;
}
}  // namespace

bool TabWindowsCanBeChromeStyle() { return ChromeTabsChosen(); }

bool TabsAreOwnWindows() { return ChromeTabsChosen(); }

void AdoptTabWindow(CefWindowHandle container, CefRefPtr<CefWindow> tab_window) {
  NSView* view = ViewOf(container);
  if (!view || ![Containers() containsObject:view] || !tab_window) return;
  NSWindow* w = ViewOf(tab_window->GetWindowHandle()).window;
  if (!w) return;
  auto& all = OwnWindows();
  std::erase_if(all, [](const OwnTabWindow& o) {
    if (o.window != nil) return false;
    if (o.observer) [[NSNotificationCenter defaultCenter] removeObserver:o.observer];
    return true;
  });
  OwnTabWindow entry;
  entry.container = view;
  entry.window = w;
  entry.cef = tab_window;
  // Posted: the change may come in the middle of AppKit's or Views' own
  // ordering of the window.
  NSWindow* __weak weak_window = w;
  entry.observer = [[NSNotificationCenter defaultCenter]
      addObserverForName:NSWindowDidChangeOcclusionStateNotification
                  object:w
                   queue:nil
              usingBlock:^(NSNotification*) {
                dispatch_async(dispatch_get_main_queue(), ^{
                  if (OwnTabWindow* o = OwnWindowOf(weak_window)) ReconcileOwnWindow(*o);
                });
              }];
  all.push_back(std::move(entry));
  // The page area of the browser window, not a window of its own: no shadow
  // over the sidebar, not in the Window menu, rounded where it reaches the
  // window's corners (UpdateCorners). An almost clear background (as Views
  // uses for translucent windows: a fully clear one makes AppKit redraw the
  // window all the time) shows nothing in the rounded-off corners.
  WatchKeyWindows();
  KeepTabWindowsOutOfFullScreen(w);
  w.hasShadow = NO;
  w.excludedFromWindowsMenu = YES;
  w.opaque = NO;
  w.backgroundColor = [[NSColor windowBackgroundColor] colorWithAlphaComponent:0.001];
  KeepPageMouseEventsInTabs();
}

void ForgetTabWindow(CefRefPtr<CefWindow> tab_window) {
  if (!tab_window) return;
  std::erase_if(OwnWindows(), [&](const OwnTabWindow& o) {
    if (o.window != nil && !(o.cef && o.cef->IsSame(tab_window))) return false;
    if (o.observer) [[NSNotificationCenter defaultCenter] removeObserver:o.observer];
    return true;
  });
}

CefRect TabContainerScreenRect(CefWindowHandle container) {
  NSView* view = ViewOf(container);
  if (!view || ![Containers() containsObject:view]) return CefRect();
  return CefScreenRect(ContainerScreenFrame(view));
}

bool TabWindowHasKeys(CefWindowHandle window) {
  NSWindow* parent = ViewOf(window).window;
  if (!parent) return false;
  for (const OwnTabWindow& o : OwnWindows()) {
    NSWindow* w = o.window;
    if (w && w.parentWindow == parent && w.keyWindow) return true;
  }
  return false;
}

int OwnTabWindowCount(CefWindowHandle window) {
  NSWindow* parent = ViewOf(window).window;
  int n = 0;
  for (const OwnTabWindow& o : OwnWindows()) {
    NSView* container = o.container;
    NSWindow* w = o.window;
    if (w && parent && container.window == parent) ++n;
  }
  return n;
}

void FocusTabWindow(CefWindowHandle browser_window) {
  OwnTabWindow* o = OwnWindowFor(browser_window);
  if (!o || !o->cef) return;
  NSWindow* w = o->window;
  NSView* container = o->container;
  NSWindow* parent = container.window;
  // Only within the window that has the keys (it or one of its tab windows):
  // Activate() would otherwise bring Veyra in front of the user's other app.
  NSWindow* key = NSApp.keyWindow;
  if (!NSApp.active || !parent || !(key == parent || key.parentWindow == parent)) return;
  if (w.visible && !w.keyWindow) o->cef->Activate();
}

// static
std::unique_ptr<PageOverlay> PageOverlay::Create(const TabContainer& tabs) {
  NSView* tab_view = ViewOf(tabs.handle());
  NSView* parent = tab_view.superview;
  if (!tab_view || !parent || !tab_view.window) return nullptr;
  NSView* outer = [[NSView alloc] initWithFrame:NSZeroRect];
  outer.autoresizingMask = NSViewNotSizable;  // The window code sets the bounds.
  outer.wantsLayer = YES;
  outer.layer.shadowColor = NSColor.blackColor.CGColor;
  outer.layer.shadowOffset = CGSizeMake(0, -4);  // Downwards (the layer is not flipped).
  outer.layer.shadowRadius = 12;
  outer.layer.shadowOpacity = 0.2f;
  outer.hidden = YES;
  VeyraTabContainerView* inner = [[VeyraTabContainerView alloc] initWithFrame:NSZeroRect];
  inner.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
  inner.wantsLayer = YES;
  inner.layer.cornerRadius = kOverlayCornerRadius;
  inner.layer.cornerCurve = kCACornerCurveContinuous;
  inner.layer.masksToBounds = YES;
  inner.layer.borderWidth = 1;
  [outer addSubview:inner];
  // Right above the tab container (both are siblings of the Views content
  // view in the window's frame view), still below the title bar's views.
  [parent addSubview:outer positioned:NSWindowAbove relativeTo:tab_view];
  KeepPageMouseEventsInTabs();
  return std::make_unique<PageOverlayMac>(outer, inner);
}

void ConfigureTabWindow(CefWindowInfo& info,
                        const TabContainer& container,
                        bool visible) {
  NSView* view = ViewOf(container.handle());
  const CGFloat s = ScaleOf(view);
  const CefSize size = container.size();
  info.SetAsChild(container.handle(),
                  CefRect(0, 0, static_cast<int>(std::lround(size.width / s)),
                          static_cast<int>(std::lround(size.height / s))));
  // SetAsChild shows the view; background tabs are created hidden.
  info.hidden = !visible;
}

void SetTabWindowVisible(CefWindowHandle browser_window,
                         bool visible,
                         const CefSize& size,
                         int x_offset) {
  if (OwnTabWindow* o = OwnWindowFor(browser_window)) {
    NSWindow* w = o->window;
    o->shown = visible;
    if (visible) o->in_pane = false;  // WS-001: over the whole container again.
    if (!visible) {
      if (w.visible) o->cef->Hide();
      return;
    }
    PlaceOwnWindow(*o);
    // Where the panel covers the page's left part (|x_offset| < 0, VT-006
    // auto-hide, a peek over the page), the page keeps its full size and
    // place: the window starts right of the panel (a child window is always
    // drawn over its parent, so it cannot lie under the panel) and the page
    // view inside it starts |x_offset| further left, clipped by the window.
    NSView* container = o->container;
    const int offset = x_offset < 0 ? static_cast<int>(std::lround(-x_offset / ScaleOf(container))) : 0;
    if (offset != o->page_offset) {
      o->page_offset = offset;
      if (offset == 0) {
        o->cef->SetToFillLayout();
      } else {
        CefBoxLayoutSettings settings;
        settings.horizontal = true;
        settings.inside_border_insets.left = -offset;  // The page view starts at x = -offset.
        settings.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
        settings.default_flex = 1;
        o->cef->SetToBoxLayout(settings);
      }
      o->cef->Layout();
    }
    if (!w.visible) ShowOwnWindowInactive(*o);
    return;
  }
  NSView* view = FindTabView(browser_window);
  if (!view) return;
  if (visible) {
    [view setFrame:FrameInParent(view.superview, CefRect(x_offset, 0, size.width, size.height),
                                 ScaleOf(view))];
    if (view.hidden) [view setHidden:NO];
  } else if (!view.hidden) {
    [view setHidden:YES];
  }
}

bool IsTabWindowVisible(CefWindowHandle browser_window) {
  if (OwnTabWindow* o = OwnWindowFor(browser_window)) {
    NSWindow* w = o->window;
    return w.visible && !w.parentWindow.miniaturized;
  }
  NSView* view = FindTabView(browser_window);
  return view && view.window && !view.hiddenOrHasHiddenAncestor;
}

bool IsTabWindowOnTop(CefWindowHandle browser_window) {
  if (!IsTabWindowVisible(browser_window)) return false;
  if (OwnTabWindow* o = OwnWindowFor(browser_window)) {
    // No other shown tab window of the same container in front of it.
    NSWindow* w = o->window;
    for (const OwnTabWindow& other : OwnWindows()) {
      NSWindow* ow = other.window;
      if (ow && ow != w && other.container == o->container && ow.visible && ow.orderedIndex < w.orderedIndex) {
        return false;
      }
    }
    return true;
  }
  NSView* view = FindTabView(browser_window);
  NSArray<NSView*>* siblings = view.superview.subviews;
  const NSUInteger index = [siblings indexOfObjectIdenticalTo:view];
  if (index == NSNotFound) return true;
  for (NSUInteger i = index + 1; i < siblings.count; ++i) {
    if (!siblings[i].hidden) return false;  // A shown view above it.
  }
  return true;
}

CefSize TabWindowSize(CefWindowHandle browser_window) {
  if (OwnTabWindow* o = OwnWindowFor(browser_window)) {
    // The page view: wider than the window by what lies under the panel.
    const CefSize window_px = PixelSize(o->window.contentView);
    NSView* container = o->container;
    const int hidden_px = static_cast<int>(std::lround(o->page_offset * ScaleOf(container)));
    return CefSize(window_px.width + hidden_px, window_px.height);
  }
  NSView* view = FindTabView(browser_window);
  return view ? PixelSize(view) : CefSize();
}

int TabWindowX(CefWindowHandle browser_window) {
  if (OwnTabWindow* o = OwnWindowFor(browser_window)) {
    NSView* container = o->container;
    NSWindow* w = o->window;
    if (!container) return 0;
    const CGFloat dx = NSMinX(w.frame) - NSMinX(ContainerScreenFrame(container)) - o->page_offset;
    return static_cast<int>(std::lround(dx * ScaleOf(container)));
  }
  NSView* view = FindTabView(browser_window);
  return view ? static_cast<int>(std::lround(NSMinX(view.frame) * ScaleOf(view))) : 0;
}

// Not implemented: moved tabs are reopened by URL (TAB-002 gap on macOS).
bool CanReparentTabWindows() { return false; }

bool ReparentTabWindow(CefWindowHandle, const TabContainer&) { return false; }

void DestroyTabWindow(CefWindowHandle browser_window) {
  // An own tab window closes through Views; its browser view goes with it.
  if (OwnTabWindow* o = OwnWindowFor(browser_window)) {
    CefRefPtr<CefWindow> cef = o->cef;
    if (cef && !cef->IsClosed()) cef->Close();
    return;
  }
  // CEF destroys the browser when its host view is released (OnBeforeClose).
  if (NSView* view = FindTabView(browser_window)) [view removeFromSuperview];
}

// Chromium's dropdowns of a Chrome-style tab are child windows of the tab's
// own window and close with it (no Windows-like owner outliving it), and
// Alloy-style tabs have none (tab_host.h).
bool PagePopupsOpen(CefWindowHandle) { return false; }

void HideTabWindowForClose(CefWindowHandle) {}

void SetWindowAppUserModelId(CefWindowHandle, const std::string&) {}

bool KeyboardFocusIsWithin(CefWindowHandle window) {
  NSView* view = ViewOf(window);
  if (!view || !view.window) return false;
  // With own tab windows the first responders of the browser window and of
  // each tab window stay put while another of them is key: only the key one
  // has the keys.
  NSWindow* w = view.window;
  if ((IsOwnTabWindow(w) || HasOwnTabWindows(w)) && !w.keyWindow) return false;
  NSResponder* responder = view.window.firstResponder;
  return [responder isKindOfClass:[NSView class]] &&
         [(NSView*)responder isDescendantOf:view];
}

// |window| is the Views content view (BridgedContentView). The keys go to
// the window's first responder: a page's RenderWidgetHostViewCocoa (a tab's
// view, outside the content view, or the sidebar's, inside it) or the
// content view itself (Views controls). Views moves the first responder only
// when its own focused view changes, and it still counts the sidebar as
// focused while a tab's page has the keys (it never saw them leave). So:
//  - first responder already inside the content view (the user clicked the
//    sidebar, or Views focused it): nothing to do. Making the content view
//    first responder here took the keys away from the sidebar's page while
//    Views went on believing the sidebar had them, so nothing typed into
//    the address field arrived.
//  - otherwise the content view becomes first responder, which makes Views
//    restore its focused view natively; where Views thought that view still
//    focused (no change, so no native focus), the content view resigns and
//    becomes first responder again: Views stores the view on resign and
//    focuses it for real on restore (its page's view becomes first
//    responder). The caller's RequestFocus on the sidebar follows.
void FocusNativeWindow(CefWindowHandle window) {
  NSView* content = ViewOf(window);
  NSWindow* w = content.window;
  if (!content || !w) return;
  // A tab's own window has the keys: the browser window takes them back.
  if (!w.keyWindow && TabWindowHasKeys(window)) [w makeKeyWindow];
  if (IsViewInside(w.firstResponder, content)) return;
  [w makeFirstResponder:content];
  if (IsViewInside(w.firstResponder, content)) return;
  [w makeFirstResponder:nil];
  [w makeFirstResponder:content];
}

bool PostTestInputToTabWindow(CefWindowHandle) { return false; }

// WS-001 split view (app/platform/split_host.h).
void SetTabWindowRect(CefWindowHandle browser_window, const CefRect& rect_px) {
  if (OwnTabWindow* o = OwnWindowFor(browser_window)) {
    o->shown = true;
    o->in_pane = true;
    o->pane_px = rect_px;
    PlaceOwnWindow(*o);
    // A pane starting left of the container (the panel peeks over the page):
    // the page keeps its size, its left part lies outside the window (as in
    // SetTabWindowVisible).
    NSView* container = o->container;
    const int offset = rect_px.x < 0 ? static_cast<int>(std::lround(-rect_px.x / ScaleOf(container))) : 0;
    if (offset != o->page_offset) {
      o->page_offset = offset;
      if (offset == 0) {
        o->cef->SetToFillLayout();
      } else {
        CefBoxLayoutSettings settings;
        settings.horizontal = true;
        settings.inside_border_insets.left = -offset;
        settings.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
        settings.default_flex = 1;
        o->cef->SetToBoxLayout(settings);
      }
      o->cef->Layout();
    }
    NSWindow* w = o->window;
    if (!w.visible) ShowOwnWindowInactive(*o);
    return;
  }
  NSView* view = FindTabView(browser_window);
  if (!view) return;
  const NSRect frame = FrameInParent(view.superview, rect_px, ScaleOf(view));
  if (!NSEqualRects(view.frame, frame)) [view setFrame:frame];
  if (view.hidden) [view setHidden:NO];
}

void SetTabWindowBottomRadius(CefWindowHandle browser_window, int radius_px) {
  if (OwnTabWindow* o = OwnWindowFor(browser_window)) {
    o->bottom_radius_px = std::max(0, radius_px);
    NSWindow* w = o->window;
    NSView* container = o->container;
    if (w && container) ApplyBottomRadius(w.contentView, o->bottom_radius_px / ScaleOf(container));
    return;
  }
  NSView* view = FindTabView(browser_window);
  if (view) ApplyBottomRadius(view, std::max(0, radius_px) / ScaleOf(view));
}

void RaiseTabWindow(CefWindowHandle browser_window) {
  if (OwnWindowFor(browser_window)) return;
  NSView* view = FindTabView(browser_window);
  NSView* parent = view.superview;
  if (!view || !parent || parent.subviews.lastObject == view) return;
  [parent addSubview:view positioned:NSWindowAbove relativeTo:nil];
}

CefRect TabWindowRect(CefWindowHandle browser_window) {
  const CefSize size = TabWindowSize(browser_window);
  int y = 0;
  if (OwnTabWindow* o = OwnWindowFor(browser_window)) {
    NSView* container = o->container;
    NSWindow* w = o->window;
    if (container && w) {
      y = static_cast<int>(std::lround((NSMaxY(ContainerScreenFrame(container)) - NSMaxY(w.frame)) * ScaleOf(container)));
    }
  } else if (NSView* view = FindTabView(browser_window)) {
    y = static_cast<int>(std::lround(NSMinY(view.frame) * ScaleOf(view)));
  }
  return CefRect(TabWindowX(browser_window), y, size.width, size.height);
}

}  // namespace veyra::platform
