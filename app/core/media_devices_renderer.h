// Camera / microphone / speaker names, renderer side (PRIV-023; macOS Alloy tabs).
//
// macOS tabs were Alloy style until 2026-12-14 (docs/KNOWN_GAPS.md #14). CEF answers Chromium's
// "may this page see the media devices?" check for Alloy-style browsers with
// "yes" for every site (libcef media_access_query.cc CheckMediaAccessPermission:
// "Always allowed here"), so navigator.mediaDevices.enumerateDevices() gave
// every web page the name of each camera, microphone and speaker ("<owner>'s
// iPhone Microphone", "AirPods Pro") with a stable per-site device id: a
// fingerprint and personal data, although Veyra denies every camera or
// microphone request in those tabs (VeyraWindow::OnRequestMediaAccessPermission).
//
// The guard gives pages what Chrome gives a site without camera/microphone
// permission: at most one device per kind, with empty label, deviceId and
// groupId. It replaces MediaDevices.prototype.enumerateDevices in the page's
// main world, before any page script runs (at commit: the renderer's
// OnLoadStart; at OnContextCreated MediaDevices does not exist yet, Blink adds
// secure-context interfaces after it), with a native function (CefV8Handler:
// toString() reads "[native code]" like the original; unlike it, it has a
// `prototype` property, as every CEF-made function has) that calls the captured
// original and filters its answer with a function the page cannot reach.
// Installed only on macOS and only in Alloy-style browsers there
// (--veyra-alloy-tabs, and any browser not marked kChromeTabKey): since
// 2026-12-14 macOS tabs are Chrome style (ADR-0002 "macOS"), and Chrome-style
// tabs (Windows too) get Chromium's own hiding, which also shows the names to
// a site the user allowed to use the camera or microphone.
// Checked by tests/privacy/fingerprint_e2e_mac.sh.

#pragma once

#include "include/cef_frame.h"
#include "include/cef_v8.h"

namespace veyra {

// Installs the guard in a web frame's (http(s), about:blank, about:srcdoc)
// main-world context; a no-op where MediaDevices does not exist (yet).
void InstallMediaDevicesGuard(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context);
// The renderer-side CefLoadHandler::OnLoadStart (a document committed; no
// script of it has run yet). Covers every committed web document, frames
// included, and a new iframe's initial about:blank (Blink commits it
// synchronously; tested). window.open() gives pages no window in Veyra.
void GuardMediaDevicesOnLoadStart(CefRefPtr<CefFrame> frame);
// CefRenderProcessHandler::OnContextReleased.
void ReleaseMediaDevicesGuard(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context);

}  // namespace veyra
