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

#include "app/platform/tab_host.h"

#import <AppKit/AppKit.h>

#include <cmath>

@interface VeyraTabContainerView : NSView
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
  }
  ~TabContainerMac() override {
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
  VeyraTabContainerView* __strong view_;
};

}  // namespace

// static
std::unique_ptr<TabContainer> TabContainer::Create(CefWindowHandle top_level) {
  NSView* content = ViewOf(top_level);
  if (!content) return nullptr;
  VeyraTabContainerView* view = [[VeyraTabContainerView alloc] initWithFrame:NSZeroRect];
  view.autoresizingMask = NSViewNotSizable;  // The window code sets the bounds.
  // Ink (#13121A): visible only before the first tab paints.
  view.wantsLayer = YES;
  view.layer.backgroundColor =
      [NSColor colorWithSRGBRed:0x13 / 255.0 green:0x12 / 255.0 blue:0x1A / 255.0 alpha:1].CGColor;
  // A sibling right above the Views content view (in the window's frame
  // view, still below the titlebar with the traffic lights), not a child of
  // it: Chromium's BridgedContentView answers -hitTest: itself for every
  // point that is not one of its own hosted views, so mouse presses on a
  // page inside it went to Views and never reached the page. The frameless
  // window's content view fills its frame view, so client coordinates are
  // the same in both.
  NSView* parent = content.superview ?: content;
  [parent addSubview:view
          positioned:NSWindowAbove
          relativeTo:parent == content ? nil : content];
  return std::make_unique<TabContainerMac>(view);
}

bool TabWindowsCanBeChromeStyle() { return false; }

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

CefSize TabWindowSize(CefWindowHandle browser_window) {
  NSView* view = FindTabView(browser_window);
  return view ? PixelSize(view) : CefSize();
}

// Not implemented: moved tabs are reopened by URL (TAB-002 gap on macOS).
bool CanReparentTabWindows() { return false; }

bool ReparentTabWindow(CefWindowHandle, const TabContainer&) { return false; }

void DestroyTabWindow(CefWindowHandle browser_window) {
  // CEF destroys the browser when its host view is released (OnBeforeClose).
  if (NSView* view = FindTabView(browser_window)) [view removeFromSuperview];
}

void SetWindowAppUserModelId(CefWindowHandle, const std::string&) {}

bool KeyboardFocusIsWithin(CefWindowHandle window) {
  NSView* view = ViewOf(window);
  if (!view || !view.window) return false;
  NSResponder* responder = view.window.firstResponder;
  return [responder isKindOfClass:[NSView class]] &&
         [(NSView*)responder isDescendantOf:view];
}

void FocusNativeWindow(CefWindowHandle window) {
  NSView* view = ViewOf(window);
  if (!view || !view.window || view.window.firstResponder == view) return;
  [view.window makeFirstResponder:view];
}

bool PostTestInputToTabWindow(CefWindowHandle) { return false; }

}  // namespace veyra::platform
