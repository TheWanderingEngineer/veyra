// Default browser, single instance and URLs from outside Veyra (ONB-002,
// ONB-003, OSW-003, OSW-004, OSW-009; docs/bridge/defaultbrowser.md).
//
// Single instance: Chromium's process singleton allows one browser process
// per user data root (CEF root_cache_path, app/core/settings.cc). A second
// veyra.exe with the same --veyra-user-data-dir hands its command line to the
// running one and exits (CefInitialize returns false); the running one gets
// CefBrowserProcessHandler::OnAlreadyRunningAppRelaunch -> HandleRelaunch():
//   - URLs/files (validated, launch::ParseLaunch) open as tabs of the most
//     recently active normal window of the profile (--veyra-profile=<name or
//     dir>, else Default), the window comes to the front;
//   - --veyra-private-window opens them in a private window instead;
//   - --veyra-new-window, or no argument at all, opens a new window (like
//     launching Chrome again; also the jump list's "New window");
//   - arguments that are all refused (veyra://, javascript:, ...) open
//     nothing; the last window is brought to the front.
// Fresh start with URLs (OpenStartupWindowsWithUrls): the URLs are added to
// what the startup setting opens (STR-001), like Chrome: with "open the new
// tab page" (default) they replace the new tab page; with "continue where you
// left off" or pinned tabs they open as extra tabs of the restored window;
// with "open specific pages" they replace those pages.
//
// Relative file names: veyra.exe (CEF's bootstrap) runs in its own folder, so
// for a direct launch they mean that folder; the installed launcher makes
// them absolute against the folder it was started in before forwarding.
//
// UI thread unless stated otherwise.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "app/features/defaultbrowser/core/launch_args.h"
#include "app/services/shell/shell_registration.h"
#include "include/cef_command_line.h"
#include "veyra_build_config.h"

namespace veyra::defaultbrowser {

#if VEYRA_TEST_HOOKS
// Test-only switches (tests/defaultbrowser/defaultbrowser_e2e.ps1), in test
// builds only (VEYRA_TEST_HOOKS; release builds ignore them, audit F7).
//   --veyra-instance-test         log "INSTANCETEST ..." lines: the tabs of
//                                 every window after a start or a hand-over
//                                 (private windows: counts only, INC-001)
//                                 and the default-browser state at startup
//                                 and after each hand-over
//   --veyra-instance-test-quit    in a hand-over to an instance started with
//                                 --veyra-instance-test: quit it
//   --veyra-shell-root=<key>      HKCU root of the Default Apps registration
//                                 to check instead of Software (read only)
//   --veyra-shell-assoc-root=<key>  HKCU root of the UserChoice keys to read
//                                 instead of the real UrlAssociations
//   --veyra-defaultbrowser-dry-run  "Make default" logs instead of opening
//                                 the Settings app
inline constexpr char kInstanceTestSwitch[] = "veyra-instance-test";
inline constexpr char kInstanceTestQuitSwitch[] = "veyra-instance-test-quit";
inline constexpr char kShellRootSwitch[] = "veyra-shell-root";
inline constexpr char kAssocRootSwitch[] = "veyra-shell-assoc-root";
inline constexpr char kDryRunSwitch[] = "veyra-defaultbrowser-dry-run";
#endif  // VEYRA_TEST_HOOKS

// The validated request of |command_line| (its positional arguments and
// --veyra-profile / --veyra-private-window / --veyra-new-window).
launch::LaunchRequest RequestFromCommandLine(CefRefPtr<CefCommandLine> command_line,
                                             const std::string& current_directory);

// Browser process, VeyraApp::OnBeforeCommandLineProcessing: marks a launch by
// the Default Apps open command ("--single-argument <link or file>") with
// --veyra-shell-open before Chromium forwards the command line to a running
// instance, which then ignores every switch of it (launch::LaunchInput::
// from_shell).
inline constexpr char kShellOpenSwitch[] = "veyra-shell-open";
void MarkShellOpenLaunch(CefRefPtr<CefCommandLine> command_line);

// OnAlreadyRunningAppRelaunch: always handles the relaunch (returns true), so
// Chromium never opens its own window.
bool HandleRelaunch(CefRefPtr<CefCommandLine> command_line, const std::string& current_directory);

// Startup: the startup window(s) of |profile_id| (ProfileHub::
// OpenStartupWindows) plus |urls| as described above.
void OpenStartupWindowsWithUrls(int64_t profile_id, bool explicit_start, bool is_private,
                                const std::vector<std::string>& urls);

// After startup: the taskbar jump list (OSW-003) on a background thread, for
// the real user data only (test and portable data have their own
// AppUserModelID and no jump list); test logging.
void OnStartupDone();

// <install root>\veyra.exe if this browser runs from an installed copy
// (<root>\app\<version>\veyra.exe next to <root>\install.state), else "".
std::string InstalledLauncherPath();

struct Status {
  bool supported = false;   // Windows: yes; macOS: not built yet.
  bool installed = false;   // Runs from an installed copy.
  bool registered = false;  // The Default Apps registration points at it.
  shell::DefaultState state = shell::DefaultState::kNotDefault;
};
// Reads the registry (HKCU, read only).
Status CurrentStatus();

}  // namespace veyra::defaultbrowser
