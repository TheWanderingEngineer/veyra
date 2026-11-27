// Loopback fixture server for the built-in test switches (TST-004).
// Covers: TST-004
//
// The in-app tests (--veyra-self-test, --veyra-profile-test,
// --veyra-private-test, --veyra-perf-test) load their pages from this server
// instead of real websites, so they run offline and their NetLog shows no
// external host (tests/privacy/selftest_offline.ps1). It is a CefServer bound
// to 127.0.0.1 only (a potentially trustworthy origin: cookies, localStorage,
// IndexedDB and Cache Storage all work over plain HTTP), started only when one
// of those switches (or --veyra-test-fixtures[=<port>]) is on the command line,
// and it serves generated pages only: no file access, no proxying.
//
// Routes (GET; anything else is a 404):
//   /page?title=<t>[&cookie=<name>][&nocache=1]
//       <title>t</title> page. cookie=<name> adds "Set-Cookie: <name>=1"
//       (network cookie path); responses are cacheable (max-age=600) unless
//       nocache=1, so a normal profile writes them to its HTTP cache.
//   /perf/tab?i=<n>
//       A tab page for the tab switch measurement (PERF-005): it logs
//       "VEYRAPERF visible <epoch ms>" to the console on the first animation
//       frame after it becomes visible.
//   /corpus/<n>
//       A mid-sized text + DOM page (startup with many restored tabs).
//   /bg/opener, /bg/target?i=<name>
//       Background-open check (--veyra-tabs-test=bgopen): an opener with
//       links 50 px apart (mid, ctrl, blank (target=_blank), cshift, menu)
//       and their target; both log their visibility ("v"/"h") and focus
//       ("f"/"b") history in the title ("Opener vfb...", "Target-mid h").

#pragma once

#include <string>

#include "include/cef_command_line.h"

namespace veyra::test_fixtures {

// Browser process, after CEF is initialized. Starts the server if a test
// switch asks for it; a no-op otherwise.
void StartIfRequested(CefRefPtr<CefCommandLine> command_line);

// "http://127.0.0.1:<port>" once the server listens, "" before that (or if
// it is not running). Any thread.
std::string BaseUrl();

// True if the server was requested (it may still be starting).
bool Requested();

// Stops the server (before CEF shuts down). Safe to call when not running.
void Stop();

}  // namespace veyra::test_fixtures
