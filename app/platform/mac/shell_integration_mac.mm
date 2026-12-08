// macOS shell integration. Default-browser registration (ONB-002) is not
// built yet: it will use Launch Services (LSSetDefaultHandlerForURLScheme
// shows the system prompt); until then Veyra reports that it cannot be made
// the default here. The registry/jump-list functions are Windows concepts.
// The external-app confirmation (mailto / news links) is an NSAlert.

#include "app/platform/shell_integration.h"

#import <AppKit/AppKit.h>

#include <signal.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <climits>
#include <cstdlib>

#include "include/base/cef_logging.h"
#include "veyra_build_config.h"

namespace veyra::platform {

bool ShellIntegrationSupported() { return false; }
std::string UserChoiceProgId(const std::string&, const std::string&) { return {}; }
std::string ReadUserRegistryString(const std::string&, const std::string&) { return {}; }
bool UserRegistryValueExists(const std::string&, const std::string&) { return false; }
bool OpenDefaultAppsSettings() { return false; }
bool WriteRegistration(const shell::RegistrationPlan&) { return false; }
bool RemoveRegistration(const shell::RegistrationPlan&) { return false; }
void NotifyAssociationsChanged() {}
void SetProcessAppUserModelId(const std::string&) {}
bool UpdateJumpList(const std::string&, const std::string&, const std::vector<shell::JumpTask>&) {
  return false;
}
// Chromium's process singleton on macOS (and Linux) is the symlink
// <root>/SingletonLock whose target is "<host name>-<pid>" of the running
// browser. In use while that process lives on this machine.
bool IsUserDataRootInUse(const std::string& root) {
  if (root.empty()) return false;
  char target[PATH_MAX] = {};
  const ssize_t n = readlink((root + "/SingletonLock").c_str(), target, sizeof(target) - 1);
  if (n <= 0) return false;
  const std::string value(target, static_cast<size_t>(n));
  const size_t dash = value.rfind('-');
  if (dash == std::string::npos || dash + 1 >= value.size()) return false;
  char host[256] = {};
  if (gethostname(host, sizeof(host) - 1) != 0 || value.substr(0, dash) != host) return false;
  char* end = nullptr;
  const long pid = std::strtol(value.c_str() + dash + 1, &end, 10);
  if (!end || *end != 0 || pid <= 0 || pid == getpid()) return false;
  return kill(static_cast<pid_t>(pid), 0) == 0 || errno == EPERM;
}

namespace {
std::atomic<bool> g_external_prompt_open{false};

#if VEYRA_TEST_HOOKS
// --veyra-test-external-answer=<cancel|open> (test builds): the answer a
// test gives the confirmation, or nil.
NSString* TestExternalAnswer() {
  for (NSString* arg in [NSProcessInfo processInfo].arguments) {
    if ([arg hasPrefix:@"--veyra-test-external-answer="]) {
      return [arg substringFromIndex:[@"--veyra-test-external-answer=" length]];
    }
  }
  return nil;
}
#endif
}  // namespace

bool ConfirmAndOpenExternalUrl(const std::string& title, const std::string& message,
                               const std::string& url) {
  bool expected = false;
  if (!g_external_prompt_open.compare_exchange_strong(expected, true)) return false;
  NSString* ns_title = [NSString stringWithUTF8String:title.c_str()] ?: @"";
  NSString* ns_message = [NSString stringWithUTF8String:message.c_str()] ?: @"";
  NSURL* link = [NSURL URLWithString:[NSString stringWithUTF8String:url.c_str()] ?: @""];
  const std::string scheme = link.scheme ? std::string(link.scheme.UTF8String) : std::string();
  // AppKit only on the main thread (CEF's UI thread on macOS).
  dispatch_async(dispatch_get_main_queue(), ^{
    NSAlert* alert = [[NSAlert alloc] init];
    alert.alertStyle = NSAlertStyleWarning;
    alert.messageText = ns_title;
    alert.informativeText = ns_message;
    [alert addButtonWithTitle:@"Cancel"];  // First: the default (Return, Esc).
    [alert addButtonWithTitle:@"Open"];
    void (^answered)(NSModalResponse) = ^(NSModalResponse response) {
      const bool open = response == NSAlertSecondButtonReturn;
      LOG(WARNING) << "privacy: external " << scheme << " link " << (open ? "opened by the user" : "declined");
      if (open && link && ![[NSWorkspace sharedWorkspace] openURL:link]) {
        LOG(WARNING) << "privacy: no app opened the " << scheme << " link";
      }
      g_external_prompt_open.store(false);
    };
    NSWindow* parent = NSApp.keyWindow ?: NSApp.mainWindow;
    if (parent && parent.isVisible && !parent.attachedSheet) {
      [alert beginSheetModalForWindow:parent completionHandler:answered];
    } else {
      answered([alert runModal]);
      return;
    }
#if VEYRA_TEST_HOOKS
    if (NSString* answer = TestExternalAnswer()) {
      const NSModalResponse response =
          [answer isEqualToString:@"open"] ? NSAlertSecondButtonReturn : NSAlertFirstButtonReturn;
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_main_queue(), ^{
        [parent endSheet:alert.window returnCode:response];
      });
    }
#endif
  });
  return true;
}

void WatchSessionEnd(std::function<void()> on_end) {
  // Log out / restart / shut down: sent before macOS asks the app to quit
  // (terminate:, which closes every window as Quit does). Saving here keeps
  // the session even if the system ends Veyra before its windows closed.
  static id observer = nil;
  if (observer) [[NSWorkspace sharedWorkspace].notificationCenter removeObserver:observer];
  __block std::function<void()> callback = std::move(on_end);
  observer = [[NSWorkspace sharedWorkspace].notificationCenter
      addObserverForName:NSWorkspaceWillPowerOffNotification
                  object:nil
                   queue:[NSOperationQueue mainQueue]
              usingBlock:^(NSNotification*) {
                std::function<void()> run = std::move(callback);
                callback = nullptr;
                if (run) run();
              }];
}

}  // namespace veyra::platform
