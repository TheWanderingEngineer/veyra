// How agent tools reach into a tab's page (AGT-011): DevTools protocol calls on the tab's own browser
// (CefBrowserHost::ExecuteDevToolsMethod, no DevTools window), scripts in an isolated world of the main frame
// (page_script.h), and input as DevTools Input.* events sent to that page only: never OS-level input, so
// nothing reaches the owner's desktop, other apps or other tabs. UI thread.

#pragma once

#include <functional>
#include <string>

#include "app/features/agent/core/page_rules.h"
#include "include/cef_browser.h"
#include "include/cef_values.h"

namespace veyra::agent {

class ToolContext;

// One DevTools call with a timeout: |done| gets the result (null on an error, a timeout or a closed page).
using CdpDone = std::function<void(CefRefPtr<CefDictionaryValue> result)>;
void Cdp(CefRefPtr<CefBrowser> browser, const std::string& method, CefRefPtr<CefDictionaryValue> params,
         int timeout_ms, CdpDone done);

// Runs |expression| in the agent's isolated world of the tab's main frame, after the page library
// (globalThis.__va, page_script.h). Promises are awaited; the value comes back by value. |error| is the
// exception's message ("" on success). The world (and with it the refs) lives as long as the document.
using EvalDone = std::function<void(CefRefPtr<CefValue> value, std::string error)>;
void EvalInPage(CefRefPtr<CefBrowser> browser, int tab_id, const std::string& expression, int timeout_ms,
                EvalDone done);
// Forgets the world of a closed tab.
void ForgetPage(int tab_id);

// The selected text of a tab (ToolContext::GetSelection): at most |max_bytes|.
void SelectionOf(CefRefPtr<CefBrowser> browser, int tab_id, size_t max_bytes,
                 std::function<void(std::string text, std::string error)> done);

// ---- Input (DevTools Input.* events on this page only). Coordinates: CSS pixels in the viewport.
using InputDone = std::function<void(bool ok)>;
void MouseClick(CefRefPtr<CefBrowser> browser, double x, double y, int click_count, InputDone done);
void MouseMove(CefRefPtr<CefBrowser> browser, double x, double y, InputDone done);
void MouseWheel(CefRefPtr<CefBrowser> browser, double x, double y, double dx, double dy, InputDone done);
void InsertText(CefRefPtr<CefBrowser> browser, const std::string& text, InputDone done);

void PressKey(CefRefPtr<CefBrowser> browser, const KeySpec& key, InputDone done);

}  // namespace veyra::agent
