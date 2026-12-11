// macOS title area (WIN-002, WIN-003, OSW-001): see app/platform/window_frame.h
// and docs/adr/0012-custom-window-frame.md.
//
// The CEF Views window is frameless with the standard traffic lights
// (CefWindowDelegate::IsFrameless + WithStandardWindowButtons) and a
// titlebar of window::kMacTitlebarHeight (GetTitlebarHeight), which centers
// the lights on the sidebar's navigation row; the sidebar keeps
// SystemButtonsInset() free at its top-left. AppKit draws and handles the
// buttons (close, minimize, zoom, full screen from the green button),
// resizing at the edges and the full-screen space. This file adds:
//  - moving the window: an NSEvent local monitor for left mouse-down events
//    asks the window code what the point is (FrameHitTest: the title strip
//    and the sidebar's -webkit-app-region: drag regions are kCaption) and
//    hands caption presses to -[NSWindow performWindowDragWithEvent:] (the
//    system's own move, with tiling and Spaces); a double click there runs
//    the user's "double-click a window's title bar" action (zoom / minimize
//    / nothing, from NSGlobalDomain). The press never reaches Chromium.
//  - press watching for sidebar menus (window_frame.h, WatchOutsidePresses):
//    a second local monitor for left / right / other mouse-down events,
//    present only while a window watches. Presses in the window's child
//    windows (palette, extension popup) do not count; the traffic lights,
//    the title strip, the page (tab container views) and other windows do.
//  - the window's light / dark NSAppearance from Veyra's theme (inactive
//    traffic lights, sheets such as the external-app confirmation).
// Coordinates: client points are the content view's, top-left origin;
// "pixels" are points times the window's backing scale factor (the window
// code's ClientRectPx divides by the same display scale).

#include "app/platform/window_frame.h"

#import <AppKit/AppKit.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "include/base/cef_logging.h"

namespace veyra::platform {
namespace {

using window::FrameHit;

#if VEYRA_TEST_HOOKS
// Win32 hit-test codes, the vocabulary of HitTestForTest (window_selftest.cc).
constexpr int kHtNowhere = 0, kHtClient = 1, kHtCaption = 2, kHtMinButton = 8,
              kHtMaxButton = 9, kHtClose = 20;
#endif

class WindowFrameMac;

// Installed frames and the ones watching presses (UI thread only).
std::vector<WindowFrameMac*>& Frames() {
  static std::vector<WindowFrameMac*> frames;
  return frames;
}
std::vector<WindowFrameMac*>& Watchers() {
  static std::vector<WindowFrameMac*> watchers;
  return watchers;
}
// The local event monitors (opaque objects from AppKit; nil while unused).
id __strong g_drag_monitor = nil;
id __strong g_press_monitor = nil;

bool Contains(const std::vector<WindowFrameMac*>& list, const WindowFrameMac* f) {
  return std::find(list.begin(), list.end(), f) != list.end();
}

// The primary display's height in points: Cocoa's screen y grows upwards
// from its bottom edge, Chromium's (and Veyra's) downwards from its top.
CGFloat PrimaryScreenHeight() {
  NSArray<NSScreen*>* screens = [NSScreen screens];
  return screens.count ? NSMaxY(screens[0].frame) : 0;
}

class WindowFrameMac : public WindowFrame {
 public:
  WindowFrameMac(NSView* view, WindowFrameDelegate* delegate) : view_(view), delegate_(delegate) {
    Frames().push_back(this);
    UpdateMonitors();
  }

  ~WindowFrameMac() override {
    auto& watchers = Watchers();
    watchers.erase(std::remove(watchers.begin(), watchers.end(), this), watchers.end());
    auto& frames = Frames();
    frames.erase(std::remove(frames.begin(), frames.end(), this), frames.end());
    UpdateMonitors();
  }

  NSWindow* Window() const { return view_.window; }

  void SetDarkMode(bool dark) override {
    NSWindow* w = Window();
    if (!w) return;
    NSAppearanceName name = dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua;
    if (![w.appearance.name isEqualToString:name]) w.appearance = [NSAppearance appearanceNamed:name];
  }

