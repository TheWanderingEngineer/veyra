#include "app/platform/page_test.h"

// Test helpers. The --veyra-basics-test ones are Windows-only for now (the
// test skips the checks that need them); the input helpers of
// --veyra-mac-input-test (app/core/mac_input_selftest.cc) post NSEvents to
// this application's own event queue only (never global input: no
// CGEventPost, the user's cursor and other apps are untouched).

#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>  // kVK_* virtual key codes (constants only).
#import <objc/message.h>

#include "app/platform/tab_host.h"

#include <cmath>
#include <cstdio>

namespace veyra::platform {
namespace {

NSWindow* WindowOf(CefWindowHandle handle) {
  NSView* view = (__bridge NSView*)handle;
  return view.window;
}

// |client_px| (pixels, top-left origin of the content view) in window
// coordinates (points, bottom-left origin).
NSPoint WindowPoint(NSWindow* w, const CefPoint& client_px) {
  NSView* content = w.contentView;
  const CGFloat s = w.backingScaleFactor > 0 ? w.backingScaleFactor : 1;
  const CGFloat x = client_px.x / s;
  const CGFloat y = client_px.y / s;
  const NSPoint p = content.isFlipped ? NSMakePoint(x, y) : NSMakePoint(x, NSHeight(content.bounds) - y);
  return [content convertPoint:p toView:nil];
}

// Where a real click at |loc| (in |w|) would land: the frontmost shown
// window of |w| and its child windows under that point (a Chrome-style tab
// has its own child window over the tab area, tab_host.h
// TabsAreOwnWindows), with |loc| moved into that window.
NSWindow* HitWindow(NSWindow* w, NSPoint* loc) {
  const NSPoint screen = [w convertPointToScreen:*loc];
  NSWindow* best = nil;
  for (NSWindow* child in w.childWindows) {
    if (!child.visible || !NSPointInRect(screen, child.frame)) continue;
    if (!best || child.orderedIndex < best.orderedIndex) best = child;
  }
  if (!best) return w;
  *loc = [best convertPointFromScreen:screen];
  return best;
}

// Where real key presses go: the key window if it is |w| or one of its
// child windows (a tab's own window), else |w|.
NSWindow* KeyTarget(NSWindow* w) {
  NSWindow* key = NSApp.keyWindow;
  return (key && (key == w || key.parentWindow == w)) ? key : w;
}

struct Key {
  unsigned short code;
  bool shift;
};

// The US-layout key for |c| (false if the helper does not know it).
bool KeyFor(char c, Key* key) {
  static const unsigned short kLetters[26] = {
      kVK_ANSI_A, kVK_ANSI_B, kVK_ANSI_C, kVK_ANSI_D, kVK_ANSI_E, kVK_ANSI_F, kVK_ANSI_G,
      kVK_ANSI_H, kVK_ANSI_I, kVK_ANSI_J, kVK_ANSI_K, kVK_ANSI_L, kVK_ANSI_M, kVK_ANSI_N,
      kVK_ANSI_O, kVK_ANSI_P, kVK_ANSI_Q, kVK_ANSI_R, kVK_ANSI_S, kVK_ANSI_T, kVK_ANSI_U,
      kVK_ANSI_V, kVK_ANSI_W, kVK_ANSI_X, kVK_ANSI_Y, kVK_ANSI_Z};
  static const unsigned short kDigits[10] = {kVK_ANSI_0, kVK_ANSI_1, kVK_ANSI_2, kVK_ANSI_3,
                                             kVK_ANSI_4, kVK_ANSI_5, kVK_ANSI_6, kVK_ANSI_7,
                                             kVK_ANSI_8, kVK_ANSI_9};
  if (c >= 'a' && c <= 'z') return *key = {kLetters[c - 'a'], false}, true;
  if (c >= 'A' && c <= 'Z') return *key = {kLetters[c - 'A'], true}, true;
  if (c >= '0' && c <= '9') return *key = {kDigits[c - '0'], false}, true;
  switch (c) {
    case ' ':
      return *key = {kVK_Space, false}, true;
    case '.':
      return *key = {kVK_ANSI_Period, false}, true;
    case '/':
      return *key = {kVK_ANSI_Slash, false}, true;
    case ':':
      return *key = {kVK_ANSI_Semicolon, true}, true;
    case '-':
      return *key = {kVK_ANSI_Minus, false}, true;
    case '\n':
      return *key = {kVK_Return, false}, true;
    case '\x1b':
      return *key = {kVK_Escape, false}, true;
    default:
      return false;
  }
}

NSEventModifierFlags CocoaFlags(uint32_t modifiers) {
  NSEventModifierFlags f = 0;
  if (modifiers & EVENTFLAG_SHIFT_DOWN) f |= NSEventModifierFlagShift;
  if (modifiers & EVENTFLAG_CONTROL_DOWN) f |= NSEventModifierFlagControl;
  if (modifiers & EVENTFLAG_ALT_DOWN) f |= NSEventModifierFlagOption;
  if (modifiers & EVENTFLAG_COMMAND_DOWN) f |= NSEventModifierFlagCommand;
  return f;
}

}  // namespace

std::vector<OwnWindowInfo> ListOwnTopLevelWindows() { return {}; }

// static
std::unique_ptr<SimulatedDrag> SimulatedDrag::Begin(CefWindowHandle, const DropPayload&,
                                                    const CefPoint&) {
  return nullptr;
}

CefPoint ClientToScreenPx(CefWindowHandle, const CefPoint& client_px) { return client_px; }

void PostKeyToOwnWindow(CefWindowHandle, int) {}

CefRect MonitorRectPx(CefWindowHandle) { return CefRect(); }

bool SetOwnWindowMinimized(CefWindowHandle, bool) { return false; }

std::string ProcessAppUserModelId() { return {}; }

bool ActivateOwnWindowForTest(CefWindowHandle window) {
  NSWindow* w = WindowOf(window);
  if (!w) return false;
  if (!NSApp.active) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    [NSApp activateIgnoringOtherApps:YES];
#pragma clang diagnostic pop
  }
  // A tab's own window being key is the window having the keys.
  if (KeyTarget(w) == w && !w.keyWindow) [w makeKeyAndOrderFront:nil];
  return NSApp.active && KeyTarget(w).keyWindow;
}

