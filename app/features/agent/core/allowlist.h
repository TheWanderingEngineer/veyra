// Which bridge commands the agent connector may call in-process (AGT-004; CEF-free, unit tested).
//
// Agent tools reach Veyra's features through the same bridge commands the sidebar and the internal pages use
// (docs/bridge/*.md), with BridgeRequest::page_host = "agent". Only the commands listed in kAllowedCommands
// (allowlist.cc) may be called; on top of that, IsForbiddenCommand() refuses whole areas no matter what the list
// says (passwords, profiles, sync secrets and keys, test hooks, the connector's own commands such as approving
// its own requests). A new tool that wraps a bridge command adds that command to the list, in its group's block,
// with a comment if it is not obviously safe.

#pragma once

#include <string_view>
#include <vector>

namespace veyra::agent {

// True for commands no agent tool may ever call (checked before the allowlist).
bool IsForbiddenCommand(std::string_view cmd);

// True if |cmd| is on the allowlist and not forbidden.
bool IsBridgeCommandAllowed(std::string_view cmd);

// Bridge commands that run in a window's own command handler (tab strip, navigation, windows) instead of a
// feature: "tabs.*", "groups.*", "nav.*", "window.*", "commands.run". The dispatcher sends them to the window
// that holds the target tab (or the active normal window).
bool IsWindowCommand(std::string_view cmd);

// The whole list (tests and docs).
const std::vector<std::string_view>& AllowedCommands();

}  // namespace veyra::agent
