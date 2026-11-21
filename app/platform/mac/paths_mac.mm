#include "app/platform/paths.h"

#import <Foundation/Foundation.h>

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

}  // namespace veyra::platform