  CefRect WindowRectPx() override {
    NSWindow* w = Window();
    if (!w) return CefRect();
    const CGFloat s = Scale(w);
    const NSRect f = w.frame;
    return CefRect(Px(f.origin.x, s), Px(PrimaryScreenHeight() - NSMaxY(f), s), Px(f.size.width, s),
                   Px(f.size.height, s));
  }

  CefPoint ClientOriginPx() override {
    // Frameless: the content view covers the whole window.
    NSWindow* w = Window();
    if (!w) return CefPoint();
    NSView* content = w.contentView;
    const NSRect r = [w convertRectToScreen:[content convertRect:content.bounds toView:nil]];
    const CGFloat s = Scale(w);
    return CefPoint(Px(r.origin.x, s), Px(PrimaryScreenHeight() - NSMaxY(r), s));
  }

  // AppKit resizes from the window edges itself.
  int TopResizeBandPx() override { return 0; }

  void WatchOutsidePresses(bool on) override {
    auto& list = Watchers();
    const bool watching = Contains(list, this);
    if (on && !watching) {
      list.push_back(this);
    } else if (!on && watching) {
      list.erase(std::remove(list.begin(), list.end(), this), list.end());
    }
    UpdateMonitors();
  }

#if VEYRA_TEST_HOOKS
  int HitTestForTest(const CefPoint& screen_px) override {
    NSWindow* w = Window();
    if (!w) return kHtNowhere;
    const NSPoint loc = WindowPointFromScreenPx(w, screen_px);
    if (!NSPointInRect(loc, NSMakeRect(0, 0, NSWidth(w.frame), NSHeight(w.frame)))) {
      return kHtNowhere;
    }
    switch (WindowButtonAt(w, loc)) {
      case NSWindowCloseButton:
        return kHtClose;
      case NSWindowMiniaturizeButton:
        return kHtMinButton;
      case NSWindowZoomButton:
        return kHtMaxButton;
      default:
        break;
    }
    return IsCaption(w, loc) ? kHtCaption : kHtClient;
  }

  // Synthetic clicks posted to this application's own event queue for this
  // window only (never global input): they take the real path through
  // -[NSApplication sendEvent:], the monitors above included. A single
  // press on a drag area would start a system window drag, so like on
  // Windows only window buttons get single clicks; a double click sends the
  // second press (click count 2) anywhere.
  void ClickForTest(const CefPoint& screen_px, bool double_click) override {
    NSWindow* w = Window();
    if (!w) return;
    const NSPoint loc = WindowPointFromScreenPx(w, screen_px);
    if (double_click) {
      PostClick(w, loc, 2);
      return;
    }
    if (WindowButtonAt(w, loc) != kNoButton) PostClick(w, loc, 1);
  }

  void PostPressForTest(CefWindowHandle target, const CefPoint& screen_px) override {
    NSView* view = (__bridge NSView*)target;
    NSWindow* w = view.window;
    if (!w) return;
    const NSPoint loc = WindowPointFromScreenPx(w, screen_px);
    // Where AppKit delivers it (the view and its ancestors), for the log.
    NSView* root = w.contentView.superview ?: w.contentView;
    std::string chain;
    for (NSView* v = [root hitTest:loc]; v; v = v.superview) {
      chain += std::string(" ") + NSStringFromClass([v class]).UTF8String;
    }
    LOG(WARNING) << "test press at " << loc.x << "," << loc.y << " goes to" << chain;
    PostClick(w, loc, 1);
  }

  CefPoint OsButtonCenterForTest(FrameHit which) override {
    NSWindow* w = Window();
    const NSWindowButton type = which == FrameHit::kClose      ? NSWindowCloseButton
                                : which == FrameHit::kMinimize ? NSWindowMiniaturizeButton
                                                               : NSWindowZoomButton;
    NSButton* b = [w standardWindowButton:type];
    if (!b || !b.window) return CefPoint(-1, -1);
    const NSRect r = [w convertRectToScreen:[b convertRect:b.bounds toView:nil]];
    const CGFloat s = Scale(w);
    return CefPoint(Px(NSMidX(r), s), Px(PrimaryScreenHeight() - NSMidY(r), s));
  }

