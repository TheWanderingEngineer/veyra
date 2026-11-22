// macOS: updates will come from Sparkle 2 (ADR-0004, UPD-003), not from the
// Windows launcher/stager. Until Sparkle is integrated the in-app updater
// reports itself unsupported and never touches the network. Not compiled yet
// (macOS is not built in Phase 2).

#include "app/platform/update_platform.h"

#include <mach-o/dyld.h>
#include <unistd.h>

#include <vector>

namespace veyra::platform {

bool UpdaterSupported() { return false; }

std::string ExecutablePath() {
  uint32_t size = 0;
  _NSGetExecutablePath(nullptr, &size);
  std::vector<char> buf(size + 1, '\0');
  if (_NSGetExecutablePath(buf.data(), &size) != 0) return {};
  return std::string(buf.data());
}

int CurrentProcessId() { return static_cast<int>(getpid()); }

bool LaunchDetached(const std::string&, const std::vector<std::string>&, const std::string&) {
  return false;
}

void HoldNamedMutex(const std::string&) {}

bool IsNamedMutexHeld(const std::string&) { return false; }

bool GrantSandboxReadAccess(const std::string&) { return true; }

}  // namespace veyra::platform
