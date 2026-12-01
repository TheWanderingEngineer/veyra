// macOS clipboard for Veyra Vault and Stash (app/features/vault/clipboard.h). v1 stub, not built or tested on a Mac
// yet (the Mac was busy in this round): text and file URLs from NSPasteboard, text writes. Images (TIFF -> PNG
// through NSBitmapImageRep) are the follow-up for the Mac build. Image writes (PNG + TIFF) are used and checked by
// the context menu's "Copy Image" (MODE=menu tests/window/mac_input_e2e_mac.sh).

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

// PNG and TIFF (the type older apps read; Chrome writes both too). Used by
// Stash and by the context menu's "Copy Image" (app/core/media_commands.h).
bool WriteImage(const std::vector<uint8_t>& png) {
  if (png.empty()) return false;
  NSData* data = [NSData dataWithBytes:png.data() length:png.size()];
  NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithData:data];
  NSData* tiff = rep ? [rep TIFFRepresentation] : nil;
  NSPasteboard* pb = [NSPasteboard generalPasteboard];
  [pb clearContents];
  const bool ok = [pb setData:data forType:NSPasteboardTypePNG];
  if (tiff) [pb setData:tiff forType:NSPasteboardTypeTIFF];
  return ok;
}

}  // namespace veyra::vault::clipboard
