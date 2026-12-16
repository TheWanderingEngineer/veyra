// macOS entry point (browser process). Based on CEF's cefsimple sample; the
// helper processes start in process_helper_mac.cc.
//
// The menu bar (no nib) is app/features/menubar/menu_bar_mac.mm (UI-051, OSM-001): the application menu, File,
// Edit, View, History, Bookmarks, Profiles, Tab, Window and Help. Its Edit actions are the standard responder
// actions, so Cmd+C / Cmd+V / Cmd+Z work in text fields (Chromium sends key equivalents the page did not handle
// back to the main menu); Veyra's own items run commands in the most recently active window, with the keys the
// commands registry binds on macOS, so a shortcut works whether the page, the sidebar or the menu gets it.

#import <Cocoa/Cocoa.h>

#include <cstdlib>
#include <string>
#include <vector>

#include "app/core/perf_markers.h"
#include "app/core/settings.h"
#include "app/core/veyra_app.h"
#include "app/core/veyra_window.h"
#include "app/features/agent/agent_stdio.h"
#include "app/features/menubar/menu_bar_mac.h"
#include "app/platform/update_platform.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_application_mac.h"
#include "include/cef_command_line.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "include/wrapper/cef_library_loader.h"
#include "veyra_build_config.h"

@interface VeyraAppDelegate : NSObject <NSApplicationDelegate>
- (void)createApplication:(id)object;
- (void)tryToTerminateApplication:(NSApplication*)app;
@end

@interface VeyraApplication : NSApplication <CefAppProtocol> {
 @private
  BOOL handlingSendEvent_;
}
@end

@implementation VeyraApplication
- (BOOL)isHandlingSendEvent {
  return handlingSendEvent_;
}

- (void)setHandlingSendEvent:(BOOL)handlingSendEvent {
  handlingSendEvent_ = handlingSendEvent;
}

- (void)sendEvent:(NSEvent*)event {
  CefScopedSendingEvent sendingEventScoper;
  [super sendEvent:event];
}

- (void)terminate:(id)sender {
  VeyraAppDelegate* delegate = static_cast<VeyraAppDelegate*>([NSApp delegate]);
  [delegate tryToTerminateApplication:self];
  // The application exits on its own once all windows have closed.
}
@end

