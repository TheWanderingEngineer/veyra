// One DevTools protocol call on a browser (CefBrowserHost::
// ExecuteDevToolsMethod) with its result, without a DevTools window. Used by
// the Alloy-tab context menu (media_commands.h) and the Mac input self-test.
// UI thread.

#pragma once

#include <functional>
#include <string>

#include "include/cef_browser.h"
#include "include/cef_values.h"

namespace veyra::devtools {

// Calls |method| with |params| on |browser|; |done| gets the result
// dictionary (null on an error or when the call could not be sent), later,
// on the UI thread.
using Done = std::function<void(CefRefPtr<CefDictionaryValue> result)>;
void Call(CefRefPtr<CefBrowser> browser, const std::string& method, CefRefPtr<CefDictionaryValue> params,
          Done done);

// Runtime.evaluate of |expression| in the main frame (promises awaited,
// the value returned by value); |user_gesture| runs it as if the user had
// just clicked (needed for requestPictureInPicture). |done| gets the value
// (null if none or on an exception) and, on an exception, its text.
void Evaluate(CefRefPtr<CefBrowser> browser, const std::string& expression, bool user_gesture,
              std::function<void(CefRefPtr<CefValue> value, const std::string& error)> done);

}  // namespace veyra::devtools
