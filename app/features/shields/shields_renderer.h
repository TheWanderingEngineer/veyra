// Shields pieces that run outside the feature: the renderer-side
// navigator.globalPrivacyControl (PRIV-013) and the switch that turns it on
// for new renderer processes. Called from VeyraApp (app/core/veyra_app.cc).
//
// navigator.globalPrivacyControl is defined at document start
// (CefRenderProcessHandler::OnContextCreated, before any page script) in the
// page's main world for http(s) frames. Renderer processes read the setting
// once, at launch (--veyra-gpc): a change applies to processes started after
// it; with several profiles the most recently applied profile setting wins.
// The Sec-GPC header is exact per profile and immediate (request handler).

#pragma once

#include "include/cef_command_line.h"
#include "include/cef_frame.h"
#include "include/cef_v8.h"

namespace veyra {

// Browser process, before a child process launches.
void AppendShieldsChildSwitches(CefRefPtr<CefCommandLine> command_line);
// Renderer process, from OnContextCreated.
void InstallShieldsRendererHooks(CefRefPtr<CefFrame> frame,
                                 CefRefPtr<CefV8Context> context);

}  // namespace veyra
