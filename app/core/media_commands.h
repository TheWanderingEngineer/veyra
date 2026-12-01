// The media items of the Alloy-tab context menu (alloy_menu.h; every tab on
// macOS): Loop, Show Controls, Picture in Picture and Copy Image. CEF has no
// API for the media player actions Chromium's own menu runs
// (RenderFrameHost::ExecuteMediaPlayerActionAtLocation is not exposed), so:
//  - Loop / Show Controls / Picture in Picture run a small script on the
//    element at the click point (alloy_menu::MediaScript) in the top
//    document through the DevTools protocol (Runtime.evaluate with a user
//    gesture: requestPictureInPicture needs one). It reaches same-origin
//    frames and open shadow roots; for a cross-origin frame the script runs
//    in that frame instead (CefFrame::ExecuteJavaScript: no user gesture,
//    so Picture in Picture works there only while the right click's own
//    activation lasts, about 5 s).
//  - Copy Image fetches the image again in the page
//    (CefBrowserHost::DownloadImage, from the cache when it is there) and
//    puts it on the clipboard as PNG (vault::clipboard::WriteImage; on macOS
//    PNG and TIFF).
// UI thread. Covers: CTX-001 (macOS), KNOWN_GAPS #14

#pragma once

#include <functional>
#include <string>

#include "app/core/alloy_menu.h"
#include "include/cef_browser.h"
#include "include/cef_context_menu_handler.h"
#include "include/cef_frame.h"

namespace veyra::media_commands {

// The menu's view of CefContextMenuParams::GetMediaStateFlags.
alloy_menu::MediaState StateOf(int cef_media_flags);

// Runs alloy_menu::kMediaLoop / kMediaShowControls / kMediaPictureInPicture
// for the menu of |params| (read now: params live only during the menu
// callback). |done| (optional) gets the script's report (MediaScript) or an
// error.
void Run(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefRefPtr<CefContextMenuParams> params,
         int command, std::function<void(const std::string& report)> done = nullptr);

// Copies the image at |url| to the clipboard; |done| (optional) gets whether
// it did.
void CopyImage(CefRefPtr<CefBrowser> browser, const std::string& url, std::function<void(bool ok)> done = nullptr);

}  // namespace veyra::media_commands
