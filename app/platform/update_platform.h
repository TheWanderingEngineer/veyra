// Platform pieces of the updater (UPD-001, UPD-003, UPD-004, PLT-006,
// ADR-0004). No CEF dependency: also compiled into the Windows launcher
// (app/launcher/). macOS: the bundle is replaced by the updater helper
// (app/services/update/mac_install.h).

#pragma once

#include <string>
#include <vector>

#if defined(__APPLE__)
#include "app/services/update/update_policy.h"
#endif

namespace veyra::platform {

// The in-app updater exists on this platform (Windows and macOS).
bool UpdaterSupported();

// Absolute UTF-8 path of the running executable ("" on failure).
std::string ExecutablePath();
int CurrentProcessId();

// Starts |exe| with |args| in |working_dir|, detached: no console window, no
// inherited handles, not waited for. False on failure.
bool LaunchDetached(const std::string& exe, const std::vector<std::string>& args,
                    const std::string& working_dir);

// Creates the named mutex |name| (session-local) and keeps it until the
// process exits. Idempotent.
void HoldNamedMutex(const std::string& name);
// True while any process holds |name|.
bool IsNamedMutexHeld(const std::string& name);

// Gives the Chromium sandbox (LPAC, "ALL RESTRICTED APPLICATION PACKAGES")
// inheritable read/execute access to |dir|, as the build does for its output
// folder (CEF's SET_LPAC_ACLS). Without it sandboxed utility processes of an
// installed copy may fail to read their binaries. No-op off Windows.
bool GrantSandboxReadAccess(const std::string& dir);

#if defined(__APPLE__)
// Why the running bundle |bundle| cannot replace itself (OffReason::kNone
// when it can): mac_install.h ClassifyLocation with this machine's facts.
// |any_folder|: test builds only, any folder counts as installed.
update::OffReason MacBundleLocation(const std::string& bundle, bool any_folder);

// main_mac.mm, before CEF starts. When an update waits in
// <user_data_root>/Updates for this bundle and no other Veyra runs on that
// root, starts the updater helper (it waits for this process to exit,
// installs the update and relaunches Veyra with the same arguments) and
// returns true: the caller exits at once. False: start normally.
bool MacHandOffToUpdater(int argc, char* argv[], const std::string& user_data_root,
                         bool any_folder);
#endif

}  // namespace veyra::platform