  std::string DescribeButtonsForTest() override {
    NSWindow* w = Window();
    if (!w) return {};
    std::string out;
    const CGFloat height = NSHeight(w.frame);
    const struct {
      NSWindowButton type;
      const char* name;
    } buttons[] = {{NSWindowCloseButton, "close"},
                   {NSWindowMiniaturizeButton, "minimize"},
                   {NSWindowZoomButton, "zoom"}};
    for (const auto& b : buttons) {
      NSButton* button = [w standardWindowButton:b.type];
      if (!button || !button.superview) continue;
      const NSRect r = [button convertRect:button.bounds toView:nil];
      char buf[96];
      snprintf(buf, sizeof(buf), "%s%s=%.0f,%.0f,%.0fx%.0f%s", out.empty() ? "" : " ", b.name,
               r.origin.x, height - NSMaxY(r), r.size.width, r.size.height,
               button.hidden || button.window == nil ? "(hidden)" : "");
      out += buf;
    }
    const NSRect content = [w.contentView convertRect:w.contentView.bounds toView:nil];
    char buf[96];
    snprintf(buf, sizeof(buf), " content=%.0f,%.0f,%.0fx%.0f window=%.0fx%.0f scale=%.1f",
             content.origin.x, height - NSMaxY(content), content.size.width, content.size.height,
             NSWidth(w.frame), height, Scale(w));
    return out + buf;
  }
#endif  // VEYRA_TEST_HOOKS

  // --- Called from the monitors.

  // A left press in this window: false lets it through, true consumed it.
  bool HandleLeftDown(NSEvent* event) {
    NSWindow* w = Window();
    if (!w || event.window != w) return false;
    // Full screen: nothing to move (AppKit shows the title bar on hover).
    if (w.styleMask & NSWindowStyleMaskFullScreen) return false;
    const NSPoint loc = event.locationInWindow;
    if (WindowButtonAt(w, loc) != kNoButton || !IsCaption(w, loc)) return false;
    // Consumed below, so the press watchers would not see it.
    NotifyWatchers(event);
    if (event.clickCount >= 2) {
      if (event.clickCount == 2) RunDoubleClickAction(w);
      return true;
    }
    [w performWindowDragWithEvent:event];
    return true;
  }

  void OnPress(NSEvent* event) {
    NSWindow* mine = Window();
    if (!mine) return;
    NSWindow* target = event.window;
    if (target != mine) {
      // Child windows (the palette, an extension popup) are part of what
      // the user is doing; everything else is outside.
      for (NSWindow* p = target.parentWindow; p; p = p.parentWindow) {
        if (p == mine) return;
      }
      return delegate_->OnOutsidePress();
    }
    const NSPoint loc = event.locationInWindow;
    if (WindowButtonAt(mine, loc) != kNoButton) return delegate_->OnOutsidePress();
    // The view AppKit delivers the press to, then up its ancestors: a view
    // of the page (inside a tab container, which sits in the frame view next
    // to the content view) is never the sidebar.
    NSView* root = mine.contentView.superview ?: mine.contentView;
    NSView* hit = [root hitTest:loc];  // The root's "superview" space: the window's.
    const CefPoint px = ClientPx(mine, loc);
    bool sidebar = delegate_->IsSidebarPress(nullptr, px);
    for (NSView* v = hit; sidebar && v; v = v.superview) {
      sidebar = delegate_->IsSidebarPress((__bridge void*)v, px);
    }
    if (!sidebar) delegate_->OnOutsidePress();
  }

  static void NotifyWatchers(NSEvent* event) {
    // A copy: a delegate may stop watching while this runs.
    const std::vector<WindowFrameMac*> watchers = Watchers();
    for (WindowFrameMac* f : watchers) {
      if (Contains(Watchers(), f)) f->OnPress(event);
    }
  }

