// macOS part of os_auth.h (LocalAuthentication, NSPasteboard). Covers: PWD-003
// Not compiled on Windows (features/*_mac.mm are macOS-only, app/CMakeLists.txt); not yet built on
// a Mac (docs/KNOWN_GAPS.md).

#include "app/features/passwords/os_auth.h"

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>
#import <LocalAuthentication/LocalAuthentication.h>

#include <dispatch/dispatch.h>

namespace veyra::passwords {

const char* ReauthPlatform() { return "mac"; }

void* ForegroundWindowOfThisProcess() { return nullptr; }

AuthResult AuthenticateUser(void* parent, const std::string& reason_utf8) {
  @autoreleasepool {
    LAContext* context = [[LAContext alloc] init];
    NSError* error = nil;
    if (![context canEvaluatePolicy:LAPolicyDeviceOwnerAuthentication error:&error]) {
      // No login password and no Touch ID: nothing to ask for.
      return error.code == LAErrorPasscodeNotSet ? AuthResult::kOk : AuthResult::kFailed;
    }
    NSString* reason = [NSString stringWithUTF8String:reason_utf8.c_str()];
    if (!reason) reason = @"show a saved password";
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    __block AuthResult result = AuthResult::kFailed;
    [context evaluatePolicy:LAPolicyDeviceOwnerAuthentication
            localizedReason:reason
                      reply:^(BOOL success, NSError* e) {
                        if (success) {
                          result = AuthResult::kOk;
                        } else if (e.code == LAErrorUserCancel || e.code == LAErrorAppCancel ||
                                   e.code == LAErrorSystemCancel) {
                          result = AuthResult::kCancelled;
                        }
                        dispatch_semaphore_signal(done);
                      }];
    dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
    return result;
  }
}

uint64_t CopyToClipboard(const std::string& text_utf8, bool sensitive) {
  @autoreleasepool {
    NSPasteboard* pb = [NSPasteboard generalPasteboard];
    [pb clearContents];
    NSString* text = [NSString stringWithUTF8String:text_utf8.c_str()];
    if (!text) return 0;
    NSMutableArray* types = [NSMutableArray arrayWithObject:NSPasteboardTypeString];
    if (sensitive) [types addObject:@"org.nspasteboard.ConcealedType"];
    [pb declareTypes:types owner:nil];
    if (![pb setString:text forType:NSPasteboardTypeString]) return 0;
    if (sensitive) [pb setString:@"" forType:@"org.nspasteboard.ConcealedType"];
    return static_cast<uint64_t>([pb changeCount]);
  }
}

void ClearClipboardIfUnchanged(uint64_t token) {
  @autoreleasepool {
    NSPasteboard* pb = [NSPasteboard generalPasteboard];
    if (token && static_cast<uint64_t>([pb changeCount]) == token) [pb clearContents];
  }
}

}  // namespace veyra::passwords
