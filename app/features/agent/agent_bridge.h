// The agent connector's in-process bridge dispatcher (AGT-004).
//
// Agent tools call Veyra's bridge commands (docs/bridge/*.md) without a renderer: the request goes straight to
// the window's command handler (tabs.*, groups.*, ...: FeatureHost::RunWindowCommand) or to the feature's
// HandleCommand with BridgeRequest::page_host = "agent", and a CefMessageRouterBrowserSide::Callback subclass
// captures its Success / Failure. Only commands on the allowlist (core/allowlist.h) get through.
// UI thread.

#pragma once

#include <string>

#include "app/features/agent/agent_tool.h"
#include "app/features/feature.h"

namespace veyra::agent {

// Calls |cmd| with |args|; |done| runs exactly once, always later (posted to the UI thread), never inside this
// call. |window_id|: the window for window commands (0: the active normal window) and BridgeRequest::window_id.
void DispatchBridge(FeatureHost& host, const std::string& cmd, CefRefPtr<CefDictionaryValue> args, int window_id,
                    BridgeDone done);

}  // namespace veyra::agent
