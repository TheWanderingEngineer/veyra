// Page thumbnails on macOS (app/platform/thumbnail.h). Chromium draws the
// page in a remote layer (the GPU process's surface), so the app's own views
// cannot be read back; only the window server's composited copy has it.
// ScreenCaptureKit gives that copy of this app's own window without the
// screen recording permission when the window comes from
// +[SCShareableContent getCurrentProcessShareableContent...] (macOS 14.4+:
// "capture by current process without user consent via TCC"): no prompt,
// no entry in Privacy & Security. One screenshot (not a stream) per picture,
// already scaled by the window server to the picture's size; ImageIO encodes
// the JPEG. Memory only, like Windows. Older macOS: no pictures (the cards
// show the site's icon).
//
// Covers: TAB-008

#include "app/platform/thumbnail.h"

#import <AppKit/AppKit.h>
#import <ImageIO/ImageIO.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>

#include <algorithm>
#include <cmath>

#include <atomic>
#include <string>

#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra::platform {
namespace {

NSWindow* WindowOf(CefWindowHandle handle) {
  NSView* view = (__bridge NSView*)handle;
  return view.window;
}

// 32-bit BGRX rows, top-down (the layout CapturedPixels promises).
constexpr CGBitmapInfo kBgrx =
    static_cast<CGBitmapInfo>(kCGImageAlphaNoneSkipFirst) | static_cast<CGBitmapInfo>(kCGBitmapByteOrder32Little);

std::shared_ptr<CapturedPixels> PixelsOf(CGImageRef image) {
  if (!image) return nullptr;
  const size_t w = CGImageGetWidth(image);
  const size_t h = CGImageGetHeight(image);
  if (w < 16 || h < 16 || w > 8192 || h > 8192) return nullptr;
  auto out = std::make_shared<CapturedPixels>();
  out->width = static_cast<int>(w);
  out->height = static_cast<int>(h);
  out->bgrx.resize(w * h * 4);
  CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGContextRef ctx = CGBitmapContextCreate(out->bgrx.data(), w, h, 8, w * 4, space, kBgrx);
  CGColorSpaceRelease(space);
  if (!ctx) return nullptr;
  CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), image);
  CGContextRelease(ctx);
  return out;
}

// Why a capture failed, in the log (the first few times only).
std::atomic<int> g_failures_logged{0};
void LogFailure(const char* what, NSError* error) {
  if (g_failures_logged.fetch_add(1) >= 5) return;
  LOG(WARNING) << "TABSPLUS thumb mac: " << what
               << (error ? std::string(" (") + error.localizedDescription.UTF8String + ")" : std::string());
}

// |done| on the UI thread with |pixels|.
void Finish(const CaptureDone& done, std::shared_ptr<CapturedPixels> pixels) {
  CefPostTask(TID_UI, base::BindOnce([](CaptureDone done, std::shared_ptr<CapturedPixels> p) { done(std::move(p)); },
                                     done, std::move(pixels)));
}

}  // namespace

bool CanCaptureThumbnails() {
  if (@available(macOS 14.4, *)) return true;
  return false;
}

// The synchronous capture exists on Windows only.
bool CaptureWindowRegion(CefWindowHandle, const CefRect&, CapturedPixels*) { return false; }

