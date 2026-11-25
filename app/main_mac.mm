// macOS entry point (browser process). Based on CEF's cefsimple sample; the
// helper processes start in process_helper_mac.cc.

#import <Cocoa/Cocoa.h>

#include "app/core/perf_markers.h"
#include "app/core/settings.h"
#include "app/core/veyra_app.h"
#include "app/core/veyra_window.h"
#include "include/cef_application_mac.h"
#include "include/wrapper/cef_helpers.h"
#include "include/wrapper/cef_library_loader.h"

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

@implementation VeyraAppDelegate
- (void)createApplication:(id)object {
  [[NSBundle mainBundle] loadNibNamed:@"MainMenu"
                                owner:NSApp
                      topLevelObjects:nil];
  [[NSApplication sharedApplication] setDelegate:self];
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
  // The macOS sandbox requires loading the framework at runtime.
  CefScopedLibraryLoader library_loader;
  if (!library_loader.LoadInMain()) return 1;

  CefMainArgs main_args(argc, argv);

  @autoreleasepool {
    [VeyraApplication sharedApplication];
    CHECK([NSApp isKindOfClass:[VeyraApplication class]]);

    CefRefPtr<CefCommandLine> command_line = CefCommandLine::CreateCommandLine();
    command_line->InitFromArgv(argc, argv);
    // Startup milestones for PERF-001/002 (only with --veyra-perf-markers).
    veyra::perf::Init(command_line);
    veyra::perf::Mark("main_entered");

    CefSettings settings;
    veyra::ConfigureCefSettings(settings, command_line);
#if !defined(CEF_USE_SANDBOX)
#error "Veyra requires the Chromium sandbox (USE_SANDBOX=ON), SEC-001."
#endif

    CefRefPtr<veyra::VeyraApp> app(new veyra::VeyraApp);
    if (!CefInitialize(main_args, settings, app.get(), nullptr)) {
      return CefGetExitCode();
    }

    VeyraAppDelegate* delegate = [[VeyraAppDelegate alloc] init];
    NSApp.delegate = delegate;
    [delegate performSelectorOnMainThread:@selector(createApplication:)
                               withObject:nil
                            waitUntilDone:NO];

    CefRunMessageLoop();
    CefShutdown();
    delegate = nil;
  }
  return veyra::BrowserExitCode();
}
