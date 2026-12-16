// THM-004 on macOS: NSColor.controlAccentColor and NSSystemColorsDidChangeNotification.
#include "app/features/settings/system_accent.h"

#import <AppKit/AppKit.h>

#include <cmath>

namespace veyra::settings::internal {

std::optional<uint32_t> ReadPlatformAccent() {
  @autoreleasepool {
    NSColor* color = [[NSColor controlAccentColor] colorUsingColorSpace:[NSColorSpace sRGBColorSpace]];
    if (!color) return std::nullopt;
    const auto byte = [](CGFloat v) {
      return static_cast<uint32_t>(std::lround(std::fmin(1.0, std::fmax(0.0, static_cast<double>(v))) * 255));
    };
    return (byte(color.redComponent) << 16) | (byte(color.greenComponent) << 8) | byte(color.blueComponent);
  }
}

void StartPlatformAccentWatch() {
  // Lives as long as the process (one observer); delivered on the main (UI) thread.
  [[NSNotificationCenter defaultCenter] addObserverForName:NSSystemColorsDidChangeNotification
                                                    object:nil
                                                     queue:[NSOperationQueue mainQueue]
                                                usingBlock:^(NSNotification*) {
                                                  NotifySystemAccentChanged();
                                                }];
}

}  // namespace veyra::settings::internal
