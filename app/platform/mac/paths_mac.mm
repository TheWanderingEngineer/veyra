#include "app/platform/paths.h"

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>

#include <cstdlib>

namespace veyra::platform {

std::string UserDataRoot() {
  @autoreleasepool {
    NSArray<NSString*>* dirs = NSSearchPathForDirectoriesInDomains(
        NSApplicationSupportDirectory, NSUserDomainMask, YES);
    if (dirs.count == 0) return {};
    NSString* root = [dirs[0] stringByAppendingPathComponent:@"Veyra"];
    return std::string(root.UTF8String);
  }
}

std::string CrashReportsDir(const std::string& root) {
  // CEF points Crashpad's database at root_cache_path itself (DIR_CRASH_DUMPS
  // = the user data root): reports are <root>/{new,pending,completed}/*.dmp.
  // REL-011 reads only those subfolders (reliability::kCrashDumpFolders).
  return root;
}

bool OpenFolder(const std::string& folder) {
  @autoreleasepool {
    NSString* path = [NSString stringWithUTF8String:folder.c_str()];
    return path && [[NSWorkspace sharedWorkspace] openURL:[NSURL fileURLWithPath:path]];
  }
}

bool RevealFile(const std::string& file) {
  @autoreleasepool {
    NSString* path = [NSString stringWithUTF8String:file.c_str()];
    if (!path) return false;
    [[NSWorkspace sharedWorkspace] activateFileViewerSelectingURLs:@[ [NSURL fileURLWithPath:path] ]];
    return true;
  }
}

}  // namespace veyra::platform
