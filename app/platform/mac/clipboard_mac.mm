// macOS clipboard for Veyra Vault and Stash (app/features/vault/clipboard.h). v1 stub, not built or tested on a Mac
// yet (the Mac was busy in this round): text and file URLs from NSPasteboard, text writes. Images (TIFF -> PNG
// through NSBitmapImageRep) are the follow-up for the Mac build.

#include "app/features/vault/clipboard.h"

#import <AppKit/AppKit.h>

namespace veyra::vault::clipboard {

Contents Read() {
  Contents c;
  NSPasteboard* pb = [NSPasteboard generalPasteboard];
  NSArray<NSURL*>* urls = [pb readObjectsForClasses:@[ [NSURL class] ]
                                            options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}];
  for (NSURL* url in urls) {
    if (url.fileURL && url.path) c.files.push_back(std::string(url.path.UTF8String));
  }
  if (c.files.empty()) {
    NSString* text = [pb stringForType:NSPasteboardTypeString];
    if (text) c.text = std::string(text.UTF8String);
  }
  return c;
}

bool WriteText(const std::string& utf8) {
  NSPasteboard* pb = [NSPasteboard generalPasteboard];
  [pb clearContents];
  return [pb setString:[NSString stringWithUTF8String:utf8.c_str()] forType:NSPasteboardTypeString];
}

bool WriteImage(const std::vector<uint8_t>& png) {
  NSPasteboard* pb = [NSPasteboard generalPasteboard];
  [pb clearContents];
  NSData* data = [NSData dataWithBytes:png.data() length:png.size()];
  return [pb setData:data forType:NSPasteboardTypePNG];
}

}  // namespace veyra::vault::clipboard
