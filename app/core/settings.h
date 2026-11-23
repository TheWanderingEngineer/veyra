// Global CEF settings shared by the platform entry points.

#pragma once

#include <string>

#include "include/cef_app.h"
#include "include/cef_command_line.h"

namespace veyra {

// Command-line switch that points Veyra at a separate user-data root. Used by
// automated tests so they never touch (or lock) the real profile (TST-004).
inline constexpr char kUserDataDirSwitch[] = "veyra-user-data-dir";

// Fills |settings| with Veyra's defaults (profile location, logging, ...).
void ConfigureCefSettings(CefSettings& settings,
                          CefRefPtr<CefCommandLine> command_line);

// The user data root ConfigureCefSettings chose for this run (absolute,
// normalized; CefSettings.root_cache_path), "" before it ran or if there is
// none. Read before CEF starts (app/core/gpu_crashes.h).
const std::string& RunUserDataRoot();

// Removes the Chromium files Veyra replaces (its session restore files and
// its history databases) from one profile directory. Called for the Default
// profile at startup and for every other profile before its request context
// is created.
void CleanChromiumProfileFiles(const std::string& profile_dir);

}  // namespace veyra
