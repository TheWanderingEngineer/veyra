// Link clicks, renderer side (TAB-015, app/core/link_open_rules.h): in the top
// frame of http(s) pages, reports a plain, trusted left click (or Enter) on a
// link that would navigate the tab, so the browser can tell a link click from
// a script navigation. Called from VeyraApp (app/core/veyra_app.cc) in
// renderer processes.
//
// Like the tab audio and password watches it is installed in the page's main
// world when its script context is created, before any page script runs, and
// listens with native functions (CefV8Handler) through the browser's own
// addEventListener, getters and composedPath captured at that moment: page
// scripts can neither see nor call the watch, nor make it report a link the
// user did not click (only isTrusted events count). Two listeners on the
// window: the capture phase (first of all, cannot be stopped by the page)
// reports the link; the bubble phase reports it again if the page changed the
// link's href while handling the click (tracking redirects rewrite it).

#pragma once

#include "include/cef_frame.h"
#include "include/cef_v8.h"

namespace veyra {

// CefRenderProcessHandler::OnContextCreated / OnContextReleased.
void InstallLinkClickWatch(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context);
void ReleaseLinkClickWatch(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context);

}  // namespace veyra
