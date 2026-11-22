// Veyra launcher / installer / uninstaller for Windows (PLT-006, UPD-001,
// UPD-002, UPD-004, OSW-009; ADR-0004, docs/RELEASE.md). No CEF.
//
// Modes (one binary):
//   veyra.exe [browser args]          launcher: apply staged update, roll back
//                                     a crash loop, start app\<version>\veyra.exe
//   veyra.exe --veyra-relaunch-after=<pid> [args]
//                                     same, after the browser process <pid>
//                                     exited ("Restart to update")
//   veyra-setup-<v>.exe [--quiet]     installer (package appended to the exe)
//   veyra.exe --uninstall [--quiet] [--delete-user-data]
//                                     uninstaller (user data kept by default)
//
// Switches for tests and scripted setups (never needed by users):
//   --veyra-install-root=<dir>        install somewhere else than
//                                     %LOCALAPPDATA%\Programs\Veyra
//   --veyra-shortcut-dir=<dir>        Start-menu shortcut folder
//   --veyra-uninstall-key=<subkey>    HKCU uninstall key (tests use
//                                     Software\VeyraTest\...)
//   --veyra-shell-root=<subkey>       HKCU root of the Default Apps
//                                     registration instead of Software
//                                     (tests: Software\VeyraTest\...). An
//                                     install with --veyra-install-root and
//                                     without this switch registers nothing.
//   --veyra-no-launch                 install without starting Veyra
//   --veyra-launcher-quiet / --quiet  never show a message box
//   --veyra-user-data-dir=<dir>       forwarded to the browser; with
//                                     --delete-user-data: the folder removed
//   --veyra-update-test-key=<file>    extra trusted public key (only in
//                                     builds with VEYRA_UPDATE_TEST_HOOKS)

#pragma once

#include <string>
#include <vector>

#include "app/services/update/crypto.h"
#include "app/services/update/setup_payload.h"

namespace veyra::launcher {

std::wstring Wide(const std::string& s);
std::string Utf8(const std::wstring& w);

// Appends a time-stamped line to <root>\launcher.log (kept small).
void Log(const std::string& root, const std::string& line);
// A message box unless |quiet|; always logged by the caller.
void ShowMessage(bool quiet, const std::string& text, bool error);

std::string DefaultInstallRoot();   // %LOCALAPPDATA%\Programs\Veyra
std::string DefaultUserDataRoot();  // %LOCALAPPDATA%\Veyra\User Data
std::string DefaultShortcutDir();   // Start menu\Programs (per user)
inline constexpr char kDefaultUninstallKey[] =
    "Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Veyra";

// The keys this build trusts (embedded; plus the test key file in builds with
// test hooks).
std::vector<update::PublicKey> TrustedKeys(const std::vector<std::string>& args);

// |single_argument|: what followed "--single-argument" on the command line
// (a link or file from Explorer, shell::OpenCommand), forwarded verbatim the
// same way; empty if none.
int RunLauncher(const std::string& root, const std::vector<std::string>& args,
                const std::wstring& single_argument = {});
int RunInstaller(const std::string& self_path, const update::SetupTrailer& trailer,
                 const std::vector<std::string>& args);
int RunUninstall(const std::string& self_path, const std::vector<std::string>& args);
int RunUninstallStage2(const std::string& self_path, const std::vector<std::string>& args);

}  // namespace veyra::launcher
