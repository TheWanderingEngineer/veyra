// Platform pieces of the updater (UPD-001, UPD-004, PLT-006, ADR-0004).
// No CEF dependency: also compiled into the Windows launcher
// (app/launcher/). macOS will use Sparkle 2 (ADR-0004); until then the mac
// implementation reports the updater as unsupported.

#pragma once

#include <string>
#include <vector>

namespace veyra::platform {

// The in-app updater exists on this platform (Windows: yes; macOS: Sparkle,
// planned).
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

}  // namespace veyra::platform