 private:
  static constexpr NSWindowButton kNoButton = static_cast<NSWindowButton>(-1);

  static CGFloat Scale(NSWindow* w) {
    const CGFloat s = w ? w.backingScaleFactor : 1;
    return s > 0 ? s : 1;
  }
  static int Px(CGFloat points, CGFloat scale) {
    return static_cast<int>(std::lround(points * scale));
  }

  // Client pixels (content view, top-left origin) of a window point.
  static CefPoint ClientPx(NSWindow* w, NSPoint loc) {
    NSView* content = w.contentView;
    const NSPoint p = [content convertPoint:loc fromView:nil];
    const CGFloat top = content.isFlipped ? p.y : NSHeight(content.bounds) - p.y;
    const CGFloat s = Scale(w);
    return CefPoint(static_cast<int>(std::floor(p.x * s)), static_cast<int>(std::floor(top * s)));
  }

  // A window point (Cocoa: bottom-left origin) from screen pixels.
  static NSPoint WindowPointFromScreenPx(NSWindow* w, const CefPoint& px) {
    const CGFloat s = Scale(w);
    const NSPoint screen = NSMakePoint(px.x / s, PrimaryScreenHeight() - px.y / s);
    return [w convertPointFromScreen:screen];
  }

  // Which traffic light is at |loc| (window coordinates), if any.
  static NSWindowButton WindowButtonAt(NSWindow* w, NSPoint loc) {
    for (NSWindowButton type : {NSWindowCloseButton, NSWindowMiniaturizeButton, NSWindowZoomButton}) {
      NSButton* b = [w standardWindowButton:type];
      if (!b || b.hidden || !b.window || b.alphaValue <= 0) continue;
      if (NSPointInRect(loc, [b convertRect:b.bounds toView:nil])) return type;
    }
    return kNoButton;
  }

  bool IsCaption(NSWindow* w, NSPoint loc) {
    return delegate_->FrameHitTest(ClientPx(w, loc)) == FrameHit::kCaption;
  }

  static void RunDoubleClickAction(NSWindow* w) {
    switch (SystemTitleDoubleClick()) {
      case window::TitleDoubleClick::kZoom:
        [w zoom:nil];
        break;
      case window::TitleDoubleClick::kMinimize:
        [w miniaturize:nil];
        break;
      case window::TitleDoubleClick::kNone:
        break;
    }
  }

#if VEYRA_TEST_HOOKS
  static void PostClick(NSWindow* w, NSPoint loc, NSInteger clicks) {
    const NSTimeInterval now = [NSProcessInfo processInfo].systemUptime;
    for (NSEventType type : {NSEventTypeLeftMouseDown, NSEventTypeLeftMouseUp}) {
      NSEvent* e = [NSEvent mouseEventWithType:type
                                      location:loc
                                 modifierFlags:0
                                     timestamp:now
                                  windowNumber:w.windowNumber
                                       context:nil
                                   eventNumber:0
                                    clickCount:clicks
                                      pressure:type == NSEventTypeLeftMouseDown ? 1.0f : 0.0f];
      if (e) [NSApp postEvent:e atStart:NO];
    }
  }
#endif  // VEYRA_TEST_HOOKS

  // The drag monitor lives while any frame exists, the press monitor while
  // any window watches. Both only look at events of this application.
  static void UpdateMonitors() {
    if (!Frames().empty() && !g_drag_monitor) {
      g_drag_monitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskLeftMouseDown
                                                             handler:^NSEvent*(NSEvent* event) {
                                                               for (WindowFrameMac* f : Frames()) {
                                                                 if (f->Window() == event.window) {
                                                                   return f->HandleLeftDown(event) ? nil : event;
                                                                 }
                                                               }
                                                               return event;
                                                             }];
    } else if (Frames().empty() && g_drag_monitor) {
      [NSEvent removeMonitor:g_drag_monitor];
      g_drag_monitor = nil;
    }
    if (!Watchers().empty() && !g_press_monitor) {
      g_press_monitor = [NSEvent
          addLocalMonitorForEventsMatchingMask:NSEventMaskLeftMouseDown | NSEventMaskRightMouseDown |
                                               NSEventMaskOtherMouseDown
                                       handler:^NSEvent*(NSEvent* event) {
                                         NotifyWatchers(event);
                                         return event;  // The press itself goes on as usual.
                                       }];
    } else if (Watchers().empty() && g_press_monitor) {
      [NSEvent removeMonitor:g_press_monitor];
      g_press_monitor = nil;
    }
  }