static NSWindow* __strong g_other_key_window = nil;

bool BeginOtherKeyWindowForTest() {
  if (!NSApp.active) return false;
  if (!g_other_key_window) {
    g_other_key_window = [[NSWindow alloc] initWithContentRect:NSMakeRect(120, 120, 240, 120)
                                                     styleMask:NSWindowStyleMaskTitled
                                                       backing:NSBackingStoreBuffered
                                                         defer:NO];
    g_other_key_window.releasedWhenClosed = NO;
    g_other_key_window.title = @"Veyra input test";
  }
  [g_other_key_window makeKeyAndOrderFront:nil];
  return g_other_key_window.keyWindow;
}

void EndOtherKeyWindowForTest(CefWindowHandle window) {
  [g_other_key_window close];
  g_other_key_window = nil;
  if (NSWindow* w = WindowOf(window)) [w makeKeyAndOrderFront:nil];
}

void PostClickToOwnWindow(CefWindowHandle window, const CefPoint& client_px) {
  NSWindow* w = WindowOf(window);
  if (!w) return;
  NSPoint loc = WindowPoint(w, client_px);
  w = HitWindow(w, &loc);
  const NSTimeInterval now = [NSProcessInfo processInfo].systemUptime;
  for (NSEventType type : {NSEventTypeLeftMouseDown, NSEventTypeLeftMouseUp}) {
    NSEvent* e = [NSEvent mouseEventWithType:type
                                    location:loc
                               modifierFlags:0
                                   timestamp:now
                                windowNumber:w.windowNumber
                                     context:nil
                                 eventNumber:0
                                  clickCount:1
                                    pressure:type == NSEventTypeLeftMouseDown ? 1.0f : 0.0f];
    if (e) [NSApp postEvent:e atStart:NO];
  }
}

