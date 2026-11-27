// Page canvas fallback (THM-001, EXT-003): pages that paint no background of
// their own are drawn on the canvas color Chrome would use.
//
// Why: in CEF's Chrome style, a page's base background is transparent (CEF
// hides ContentsWebView's theme background and the renderer then paints no
// base color; CefBrowserSettings.background_color has no effect there), so a
// page without a background shows whatever the browser view has behind it:
// Chromium's toolbar color, white with Veyra's light theme but #1f1f1f with
// the dark one. Light-only pages such as Google Translate's extension popup
// then showed their grey text on dark grey (owner's report 2026-11-27).
// Chrome draws such pages on white (or on #121212 when the page itself opts
// into a dark color-scheme).
//
// What: a small script in the page's main frame enables one weak style rule,
// `:root { background-color: Canvas }` in a cascade layer (any rule of the
// page wins), only while the theme prefers dark and neither the root element
// nor <body> has a background color or image. `Canvas` is white for pages
// with a light (default) color-scheme and dark for pages that opt into a
// dark one, so pages look the way their authors designed them, as in Chrome.
// Nothing is auto-darkened or inverted. Veyra's own pages are left alone
// (they declare their colors).
//
// Cost: in the light theme the script only listens for a theme change. In
// the dark theme checks run at most once per animation frame and measure
// styles only when a cheap key (html/body class, style, bgcolor, style sheet
// count) is new; html/body attribute watching stops 10 s after load without
// changes; a page that keeps dropping the sheet gets it back at most three
// times. Measured by the extpopup self-test (1000 class toggles with and
// without the script).
//
// Covers: THM-001, EXT-003, EXT-005

#pragma once

#include <string_view>

namespace veyra {

// Main frames that get the fallback: web pages (http, https, file, data) and
// extension pages (chrome-extension: popups, options pages, extension tabs).
// Not veyra:// (Veyra's pages), chrome:// / devtools:// (Chromium's own
// pages theme themselves) or about:.
bool WantsCanvasFallback(std::string_view url);

// The script (runs in the page's main world, before the page's own scripts).
const char* CanvasFallbackScript();

}  // namespace veyra
