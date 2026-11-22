// Windows shell identity of Veyra: the registry entries the per-user installer
// writes so Windows lists Veyra under Default Apps (OSW-009, ONB-003), the
// default-browser check (ONB-002), the AppUserModelID (OSW-004, OSW-006) and
// the jump list tasks (OSW-003). Pure string logic, no CEF and no Windows
// API (tests/unit/shell_registration_test.cc); the registry I/O lives in
// app/platform/win/shell_integration_win.cc. Compiled into veyra.dll, the
// unit tests and the launcher (app/launcher/CMakeLists.txt).
//
// Every registry path here is relative to HKCU and starts with a "software
// root": "Software" for the real entries, or a test root such as
// "Software\VeyraTest\Shell\<name>" so tests never touch the real Default
// Apps registration (docs/RELEASE.md, tests/defaultbrowser/).

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace veyra::shell {

// Name under Software\RegisteredApplications and Clients\StartMenuInternet;
// also what ms-settings:defaultapps?registeredAppUser= looks up.
inline constexpr char kAppName[] = "Veyra";
// The one ProgID for web pages, local files and http/https links (like
// Chrome's ChromeHTML).
inline constexpr char kProgId[] = "VeyraHTML";
// Taskbar / Start / toast identity of the installed browser (the Start-menu
// shortcut, the browser process and the ProgID carry it).
inline constexpr char kAppUserModelId[] = "Veyra.Browser";
inline constexpr char kRealSoftwareRoot[] = "Software";
// Where Windows keeps the user's choice per URL scheme (HKCU).
inline constexpr char kRealAssocRoot[] =
    "Software\\Microsoft\\Windows\\Shell\\Associations\\UrlAssociations";
// Windows 11 does not let apps make themselves the default: this opens
// Settings > Apps > Default apps on Veyra's page (ONB-002).
inline constexpr char kDefaultAppsUri[] =
    "ms-settings:defaultapps?registeredAppUser=Veyra";
inline constexpr char kDescription[] = "Veyra - The web, quietly.";

// URL schemes and file types Veyra registers for (ONB-003). No mailto: and no
// other protocols on purpose.
const std::vector<std::string>& UrlSchemes();
const std::vector<std::string>& FileExtensions();

// One REG_SZ value. |name| empty = the key's default value.
struct RegValue {
  std::string key;
  std::string name;
  std::string data;
  bool operator==(const RegValue&) const = default;
};

struct RegistrationPlan {
  // Written by the installer (keys created as needed).
  std::vector<RegValue> values;
  // Removed with everything below them by the uninstaller (Veyra's own).
  std::vector<std::string> owned_keys;
  // Values in shared keys (written on install too): the uninstaller removes
  // only these values, never the keys' other contents.
  std::vector<RegValue> shared_values;
  // Then removed if empty (no values, no subkeys), in this order: the keys
  // Veyra may have created for its shared values (Classes\.webp\OpenWithProgids,
  // Classes\.webp). Shared parents such as Software\Classes never are.
  std::vector<std::string> prune_if_empty;
};

// Everything the installer registers for the launcher at |launcher_exe|
// (<install root>\veyra.exe) under |software_root|.
RegistrationPlan BuildRegistration(std::string_view launcher_exe, std::string_view software_root);

// "<exe>" --single-argument %1: Chromium then takes the rest of the command
// line as one URL/path, so a link can never smuggle in a --switch.
std::string OpenCommand(std::string_view exe);
// The key whose default value is OpenCommand() (the uninstaller only removes
// a registration that points at its own install, CommandTargets()).
std::string ProgIdCommandKey(std::string_view software_root);
// True if |command| (a shell\open\command value) starts the executable
// |exe| (quoted, case-insensitive, like Windows paths).
bool CommandTargets(std::string_view command, std::string_view exe);

// "Software" or "Software\<segment>\..." made of letters, digits, space, '.',
// '_' and '-' (no empty segment, no "..", at most 200 characters). Anything
// else is refused, so a test switch can never point the writes elsewhere.
bool IsValidSoftwareRoot(std::string_view root);
// Same rules for the UserChoice root (tests read a fake one).
bool IsValidAssocRoot(std::string_view root);

// <assoc root>\<scheme>\UserChoiceLatest (Windows 11 24H2+) and
// <assoc root>\<scheme>\UserChoice: the ProgId value of the first that has
// one is the user's choice.
std::vector<std::string> UserChoiceKeys(std::string_view assoc_root, std::string_view scheme);

enum class DefaultState {
  kDefault,     // http and https open in Veyra.
  kPartial,     // Only one of them.
  kNotDefault,  // Another browser (or nothing chosen).
};
DefaultState DetectDefault(std::string_view http_prog_id, std::string_view https_prog_id);
const char* DefaultStateName(DefaultState state);

// The AppUserModelID of a browser process: kAppUserModelId for the real user
// data root, else kAppUserModelId + ".Data" + 8 hex digits of a hash of
// |user_data_override| (lowercased), so test and portable instances never
// join the installed Veyra's taskbar group or jump list. At most 128 chars.
std::string AppUserModelIdFor(std::string_view user_data_override);

// Jump list task (OSW-003): the launcher started with |args|.
struct JumpTask {
  std::string title;
  std::string args;
};
std::vector<JumpTask> JumpListTasks();

}  // namespace veyra::shell
