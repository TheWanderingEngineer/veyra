// The connector's stdio shim (AGT-001): `veyra --mcp-stdio` (Windows `veyra.exe`, macOS
// `Veyra.app/Contents/MacOS/Veyra`) for MCP clients that only start commands (the Claude desktop app's
// claude_desktop_config.json). It relays newline-delimited JSON-RPC from stdin to the running Veyra's local
// endpoint and the answers back to stdout, with the token read from the OS keystore. It starts before CEF, opens
// no window and touches no profile data except reading <profile>/Veyra/agent-endpoint.json (the port) and the
// token. If Veyra is not running or the connector is off, every request gets a clear JSON-RPC error (it does not
// start Veyra: the user decides when the browser runs).
//
// Switches: --mcp-stdio, optional --veyra-user-data-dir=<dir> (tests), --veyra-profile=<folder> (which
// profile; default: the one whose endpoint file was written last).

#pragma once

#include <string>
#include <vector>

namespace veyra::agent {

// True if the command line asks for the shim (an argument equal to "--mcp-stdio").
bool IsStdioShim(const std::vector<std::string>& args);
// Runs the shim until stdin closes; returns the process exit code.
int RunStdioShim(const std::vector<std::string>& args);

}  // namespace veyra::agent
