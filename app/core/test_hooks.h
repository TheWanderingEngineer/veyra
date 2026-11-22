// Test-only command line hooks of the browser process.
// Covers: TST-003, SEC-003
//
// Remote debugging (the Chrome DevTools Protocol port Playwright and other CDP
// clients attach to) exists only in builds configured with test hooks
// (-DVEYRA_TEST_HOOKS=ON: the win-x64-dev / *-debug presets, never a
// *-release preset) and only when the explicit test switch asks for it:
//
//   veyra.exe --veyra-test-remote-debugging-port=<1025..65535>
//             --veyra-user-data-dir=<fresh temp dir>
//
// The port is bound to 127.0.0.1 and only accepts DevTools clients from the
// loopback origin. Every other way to turn remote debugging on (Chromium's own
// switches typed on the command line) is stripped in every build, so a release
// build can never expose CDP. tests/security/scan_forbidden_switches.ps1 allows
// the Chromium switch name only in test_hooks.cc, inside #if VEYRA_TEST_HOOKS.

#pragma once

#include "include/cef_command_line.h"

namespace veyra {

// Browser process, from VeyraApp::OnBeforeCommandLineProcessing.
void ApplyTestHookSwitches(CefRefPtr<CefCommandLine> command_line);

}  // namespace veyra
