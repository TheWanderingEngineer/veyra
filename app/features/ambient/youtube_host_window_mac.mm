// macOS side of app/features/ambient/youtube_host_window.h: the hidden
// player browser lives in a borderless NSWindow of this process that is
// never ordered on screen. The handle given out is the window's content
// view: the browser is created inside it (CefWindowInfo::SetAsChild, an
// Alloy browser, as for tabs on macOS) and CEF adds its own host view as a
// subview.
//
// Never visible: the window refuses every way of being ordered in (it only
// ever leaves the screen), cannot become key or main, ignores the mouse, is
// not in the Window menu, the Cmd+` cycle, Mission Control or full screen,
// and sits far outside every display. Chromium then counts the page as
// hidden (window occlusion), as on Windows; YoutubeHost::SetAwake makes it
// count as visible while sources play (DevTools focus emulation).
//
// Closing: removing CEF's host view from the content view destroys the
// browser (then OnBeforeClose), as for tabs (tab_host_mac.mm); the window
// itself is closed and released with it. Handles are matched against the
// live host windows before use, so a stale handle is ignored.
//
// Covers: AMB-006

#include "app/features/ambient/youtube_host_window.h"

#import <AppKit/AppKit.h>

@interface VeyraAmbientHostWindow : NSWindow
@end

@implementation VeyraAmbientHostWindow
- (BOOL)canBecomeKeyWindow {
  return NO;
}
- (BOOL)canBecomeMainWindow {
  return NO;
}
// Every way of putting a window on screen ends in one of these.
- (void)orderWindow:(NSWindowOrderingMode)place relativeTo:(NSInteger)other {
  if (place == NSWindowOut) [super orderWindow:place relativeTo:other];
}
- (void)orderFront:(id)sender {
}
- (void)orderBack:(id)sender {
}
- (void)orderFrontRegardless {
}
- (void)makeKeyAndOrderFront:(id)sender {
}
- (void)makeKeyWindow {
}
- (void)makeMainWindow {
}
@end

namespace veyra::ambient_host {

namespace {

// Where Windows parks minimized windows; outside every display here too.
constexpr CGFloat kOffscreen = -32000;

// The live host windows (strong: a window lives until DestroyHostWindow).
NSMutableArray<VeyraAmbientHostWindow*>* HostWindows() {
  static NSMutableArray<VeyraAmbientHostWindow*>* windows = [NSMutableArray array];
  return windows;
}

VeyraAmbientHostWindow* FindHostWindow(CefWindowHandle handle) {
  if (!handle) return nil;
  for (VeyraAmbientHostWindow* window in HostWindows()) {
    if ((__bridge void*)window.contentView == handle) return window;
  }
  return nil;
}

}  // namespace

CefWindowHandle CreateHostWindow() {
  VeyraAmbientHostWindow* window =
      [[VeyraAmbientHostWindow alloc] initWithContentRect:NSMakeRect(kOffscreen, kOffscreen, kHostWidth, kHostHeight)
                                                styleMask:NSWindowStyleMaskBorderless
                                                  backing:NSBackingStoreBuffered
                                                    defer:NO];
  if (!window) return nullptr;
  window.releasedWhenClosed = NO;
  window.excludedFromWindowsMenu = YES;
  window.ignoresMouseEvents = YES;
  window.hidesOnDeactivate = NO;
  window.canHide = NO;
  window.animationBehavior = NSWindowAnimationBehaviorNone;
  window.collectionBehavior = NSWindowCollectionBehaviorTransient | NSWindowCollectionBehaviorIgnoresCycle |
                              NSWindowCollectionBehaviorFullScreenNone;
  window.title = @"";
  NSView* content = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, kHostWidth, kHostHeight)];
  window.contentView = content;
  [HostWindows() addObject:window];
  return (__bridge void*)content;
}

void ConfigureBrowserWindow(CefWindowInfo& info, CefWindowHandle host) {
  // Points (the view's own coordinates), the size of the window.
  info.SetAsChild(host, CefRect(0, 0, kHostWidth, kHostHeight));
}

void DestroyHostWindow(CefWindowHandle host) {
  VeyraAmbientHostWindow* window = FindHostWindow(host);
  if (!window) return;
  // CEF destroys the browser when its host view goes away.
  for (NSView* child in [window.contentView.subviews copy]) [child removeFromSuperview];
  [window close];
  [HostWindows() removeObject:window];
}

bool IsHostWindowHidden(CefWindowHandle host) {
  VeyraAmbientHostWindow* window = FindHostWindow(host);
  return window && !window.isVisible && !(window.occlusionState & NSWindowOcclusionStateVisible);
}

}  // namespace veyra::ambient_host