void CaptureWindowRegionAsync(CefWindowHandle window, const CefRect& region_px, int max_width,
                              int max_height, CaptureDone done) {
  if (@available(macOS 14.4, *)) {
    NSWindow* w = WindowOf(window);
    if (!w || !w.visible || w.miniaturized || !w.contentView || region_px.width < 16 ||
        region_px.height < 16 || max_width <= 0 || max_height <= 0) {
      LogFailure("window not shown", nil);
      done(nullptr);
      return;
    }
    // The capture covers the window's frame; the region is in client pixels
    // (top-left of the content view): in frame points, top-left origin.
    const CGFloat s = w.backingScaleFactor > 0 ? w.backingScaleFactor : 1;
    NSView* content = w.contentView;
    const NSRect in_window = [content convertRect:content.bounds toView:nil];
    const CGFloat top = NSHeight(w.frame) - NSMaxY(in_window);
    CGRect source = CGRectMake(NSMinX(in_window) + region_px.x / s, top + region_px.y / s,
                               region_px.width / s, region_px.height / s);
    // Chrome-style tabs are child windows over the tab area (tab_host.h
    // TabsAreOwnWindows): the page is in the largest shown child window under
    // the region's center, not in this window's own pixels.
    const NSRect region_in_window =
        NSMakeRect(NSMinX(in_window) + region_px.x / s, NSMaxY(in_window) - (region_px.y + region_px.height) / s,
                   region_px.width / s, region_px.height / s);
    const NSRect region_on_screen = [w convertRectToScreen:region_in_window];
    const NSPoint center = NSMakePoint(NSMidX(region_on_screen), NSMidY(region_on_screen));
    NSWindow* page_window = nil;
    for (NSWindow* child in w.childWindows) {
      if (!child.visible || !NSPointInRect(center, child.frame)) continue;
      if (!page_window || NSWidth(child.frame) * NSHeight(child.frame) >
                              NSWidth(page_window.frame) * NSHeight(page_window.frame)) {
        page_window = child;
      }
    }
    if (page_window) {
      w = page_window;
      source = CGRectMake(NSMinX(region_on_screen) - NSMinX(w.frame), NSMaxY(w.frame) - NSMaxY(region_on_screen),
                          NSWidth(region_on_screen), NSHeight(region_on_screen));
    }
    // Never larger than the region's own pixels.
    const double scale = std::min({1.0, static_cast<double>(max_width) / region_px.width,
                                   static_cast<double>(max_height) / region_px.height});
    const size_t out_w = static_cast<size_t>(std::max(16L, std::lround(region_px.width * scale)));
    const size_t out_h = static_cast<size_t>(std::max(16L, std::lround(region_px.height * scale)));
    const CGWindowID window_id = static_cast<CGWindowID>(w.windowNumber);
    [SCShareableContent getCurrentProcessShareableContentWithCompletionHandler:^(
                            SCShareableContent* shareable, NSError* error) {
      SCWindow* target = nil;
      for (SCWindow* candidate in shareable.windows) {
        if (candidate.windowID == window_id) {
          target = candidate;
          break;
        }
      }
      if (!target || error) {
        LogFailure(error ? "no shareable content" : "own window not in the shareable content", error);
        Finish(done, nullptr);
        return;
      }
      SCContentFilter* filter = [[SCContentFilter alloc] initWithDesktopIndependentWindow:target];
      SCStreamConfiguration* config = [[SCStreamConfiguration alloc] init];
      config.sourceRect = source;
      config.width = out_w;
      config.height = out_h;
      config.showsCursor = NO;
      config.ignoreShadowsSingleWindow = YES;
      [SCScreenshotManager captureImageWithFilter:filter
                                    configuration:config
                                completionHandler:^(CGImageRef image, NSError* capture_error) {
                                  if (capture_error || !image) LogFailure("screenshot failed", capture_error);
                                  Finish(done, capture_error ? nullptr : PixelsOf(image));
                                }];
    }];
    return;
  }
  done(nullptr);
}

std::string EncodeThumbnailJpeg(const CapturedPixels& pixels, int max_width, int max_height, int quality) {
  const int w = pixels.width;
  const int h = pixels.height;
  if (w <= 0 || h <= 0 || max_width <= 0 || max_height <= 0 ||
      pixels.bgrx.size() != static_cast<size_t>(w) * h * 4) {
    return {};
  }
  const double scale = std::min({1.0, static_cast<double>(max_width) / w, static_cast<double>(max_height) / h});
  const size_t out_w = static_cast<size_t>(std::max(1L, std::lround(w * scale)));
  const size_t out_h = static_cast<size_t>(std::max(1L, std::lround(h * scale)));
  CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  // The pixels as an image (no copy while the context lives), then, if
  // larger than the picture, drawn smaller.
  CGContextRef source = CGBitmapContextCreate(const_cast<uint8_t*>(pixels.bgrx.data()), w, h, 8,
                                              static_cast<size_t>(w) * 4, space, kBgrx);
  CGImageRef image = source ? CGBitmapContextCreateImage(source) : nullptr;
  if (image && (out_w != static_cast<size_t>(w) || out_h != static_cast<size_t>(h))) {
    CGContextRef small = CGBitmapContextCreate(nullptr, out_w, out_h, 8, out_w * 4, space, kBgrx);
    CGImageRef scaled = nullptr;
    if (small) {
      CGContextSetInterpolationQuality(small, kCGInterpolationHigh);
      CGContextDrawImage(small, CGRectMake(0, 0, out_w, out_h), image);
      scaled = CGBitmapContextCreateImage(small);
      CGContextRelease(small);
    }
    CGImageRelease(image);
    image = scaled;
  }
  std::string out;
  if (image) {
    CFMutableDataRef data = CFDataCreateMutable(nullptr, 0);
    CGImageDestinationRef dest = CGImageDestinationCreateWithData(data, CFSTR("public.jpeg"), 1, nullptr);
    if (dest) {
      NSDictionary* props = @{
        (__bridge NSString*)kCGImageDestinationLossyCompressionQuality : @(std::clamp(quality, 1, 100) / 100.0)
      };
      CGImageDestinationAddImage(dest, image, (__bridge CFDictionaryRef)props);
      if (CGImageDestinationFinalize(dest)) {
        out.assign(reinterpret_cast<const char*>(CFDataGetBytePtr(data)), CFDataGetLength(data));
      }
      CFRelease(dest);
    }
    CFRelease(data);
    CGImageRelease(image);
  }
  if (source) CGContextRelease(source);
  CGColorSpaceRelease(space);
  return out;
}

}  // namespace veyra::platform