void PostDoubleClickToOwnWindow(CefWindowHandle window, const CefPoint& client_px) {
  NSWindow* w = WindowOf(window);
  if (!w) return;
  NSPoint loc = WindowPoint(w, client_px);
  w = HitWindow(w, &loc);
  const NSTimeInterval now = [NSProcessInfo processInfo].systemUptime;
  for (int clicks : {1, 2}) {
    for (NSEventType type : {NSEventTypeLeftMouseDown, NSEventTypeLeftMouseUp}) {
      NSEvent* e = [NSEvent mouseEventWithType:type
                                      location:loc
                                 modifierFlags:0
                                     timestamp:now + (clicks - 1) * 0.12
                                  windowNumber:w.windowNumber
                                       context:nil
                                   eventNumber:0
                                    clickCount:clicks
                                      pressure:type == NSEventTypeLeftMouseDown ? 1.0f : 0.0f];
      if (e) [NSApp postEvent:e atStart:NO];
    }
  }
}

void PostKeysToOwnWindow(CefWindowHandle window, const std::string& text, uint32_t modifiers) {
  NSWindow* w = WindowOf(window);
  if (!w) return;
  w = KeyTarget(w);
  const NSTimeInterval now = [NSProcessInfo processInfo].systemUptime;
  for (char c : text) {
    Key key;
    if (!KeyFor(c, &key)) continue;
    NSEventModifierFlags flags = CocoaFlags(modifiers);
    if (key.shift) flags |= NSEventModifierFlagShift;
    NSString* chars = c == '\n' ? @"\r" : c == '\x1b' ? @"\x1b" : [NSString stringWithFormat:@"%c", c];
    // Without Shift (and as typed with Command: "l" for Cmd+L).
    NSString* plain = c == '\n' ? @"\r" : (c == ':' ? @";" : [chars lowercaseString]);
    if (flags & NSEventModifierFlagCommand) chars = plain;
    // Shift and a letter: both strings carry the capital, as a keyboard's
    // event does (the main menu matches Cmd+Shift+G by it, not Cmd+G).
    if ((flags & NSEventModifierFlagShift) && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) {
      chars = plain = [plain uppercaseString];
    }
    for (NSEventType type : {NSEventTypeKeyDown, NSEventTypeKeyUp}) {
      NSEvent* e = [NSEvent keyEventWithType:type
                                    location:NSZeroPoint
                               modifierFlags:flags
                                   timestamp:now
                                windowNumber:w.windowNumber
                                     context:nil
                                  characters:chars
                 charactersIgnoringModifiers:plain
                                   isARepeat:NO
                                     keyCode:key.code];
      if (e) [NSApp postEvent:e atStart:NO];
    }
  }
}

void PostRightClickToOwnWindow(CefWindowHandle window, const CefPoint& client_px) {
  NSWindow* w = WindowOf(window);
  if (!w) return;
  NSPoint loc = WindowPoint(w, client_px);
  w = HitWindow(w, &loc);
  const NSTimeInterval now = [NSProcessInfo processInfo].systemUptime;
  for (NSEventType type : {NSEventTypeRightMouseDown, NSEventTypeRightMouseUp}) {
    NSEvent* e = [NSEvent mouseEventWithType:type
                                    location:loc
                               modifierFlags:0
                                   timestamp:now
                                windowNumber:w.windowNumber
                                     context:nil
                                 eventNumber:0
                                  clickCount:1
                                    pressure:type == NSEventTypeRightMouseDown ? 1.0f : 0.0f];
    if (e) [NSApp postEvent:e atStart:NO];
  }
}

void PostMouseMoveToOwnWindow(CefWindowHandle window, const CefPoint& client_px) {
  NSWindow* w = WindowOf(window);
  if (!w) return;
  NSPoint loc = WindowPoint(w, client_px);
  w = HitWindow(w, &loc);
  NSEvent* e = [NSEvent mouseEventWithType:NSEventTypeMouseMoved
                                  location:loc
                             modifierFlags:0
                                 timestamp:[NSProcessInfo processInfo].systemUptime
                              windowNumber:w.windowNumber
                                   context:nil
                               eventNumber:0
                                clickCount:0
                                  pressure:0];
  if (e) [NSApp postEvent:e atStart:NO];
}

