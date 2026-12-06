// Veyra Translation, renderer side (TRN-001, TRN-004..007, TRN-011): installs the page script
// (renderer/content.js, compiled in as renderer/content_js.inc) into the main world of every http(s) top-level
// document when its script context is created, before any page script runs. The script talks to the browser
// (translate_feature.cc) with "veyra.trn" process messages carrying one JSON string each way; the native send
// function it gets is a CefV8Handler, so page scripts cannot reach the browser through it unless the script
// hands it out (it does not: it keeps it in its closure).
//
// Not installed in subframes (frames are a known gap: docs/KNOWN_GAPS.md) or in the translation engine's own
// page. Called from VeyraApp (app/core/veyra_app.cc) in renderer processes.
//
// Covers: TRN-006 (selection bubble), TRN-004 (page translation in place)

#pragma once

#include "include/cef_browser.h"
#include "include/cef_frame.h"
#include "include/cef_process_message.h"
#include "include/cef_v8.h"

namespace veyra {

inline constexpr char kTranslateMessage[] = "veyra.trn";

void InstallTranslateWatch(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context);
void ReleaseTranslateWatch(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context);
// True if it was a translation message (handled or dropped).
bool HandleTranslateMessage(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                            CefRefPtr<CefProcessMessage> message);

}  // namespace veyra
