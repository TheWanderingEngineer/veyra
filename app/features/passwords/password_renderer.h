// Password manager, renderer side (PWD-002): watches login forms in every http(s) frame and talks
// to the browser process with process messages (core/messages.h). Called from VeyraApp
// (app/core/veyra_app.cc) in renderer processes.
//
// Like the tab audio watch (app/core/tab_audio_renderer.cc), it is installed in the page's main
// world when its script context is created, before any page script runs: it keeps the browser's
// own DOM functions and getters (addEventListener, the input value getter and setter, form
// elements, querySelectorAll, ...) captured at that moment and listens with native functions
// (CefV8Handler), so page scripts can neither see nor call the watch, nor change what it reads
// later by replacing prototypes. It never holds a saved credential: the browser sends one login
// (veyra.pwd.fill) only after the user picked it in Veyra's own UI, and the watch puts it into the
// login form of the field focused last in that frame, then forgets it.
//
// What it reports: the role of a focused field (login / new password / none) and its form's
// sign-in step (an identifier-only first step gets only the username filled), credentials typed
// into a form when it is submitted (submit event; a click that may be the sign-in or Enter in a
// password form: "pending", then "gone" when the password field disappears afterwards, as with
// sign-ins done by fetch/XHR), and whether a loaded document shows a password field (a failed
// sign-in comes back to the login form; looked for in open shadow roots too when the browser asks).
// Click, key and submit events count only when trusted (isTrusted: not dispatched by the page).
// Fields inside open shadow roots are found through the event's composed path (closed shadow roots
// stay closed); their scope is the closest form across shadow hosts, or the document, walked
// through open shadow roots (bounded). Which clicks may be a sign-in: form_classifier.h,
// ClickMayCommit.
//
// Covers: PWD-002

#pragma once

#include "include/cef_browser.h"
#include "include/cef_frame.h"
#include "include/cef_process_message.h"
#include "include/cef_v8.h"

namespace veyra {

// CefRenderProcessHandler::OnContextCreated / OnContextReleased.
void InstallPasswordWatch(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context);
void ReleasePasswordWatch(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context);
// CefRenderProcessHandler::OnProcessMessageReceived: true if it was a password message.
bool HandlePasswordMessage(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                           CefRefPtr<CefProcessMessage> message);

}  // namespace veyra