namespace {

#if VEYRA_TEST_HOOKS
// --veyra-test-keys=<ms>:<keys>[;<ms>:<keys>...] (test builds): after <ms>
// from startup, a key press such as "cmd+comma", "cmd+q", "cmd+shift+n" or
// "ctrl+cmd+f" is posted to this application's own event queue (never
// global input), so it takes the real path: key window, Chromium, Veyra's
// shortcuts, then the main menu's key equivalents.
struct TestKey {
  unsigned short code;
  const char* name;
  const char* chars;
};
constexpr TestKey kTestKeys[] = {
    {0, "a", "a"},  {8, "c", "c"},  {9, "v", "v"},  {7, "x", "x"},  {6, "z", "z"},
    {12, "q", "q"}, {13, "w", "w"}, {17, "t", "t"}, {45, "n", "n"}, {3, "f", "f"},
    {15, "r", "r"}, {46, "m", "m"}, {37, "l", "l"}, {14, "e", "e"}, {43, "comma", ","},
};

void PostTestKey(const std::string& spec) {
  NSEventModifierFlags flags = 0;
  std::string key = spec;
  for (;;) {
    const size_t plus = key.find('+');
    if (plus == std::string::npos) break;
    const std::string mod = key.substr(0, plus);
    key = key.substr(plus + 1);
    if (mod == "cmd") flags |= NSEventModifierFlagCommand;
    if (mod == "ctrl") flags |= NSEventModifierFlagControl;
    if (mod == "alt") flags |= NSEventModifierFlagOption;
    if (mod == "shift") flags |= NSEventModifierFlagShift;
  }
  for (const TestKey& k : kTestKeys) {
    if (key != k.name) continue;
    NSWindow* target = NSApp.keyWindow ?: NSApp.mainWindow ?: NSApp.orderedWindows.firstObject;
    NSString* chars = [NSString stringWithUTF8String:k.chars];
    for (NSEventType type : {NSEventTypeKeyDown, NSEventTypeKeyUp}) {
      NSEvent* e = [NSEvent keyEventWithType:type
                                    location:NSZeroPoint
                               modifierFlags:flags
                                   timestamp:[NSProcessInfo processInfo].systemUptime
                                windowNumber:target.windowNumber
                                     context:nil
                                  characters:chars
                 charactersIgnoringModifiers:chars
                                   isARepeat:NO
                                     keyCode:k.code];
      if (e) [NSApp postEvent:e atStart:NO];
    }
    LOG(WARNING) << "MACKEYS posted " << spec << " to window " << static_cast<long>(target.windowNumber)
                 << (NSApp.isActive ? "" : " (app not active)");
    return;
  }
  LOG(WARNING) << "MACKEYS unknown key " << spec;
}

// "<ms>:click:<x>,<y>": a left click at window point x,y (top-left origin,
// points) of the frontmost window, posted the same way.
void PostTestClick(const std::string& at) {
  NSWindow* w = NSApp.keyWindow ?: NSApp.mainWindow ?: NSApp.orderedWindows.firstObject;
  const size_t comma = at.find(',');
  if (!w || comma == std::string::npos) return;
  const NSPoint loc = NSMakePoint(std::atof(at.substr(0, comma).c_str()),
                                  NSHeight(w.frame) - std::atof(at.substr(comma + 1).c_str()));
  for (NSEventType type : {NSEventTypeLeftMouseDown, NSEventTypeLeftMouseUp}) {
    NSEvent* e = [NSEvent mouseEventWithType:type
                                    location:loc
                               modifierFlags:0
                                   timestamp:[NSProcessInfo processInfo].systemUptime
                                windowNumber:w.windowNumber
                                     context:nil
                                 eventNumber:0
                                  clickCount:1
                                    pressure:type == NSEventTypeLeftMouseDown ? 1.0f : 0.0f];
    if (e) [NSApp postEvent:e atStart:NO];
  }
  LOG(WARNING) << "MACKEYS clicked " << at;
}

void RunTestInput(const std::string& spec) {
  if (spec.rfind("click:", 0) == 0) return PostTestClick(spec.substr(6));
  PostTestKey(spec);
}

void ScheduleTestKeys(const std::string& list) {
  size_t start = 0;
  while (start < list.size()) {
    size_t end = list.find(';', start);
    if (end == std::string::npos) end = list.size();
    const std::string item = list.substr(start, end - start);
    start = end + 1;
    const size_t colon = item.find(':');
    if (colon == std::string::npos) continue;
    const int64_t delay = std::atoll(item.substr(0, colon).c_str());
    CefPostDelayedTask(TID_UI, base::BindOnce(&RunTestInput, item.substr(colon + 1)), delay);
  }
}
#endif  // VEYRA_TEST_HOOKS

}  // namespace

@implementation VeyraAppDelegate
- (void)createApplication:(id)object {
  // No "Enter Full Screen" or window-tab items added by AppKit: Veyra has
  // its own full screen item and its own tabs.
  // REL-012: no AppKit window restoration either. Veyra restores its own
  // session (SES-001/012); after Veyra had crashed, AppKit's restoration
  // asked "reopen windows?" in a modal alert at the next launch, which held
  // the app (no quit, no window) until someone answered it. Registration
  // defaults live in memory only: nothing is written to the user's defaults.
  [[NSUserDefaults standardUserDefaults] registerDefaults:@{
    @"NSFullScreenMenuItemEverywhere" : @NO,
    @"ApplePersistenceIgnoreState" : @YES,
    @"NSQuitAlwaysKeepsWindows" : @NO,
    // The Edit menu has its own Emoji & Symbols item (and no dictation item: AppKit would add both).
    @"NSDisabledCharacterPaletteMenuItem" : @YES,
    @"NSDisabledDictationMenuItem" : @YES,
  }];
  NSWindow.allowsAutomaticWindowTabbing = NO;
  veyra::menubar::InstallMainMenu();
  [[NSApplication sharedApplication] setDelegate:self];
#if VEYRA_TEST_HOOKS
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  if (cl->HasSwitch("veyra-test-keys")) ScheduleTestKeys(cl->GetSwitchValue("veyra-test-keys").ToString());
#endif
}

