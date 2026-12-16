// Link preview (WS-001), renderer side: with the setting tabs.linkPreview on
// "alt" or "longpress", an Alt+click on a link, or a press held still on it
// for about half a second, opens the browser's link preview instead of what
// the page or Blink would do (Alt+click downloads the link). Installed in the
// main world of http(s) top frames before page scripts run, with the
// browser's own functions captured then (like link_click_renderer.cc), and
// trusted events only. The mode comes with the tab's creation (extra info
// kLinkPreviewModeKey) and with every change of the setting
// (kLinkPreviewModeMessage); "shift" (Chromium's Shift+click, handled in the
// browser process) and "off" do nothing here.
//
// Covers: WS-001

#pragma once

#include "include/cef_browser.h"
#include "include/cef_frame.h"
#include "include/cef_process_message.h"
#include "include/cef_v8.h"
#include "include/cef_values.h"

namespace veyra {

// renderer -> browser: [href] (the link to preview).
inline constexpr char kLinkPreviewMessage[] = "veyra.linkPreview";
// browser -> renderer: [mode] ("shift", "alt", "longpress", "off").
inline constexpr char kLinkPreviewModeMessage[] = "veyra.linkPreviewMode";
// Tab creation extra info: the mode (string).
inline constexpr char kLinkPreviewModeKey[] = "veyra.linkPreviewMode";
// How long a press must be held still on a link.
inline constexpr int kLinkPreviewLongPressMs = 500;

void LinkPreviewBrowserCreated(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDictionaryValue> extra_info);
void LinkPreviewBrowserDestroyed(CefRefPtr<CefBrowser> browser);
void InstallLinkPreviewWatch(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                             CefRefPtr<CefV8Context> context);
void ReleaseLinkPreviewWatch(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context);
// kLinkPreviewModeMessage; true if |message| was one.
bool HandleLinkPreviewMessage(CefRefPtr<CefBrowser> browser, CefRefPtr<CefProcessMessage> message);

}  // namespace veyra
