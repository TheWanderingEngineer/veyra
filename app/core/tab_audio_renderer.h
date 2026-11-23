// Tab audio indicator (TAB-005), renderer side: watches each web frame's
// media elements and tells the browser process when the frame starts or
// stops playing audible media (process message tabs::kAudioMessage). Called
// from VeyraApp (app/core/veyra_app.cc) in renderer processes; the browser
// side is app/core/veyra_window_audio.cc, which explains the choice.
//
// Covers: TAB-005

#pragma once

#include "include/cef_frame.h"
#include "include/cef_load_handler.h"
#include "include/cef_v8.h"

namespace veyra {

// CefRenderProcessHandler::OnContextCreated (the main world's, before any
// page script; other worlds are ignored).
void InstallTabAudioWatch(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context);
// CefRenderProcessHandler::OnContextReleased.
void ReleaseTabAudioWatch(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context);
// The renderer-side load handler (CefRenderProcessHandler::GetLoadHandler).
// Blink creates a frame's script context only when something needs it, so
// a document without scripts (a plain <video> page, a media file opened
// directly) would never get the watch: at each load start (the document is
// committed, no page script ran yet) it creates the context of a web frame,
// which installs the watch through OnContextCreated.
CefRefPtr<CefLoadHandler> CreateTabAudioLoadHandler();

}  // namespace veyra
