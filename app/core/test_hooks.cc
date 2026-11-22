#include "app/core/test_hooks.h"

#include <cstdlib>
#include <string>

#include "include/base/cef_logging.h"
#include "veyra_build_config.h"

namespace veyra {

namespace {

// Chromium switches that open a DevTools endpoint (CDP over TCP or a pipe).
constexpr const char* kRemoteDebuggingSwitches[] = {
    "remote-debugging-port",  // veyra-allow-forbidden-switch: SEC-003 stripped here in every build
    "remote-debugging-pipe",
    "remote-debugging-address",
    "remote-debugging-io-pipes",
    "remote-allow-origins",
};

}  // namespace

void ApplyTestHookSwitches(CefRefPtr<CefCommandLine> command_line) {
  if (!command_line) return;
  // SEC-003: never take remote debugging from the command line as typed.
  for (const char* name : kRemoteDebuggingSwitches) {
    if (command_line->HasSwitch(name)) {
      LOG(WARNING) << "Ignoring --" << name << " (remote debugging is test-build only, SEC-003)";
      command_line->RemoveSwitch(name);
    }
  }

#if VEYRA_TEST_HOOKS
  // TST-003: loopback CDP port for Playwright-style tests, test builds only.
  constexpr char kTestPortSwitch[] = "veyra-test-remote-debugging-port";
  if (!command_line->HasSwitch(kTestPortSwitch)) return;
  const std::string value = command_line->GetSwitchValue(kTestPortSwitch).ToString();
  const int port = std::atoi(value.c_str());
  if (port < 1025 || port > 65535 || std::to_string(port) != value) {
    LOG(ERROR) << "--" << kTestPortSwitch << " needs a port number 1025..65535";
    return;
  }
  // Chromium binds the DevTools HTTP handler to 127.0.0.1 by default; the
  // address and the allowed origin are set explicitly anyway.
  command_line->AppendSwitchWithValue("remote-debugging-port", value);  // veyra-allow-forbidden-switch: TST-003 test builds only (VEYRA_TEST_HOOKS), 127.0.0.1
  command_line->AppendSwitchWithValue("remote-debugging-address", "127.0.0.1");
  command_line->AppendSwitchWithValue("remote-allow-origins", "http://127.0.0.1:" + value);
  LOG(WARNING) << "TESTHOOKS remote debugging on 127.0.0.1:" << value << " (test build)";
#endif
}

}  // namespace veyra
