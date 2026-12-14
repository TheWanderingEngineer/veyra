// Creating a tab's browser inside a window's tab container (ADR-0002).
//
// Windows, and Alloy-style tabs anywhere: CefBrowserHost::CreateBrowser as a
// native child of the container (platform::ConfigureTabWindow); CEF makes
// it Chrome style on Windows itself (it hosts the browser in a Views widget
// that is a child of the container window).
//
// macOS, Chrome-style tabs (platform::TabsAreOwnWindows): CEF refuses Chrome
// style for a browser with a native parent view, so Veyra does what CEF does
// on Windows: a frameless Chrome-style CefWindow holding exactly one
// Chrome-style BrowserView, created as a Views child widget of the browser
// window (CefWindowDelegate::GetParentWindow, an NSWindow child window); the
// platform keeps it over the container and shows only the active tab's
// (platform::SetTabWindowVisible). The browser's GetWindowHandle() is that
// window's content view. Spike and results: tools/spikes/mac_chrome_tabs,
// docs/adr/0002-cef-browser-style.md.

#pragma once

#include <functional>
#include <string>

#include "app/platform/tab_host.h"
#include "include/cef_client.h"
#include "include/cef_request_context.h"
#include "include/views/cef_window.h"

namespace veyra {

struct TabBrowserParams {
  // The browser window (owner of the own tab windows) and its container.
  CefRefPtr<CefWindow> window;
  const platform::TabContainer* container = nullptr;
  bool visible = false;  // Created shown (the active tab) or hidden.
  cef_runtime_style_t style = CEF_RUNTIME_STYLE_CHROME;
  CefRefPtr<CefClient> client;
  std::string url;
  CefBrowserSettings settings;
  CefRefPtr<CefDictionaryValue> extra_info;
  CefRefPtr<CefRequestContext> context;
  // Own tab windows only: the tab window got (true) or lost (false) the keys.
  std::function<void(bool active)> on_activation;
};

// Starts creating the browser; the client's OnAfterCreated follows in a later
// task in both cases. False if it cannot be created.
bool CreateTabBrowser(TabBrowserParams params);

}  // namespace veyra
