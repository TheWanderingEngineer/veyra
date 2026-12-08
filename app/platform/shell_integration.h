// OS shell integration (ONB-002, ONB-003, OSW-003, OSW-004, OSW-006,
// OSW-009): default-browser state, Default Apps registration, the process
// AppUserModelID and the taskbar jump list. No CEF: also compiled into the
// Windows launcher/installer (app/launcher/CMakeLists.txt). The entries
// themselves come from app/services/shell/shell_registration.h.
//
// Registry paths are relative to HKCU. macOS: Launch Services is planned
// (ONB-002); until then every function reports "not supported".

#pragma once

#include <functional>
#include <string>
#include <vector>

#include "app/services/shell/shell_registration.h"

namespace veyra::platform {

// True where Veyra can be registered as a browser and the default checked.
bool ShellIntegrationSupported();

// The ProgId of the user's choice for URL |scheme| under |assoc_root|
// (shell::UserChoiceKeys), "" if none. Read-only.
std::string UserChoiceProgId(const std::string& assoc_root, const std::string& scheme);
// The REG_SZ value |name| of HKCU\|key| ("" if missing).
std::string ReadUserRegistryString(const std::string& key, const std::string& name);
bool UserRegistryValueExists(const std::string& key, const std::string& name);

// Opens Settings > Default apps on Veyra's page (shell::kDefaultAppsUri).
bool OpenDefaultAppsSettings();

// Installer side: writes every value of |plan| (owned and shared).
bool WriteRegistration(const shell::RegistrationPlan& plan);
// Uninstaller side: removes the owned keys, the shared values, then the
// prune_if_empty keys that are empty. Missing entries are not an error.
bool RemoveRegistration(const shell::RegistrationPlan& plan);
// Tells Explorer that file/URL associations changed (after real writes).
void NotifyAssociationsChanged();

// Sets the explicit AppUserModelID of this process (before any window).
void SetProcessAppUserModelId(const std::string& id);

// Replaces the taskbar jump list of |app_id| with |tasks| (each starts
// |exe| with the task's arguments; icon = |exe|'s first icon). Blocking COM
// work: call it off the UI thread.
bool UpdateJumpList(const std::string& app_id, const std::string& exe,
                    const std::vector<shell::JumpTask>& tasks);

// True while a Chromium process holds the singleton lock of user data root
// |root| (its "lockfile"), i.e. another Veyra runs on this data.
bool IsUserDataRootInUse(const std::string& root);

// SES-001: |on_end| runs (on the calling thread, once) when the OS ends the
// user's session: Windows log off / shut down / restart / an installer's
// Restart Manager (WM_ENDSESSION to a hidden top-level window of this
// thread, kSessionEndWindowClass; the process is ended right after it
// returns), macOS log out / restart / shut down
// (NSWorkspaceWillPowerOffNotification, before the app is asked to quit).
// Call once, on the UI thread, after the message loop exists.
void WatchSessionEnd(std::function<void()> on_end);
inline constexpr wchar_t kSessionEndWindowClass[] = L"VeyraSessionEndWatcher";

#if defined(__APPLE__)
// macOS (privacy feature: mailto / news links, UI-032-style confirmation):
// asks with a native alert, as a sheet on the front window if there is one,
// without blocking the calling thread (any thread), and opens |url| with the
// system's handler (NSWorkspace) only when the user picks "Open". The
// default button is "Cancel". False (nothing shown) while another such
// question is open. Test builds: --veyra-test-external-answer=cancel|open
// answers it after a second (tests never start another app: use cancel).
bool ConfirmAndOpenExternalUrl(const std::string& title, const std::string& message,
                               const std::string& url);
#endif

}  // namespace veyra::platform
