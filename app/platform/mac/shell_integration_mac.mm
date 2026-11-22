// macOS shell integration: not built yet. ONB-002 on macOS will use Launch
// Services (LSSetDefaultHandlerForURLScheme shows the system prompt); until
// then Veyra reports that it cannot be made the default here.

#include "app/platform/shell_integration.h"

namespace veyra::platform {

bool ShellIntegrationSupported() { return false; }
std::string UserChoiceProgId(const std::string&, const std::string&) { return {}; }
std::string ReadUserRegistryString(const std::string&, const std::string&) { return {}; }
bool UserRegistryValueExists(const std::string&, const std::string&) { return false; }
bool OpenDefaultAppsSettings() { return false; }
bool WriteRegistration(const shell::RegistrationPlan&) { return false; }
bool RemoveRegistration(const shell::RegistrationPlan&) { return false; }
void NotifyAssociationsChanged() {}
void SetProcessAppUserModelId(const std::string&) {}
bool UpdateJumpList(const std::string&, const std::string&, const std::vector<shell::JumpTask>&) {
  return false;
}
// Chromium's singleton on macOS is a symlink + socket; the profile-file
// cleanup it guards is harmless there, so report "not in use".
bool IsUserDataRootInUse(const std::string&) { return false; }

}  // namespace veyra::platform
