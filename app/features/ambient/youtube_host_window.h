// The native window the ambient player's hidden YouTube browser lives in
// (app/features/ambient/youtube_host.h): a top-level window of this process
// that is never shown and lies outside every monitor. It only gives the
// browser a parent: a CEF browser with a native window needs one, and a
// window that is never visible cannot be seen, focused, activated or found
// in the taskbar or the Alt+Tab list.
// (Whether the page counts as visible for Chromium is decided elsewhere:
// YoutubeHost::SetAwake.) Windows: youtube_host_window.cc (an off-screen,
// disabled tool window); macOS: youtube_host_window_mac.mm (a borderless
// NSWindow that is never ordered in; the handle is its content view). A stub
// elsewhere, where the YouTube sources then report an error.
//
// Covers: AMB-006

#pragma once

#include "include/cef_browser.h"

namespace veyra::ambient_host {

// The size of the player page. Each player is this big: YouTube picks the
// video quality by the player's size, so a small one keeps the stream (and
// the decoder's work) small.
inline constexpr int kHostWidth = 480;
inline constexpr int kHostHeight = 270;

// Creates the hidden parent window. Null if it cannot be made.
CefWindowHandle CreateHostWindow();
// Makes a browser a child of it, filling it.
void ConfigureBrowserWindow(CefWindowInfo& info, CefWindowHandle host);
// Destroys the window and the browser window inside it.
void DestroyHostWindow(CefWindowHandle host);
// Tests: the window exists and is not visible.
bool IsHostWindowHidden(CefWindowHandle host);

}  // namespace veyra::ambient_host