  NSView* __weak view_;
  WindowFrameDelegate* delegate_;
};

}  // namespace

// static
std::unique_ptr<WindowFrame> WindowFrame::Install(CefWindowHandle window,
                                                  WindowFrameDelegate* delegate) {
  NSView* view = (__bridge NSView*)window;
  if (!view || !view.window || !delegate) return nullptr;
  return std::make_unique<WindowFrameMac>(view, delegate);
}

bool UseFramelessCefWindow() { return true; }

bool DrawsOwnCaptionButtons() { return false; }

// Where the traffic lights end plus a margin before the sidebar's first
// button. AppKit places them by OS version and titlebar height (macOS 26
// with the 44 pt titlebar: close at 20 pt, 23 pt apart, zoom ending at
// 80 pt), so this is measured on a live window; the last measurement is
// kept while the buttons are hidden (full screen) or no window exists.
int SystemButtonsInset() {
  constexpr int kMargin = 12;
  static int inset = 80 + kMargin;
  for (WindowFrameMac* f : Frames()) {
    NSWindow* w = f->Window();
    NSButton* zoom = [w standardWindowButton:NSWindowZoomButton];
    if (!zoom || zoom.hidden || !zoom.window || (w.styleMask & NSWindowStyleMaskFullScreen)) continue;
    const NSRect r = [zoom convertRect:zoom.bounds toView:nil];
    inset = static_cast<int>(std::ceil(NSMaxX(r))) + kMargin;
    break;
  }
  return inset;
}

window::TitleDoubleClick SystemTitleDoubleClick() {
  NSUserDefaults* defaults = [NSUserDefaults standardUserDefaults];  // NSGlobalDomain included.
  NSString* action = [defaults stringForKey:@"AppleActionOnDoubleClick"];
  return window::ParseTitleDoubleClick(action ? std::string(action.UTF8String) : std::string(),
                                       [defaults boolForKey:@"AppleMiniaturizeOnDoubleClick"]);
}

bool SystemPrefersDark() {
  // The user's system setting (not NSApp's appearance, which Chromium sets
  // from the theme Veyra chose).
  NSString* style = [[NSUserDefaults standardUserDefaults] stringForKey:@"AppleInterfaceStyle"];
  return style && [style caseInsensitiveCompare:@"Dark"] == NSOrderedSame;
}

uint32_t CurrentEventModifiers() {
  const NSEventModifierFlags m = [NSEvent modifierFlags];
  uint32_t flags = 0;
  if (m & NSEventModifierFlagControl) flags |= EVENTFLAG_CONTROL_DOWN;
  if (m & NSEventModifierFlagShift) flags |= EVENTFLAG_SHIFT_DOWN;
  if (m & NSEventModifierFlagOption) flags |= EVENTFLAG_ALT_DOWN;
  if (m & NSEventModifierFlagCommand) flags |= EVENTFLAG_COMMAND_DOWN;
  return flags;
}

void SetShowWithoutActivating(CefWindowHandle window, bool on) {}

std::string DescribeDpiAwareness(CefWindowHandle window) {
  NSView* view = (__bridge NSView*)window;
  const CGFloat scale = view.window ? view.window.backingScaleFactor : NSScreen.mainScreen.backingScaleFactor;
  char buf[32];
  snprintf(buf, sizeof(buf), "retina scale=%.1f", scale);
  return buf;
}

}  // namespace veyra::platform