std::string DescribeTabWindowsForTest(CefWindowHandle window, CefWindowHandle container) {
  NSWindow* w = WindowOf(window);
  NSView* c = (__bridge NSView*)container;
  if (!w) return "{}";
  NSRect area = NSZeroRect;
  if (c.window == w) area = [w convertRectToScreen:[c convertRect:c.bounds toView:nil]];
  NSMutableArray* tabs = [NSMutableArray array];
  for (NSWindow* child in w.childWindows) {
    if (NSEqualRects(child.frame, NSZeroRect)) continue;
    NSMutableArray* sub = [NSMutableArray array];
    for (NSWindow* g in child.childWindows) {
      [sub addObject:@{
        @"visible" : @(g.visible),
        @"width" : @(NSWidth(g.frame)),
        @"height" : @(NSHeight(g.frame)),
        @"cls" : NSStringFromClass([g class])
      }];
    }
    const NSRect f = child.frame;
    const bool over = std::fabs(NSMinX(f) - NSMinX(area)) < 1 && std::fabs(NSMinY(f) - NSMinY(area)) < 1 &&
                      std::fabs(NSWidth(f) - NSWidth(area)) < 1 && std::fabs(NSHeight(f) - NSHeight(area)) < 1;
    [tabs addObject:@{
      @"view" : [NSString stringWithFormat:@"%p", child.contentView],
      @"visible" : @(child.visible),
      @"key" : @(child.keyWindow),
      @"main" : @(child.mainWindow),
      @"overArea" : @(over),
      @"shadow" : @(child.hasShadow),
      @"inWindowMenu" : @(!child.excludedFromWindowsMenu),
      @"cornerRadius" : @(child.contentView.layer.cornerRadius),
      @"x" : @(NSMinX(f)),
      @"y" : @(NSMinY(f)),
      @"width" : @(NSWidth(f)),
      @"height" : @(NSHeight(f)),
      @"onActiveSpace" : @(child.onActiveSpace),
      @"alpha" : @(child.alphaValue),
      @"ignoresMouse" : @(child.ignoresMouseEvents),
      @"children" : sub
    }];
  }
  BOOL key_look = w.keyWindow;
  SEL sel = NSSelectorFromString(@"hasKeyAppearance");
  if ([w respondsToSelector:sel]) key_look = reinterpret_cast<BOOL (*)(id, SEL)>(objc_msgSend)(w, sel);
  // Every other shown window of the app (bubbles, popups), for the log.
  NSMutableArray* others = [NSMutableArray array];
  for (NSWindow* o in NSApp.windows) {
    if (!o.visible || o == w || o.parentWindow == w) continue;
    NSString* parent = o.parentWindow ? NSStringFromClass([o.parentWindow class]) : @"";
    if (o.parentWindow.parentWindow == w) parent = @"tab-window";
    [others addObject:@{
      @"cls" : NSStringFromClass([o class]),
      @"view" : [NSString stringWithFormat:@"%p", o.contentView],
      @"x" : @(NSMinX(o.frame)),
      @"y" : @(NSMinY(o.frame)),
      @"level" : @(o.level),
      @"key" : @(o.keyWindow),
      @"width" : @(NSWidth(o.frame)),
      @"height" : @(NSHeight(o.frame)),
      @"parent" : parent
    }];
  }
  NSDictionary* out = @{
    @"others" : others,
    @"ownTabWindows" : @(OwnTabWindowCount(window)),
    @"appActive" : @(NSApp.active),
    @"key" : @(w.keyWindow),
    @"main" : @(w.mainWindow),
    @"keyLook" : @(key_look),
    @"miniaturized" : @(w.miniaturized),
    @"fullscreen" : @((w.styleMask & NSWindowStyleMaskFullScreen) != 0),
    @"area" : @[ @(NSMinX(area)), @(NSMinY(area)), @(NSWidth(area)), @(NSHeight(area)) ],
    @"tabWindows" : tabs
  };
  NSData* json = [NSJSONSerialization dataWithJSONObject:out options:0 error:nil];
  return json ? std::string(static_cast<const char*>(json.bytes), json.length) : "{}";
}

namespace {
id __strong g_menu_observer = nil;
NSMutableString* __strong g_shown_menus = nil;
NSString* __strong g_pick_title = nil;
}  // namespace

void PickMenuItemForTest(const std::string& title) {
  g_pick_title = title.empty() ? nil : [NSString stringWithUTF8String:title.c_str()];
}