- (void)tryToTerminateApplication:(NSApplication*)app {
  veyra::VeyraWindow::CloseAll();
}

- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)sender {
  return NSTerminateNow;
}

- (BOOL)applicationShouldHandleReopen:(NSApplication*)app
                    hasVisibleWindows:(BOOL)flag {
  if (!flag) veyra::VeyraWindow::Create();
  return NO;
}

- (BOOL)applicationSupportsSecureRestorableState:(NSApplication*)app {
  return YES;
}
@end

int main(int argc, char* argv[]) {
  // AGT-001: "Veyra --mcp-stdio" relays an MCP client's stdio to the running Veyra; no CEF, no window.
  {
    std::vector<std::string> args(argv, argv + argc);
    if (veyra::agent::IsStdioShim(args)) return veyra::agent::RunStdioShim(args);
  }
  // The macOS sandbox requires loading the framework at runtime.
  CefScopedLibraryLoader library_loader;
  if (!library_loader.LoadInMain()) return 1;

  CefMainArgs main_args(argc, argv);

  @autoreleasepool {
    [VeyraApplication sharedApplication];
    CHECK([NSApp isKindOfClass:[VeyraApplication class]]);
  }

  // Quitting (Cmd+Q, the last window closed, app.quit, SIGTERM) used to end
  // in SIGTRAP (exit 133): objects autoreleased into main's pool while
  // Chromium ran (views, windows and the like that call into CEF when they
  // go away) were released by the pool after CefShutdown. Everything that
  // touches CEF now lives and is released inside this inner pool, before
  // CefShutdown.
  VeyraAppDelegate* delegate = nil;
  @autoreleasepool {
    CefRefPtr<CefCommandLine> command_line = CefCommandLine::CreateCommandLine();
    command_line->InitFromArgv(argc, argv);
    // Startup milestones for PERF-001/002 (only with --veyra-perf-markers).
    veyra::perf::Init(command_line);
    veyra::perf::Mark("main_entered");

    CefSettings settings;
    veyra::ConfigureCefSettings(settings, command_line);
    // An update downloaded earlier waits (UPD-003): the updater helper
    // installs it once this process has exited and starts Veyra again.
    bool update_any_folder = false;
#if VEYRA_UPDATE_TEST_HOOKS
    update_any_folder = command_line->HasSwitch("veyra-update-test-any-folder");
#endif
    if (veyra::platform::MacHandOffToUpdater(argc, argv, veyra::RunUserDataRoot(),
                                             update_any_folder)) {
      return 0;
    }
#if !defined(CEF_USE_SANDBOX)
#error "Veyra requires the Chromium sandbox (USE_SANDBOX=ON), SEC-001."
#endif

    CefRefPtr<veyra::VeyraApp> app(new veyra::VeyraApp);
    if (!CefInitialize(main_args, settings, app.get(), nullptr)) {
      return CefGetExitCode();
    }

    delegate = [[VeyraAppDelegate alloc] init];
    NSApp.delegate = delegate;
    [delegate performSelectorOnMainThread:@selector(createApplication:)
                               withObject:nil
                            waitUntilDone:NO];

    CefRunMessageLoop();
  }
  CefShutdown();
  @autoreleasepool {
    NSApp.delegate = nil;
    delegate = nil;
  }
  return veyra::BrowserExitCode();
}
