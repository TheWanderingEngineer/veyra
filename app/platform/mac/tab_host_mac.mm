// macOS tab hosting (ADR-0002): the container is an NSView placed over the
// tab area of the CEF Views window, above its content view (a sibling in the
// window's frame view, see Create); every tab browser is
// created inside it (CefWindowInfo::SetAsChild with the container view) and
// CEF adds its own host view as a subview. Only the active tab's view is
// shown.
//
// Differences from Windows (tab_host_win.cc):
// - CEF creates Alloy-style browsers whenever a parent view is given
//   (cef_types_mac.h, cef_window_info_t::runtime_style), so tabs are Alloy
//   style here (TabWindowsCanBeChromeStyle()).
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

#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
#import <objc/runtime.h>

#include <cmath>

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
  }
  ~TabContainerMac() override {
    for (id observer : {resign_key_observer_, become_key_observer_}) {
      if (observer) [[NSNotificationCenter defaultCenter] removeObserver:observer];
    }
    [Containers() removeObject:view_];
    [view_ removeFromSuperview];
  }

  CefWindowHandle handle() const override { return (__bridge void*)view_; }

  void SetBounds(const CefRect& client_px) override {
    NSView* parent = view_.superview;
    if (!parent) return;
    [view_ setFrame:FrameInParent(parent, client_px, ScaleOf(view_))];
  }

  CefSize size() const override { return PixelSize(view_); }

  bool Contains(CefWindowHandle browser_window) const override {
    if (!browser_window) return false;
    // Tab views are direct subviews (CEF's host view); compare pointers
    // before touching the object.
    for (NSView* child in view_.subviews) {
      if ((__bridge void*)child == browser_window) return true;
    }
    return false;
  }

 private:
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
    resign_key_observer_ = [center addObserverForName:NSWindowDidResignKeyNotification
                                               object:window
                                                queue:nil
                                           usingBlock:^(NSNotification*) {
                                             VeyraTabContainerView* c = weak;
                                             NSResponder* r = c.window.firstResponder;
                                             const bool page = [r isKindOfClass:[NSView class]] &&
                                                               [(NSView*)r isDescendantOf:c];
                                             c.pageWithKeys = page ? (NSView*)r : nil;
                                           }];
    become_key_observer_ = [center addObserverForName:NSWindowDidBecomeKeyNotification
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
  }

  VeyraTabContainerView* __strong view_;
  id __strong resign_key_observer_ = nil;
  id __strong become_key_observer_ = nil;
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

bool TabWindowsCanBeChromeStyle() { return false; }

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
  NSView* view = FindTabView(browser_window);
  return view && view.window && !view.hiddenOrHasHiddenAncestor;
}

bool IsTabWindowOnTop(CefWindowHandle browser_window) {
  if (!IsTabWindowVisible(browser_window)) return false;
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
  NSView* view = FindTabView(browser_window);
  return view ? PixelSize(view) : CefSize();
}

int TabWindowX(CefWindowHandle browser_window) {
  NSView* view = FindTabView(browser_window);
  return view ? static_cast<int>(std::lround(NSMinX(view.frame) * ScaleOf(view))) : 0;
}

// Not implemented: moved tabs are reopened by URL (TAB-002 gap on macOS).
bool CanReparentTabWindows() { return false; }

bool ReparentTabWindow(CefWindowHandle, const TabContainer&) { return false; }

void DestroyTabWindow(CefWindowHandle browser_window) {
  // CEF destroys the browser when its host view is released (OnBeforeClose).
  if (NSView* view = FindTabView(browser_window)) [view removeFromSuperview];
}

// Alloy-style tabs have no Chromium autofill popups (tab_host.h).
bool PagePopupsOpen(CefWindowHandle) { return false; }

void HideTabWindowForClose(CefWindowHandle) {}

void SetWindowAppUserModelId(CefWindowHandle, const std::string&) {}

bool KeyboardFocusIsWithin(CefWindowHandle window) {
  NSView* view = ViewOf(window);
  if (!view || !view.window) return false;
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
  if (!content || !w || IsViewInside(w.firstResponder, content)) return;
  [w makeFirstResponder:content];
  if (IsViewInside(w.firstResponder, content)) return;
  [w makeFirstResponder:nil];
  [w makeFirstResponder:content];
}

bool PostTestInputToTabWindow(CefWindowHandle) { return false; }

}  // namespace veyra::platform