void WatchMenusForTest(bool on, int close_after_ms) {
  NSNotificationCenter* center = [NSNotificationCenter defaultCenter];
  if (g_menu_observer) {
    [center removeObserver:g_menu_observer];
    g_menu_observer = nil;
  }
  if (!on) return;
  if (!g_shown_menus) g_shown_menus = [NSMutableString string];
  g_menu_observer = [center addObserverForName:NSMenuDidBeginTrackingNotification
                                        object:nil
                                         queue:nil
                                    usingBlock:^(NSNotification* note) {
                                      NSMenu* menu = note.object;
                                      if (![menu isKindOfClass:[NSMenu class]] || menu == NSApp.mainMenu) return;
                                      NSMutableArray<NSString*>* titles = [NSMutableArray array];
                                      for (NSMenuItem* item in menu.itemArray) {
                                        if (item.hidden) continue;
                                        [titles addObject:item.separatorItem ? @"-" : (item.title ?: @"")];
                                      }
                                      [g_shown_menus appendFormat:@"%@\n", [titles componentsJoinedByString:@"|"]];
                                      // The menu runs its own tracking loop; the main queue is
                                      // still served there (common run loop modes).
                                      NSMenu* __weak weak = menu;
                                      NSString* pick = g_pick_title;
                                      g_pick_title = nil;
                                      dispatch_after(dispatch_time(DISPATCH_TIME_NOW,
                                                                   static_cast<int64_t>(close_after_ms) * NSEC_PER_MSEC),
                                                     dispatch_get_main_queue(), ^{
                                                       NSMenu* m = weak;
                                                       const NSInteger index = pick ? [m indexOfItemWithTitle:pick] : -1;
                                                       if (index >= 0) [m performActionForItemAtIndex:index];
                                                       [m cancelTrackingWithoutAnimation];
                                                     });
                                    }];
}

std::string TakeShownMenusForTest() {
  if (!g_shown_menus) return {};
  std::string out = g_shown_menus.UTF8String ?: "";
  [g_shown_menus setString:@""];
  return out;
}

long PasteboardChangeCountForTest() { return static_cast<long>([NSPasteboard generalPasteboard].changeCount); }

std::string DescribePasteboardImageForTest() {
  NSPasteboard* pb = [NSPasteboard generalPasteboard];
  NSData* png = [pb dataForType:NSPasteboardTypePNG];
  NSBitmapImageRep* rep = png ? [[NSBitmapImageRep alloc] initWithData:png] : nil;
  if (!rep) return "none";
  const NSInteger w = rep.pixelsWide;
  const NSInteger h = rep.pixelsHigh;
  // The stored sample values (no color management: colorAtX:y: would
  // convert from the PNG's color profile).
  NSUInteger px[5] = {0, 0, 0, 0, 0};
  const bool rgb = rep.samplesPerPixel >= 3 && rep.samplesPerPixel <= 5 && rep.bitsPerSample == 8;
  if (rgb) [rep getPixel:px atX:w / 2 y:h / 2];
  const bool tiff = [pb dataForType:NSPasteboardTypeTIFF] != nil;
  char buf[96];
  snprintf(buf, sizeof(buf), "png=%ldx%ld tiff=%d rgb=%d,%d,%d", static_cast<long>(w), static_cast<long>(h),
           tiff ? 1 : 0, rgb ? static_cast<int>(px[0]) : -1, rgb ? static_cast<int>(px[1]) : -1,
           rgb ? static_cast<int>(px[2]) : -1);
  return buf;
}

std::string DescribeKeyFocusForTest(CefWindowHandle window) {
  NSWindow* w = WindowOf(window);
  if (!w) return "no-window";
  std::string tab_window;
  if (NSWindow* key = KeyTarget(w); key != w) {
    w = key;  // A tab's own window has the keys.
    tab_window = "tab-window ";
  }
  std::string out = std::string("active=") + (NSApp.active ? "1" : "0") + " key=" + (w.keyWindow ? "1" : "0") + " " +
                    tab_window + "responder=";
  NSResponder* r = w.firstResponder;
  if (r == w) return out + "window";
  if (!r) return out + "none";
  out += NSStringFromClass([r class]).UTF8String;
  if ([r isKindOfClass:[NSView class]]) {
    NSView* v = (NSView*)r;
    out += [v isDescendantOf:w.contentView] ? "(in-content)" : "(outside-content)";
    int depth = 0;
    for (NSView* p = v.superview; p && depth < 4; p = p.superview, ++depth) {
      out += std::string("<") + NSStringFromClass([p class]).UTF8String;
    }
  }
  return out;
}

}  // namespace veyra::platform
