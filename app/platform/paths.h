// Platform-specific filesystem locations (PLT-008).

#pragma once

#include <string>

namespace veyra::platform {

// Root of all Veyra user data (profiles live underneath).
//  Windows: %LOCALAPPDATA%\Veyra\User Data
//  macOS:   ~/Library/Application Support/Veyra
// Returns an empty string on failure.
std::string UserDataRoot();

// SES-010: the folder where Crashpad keeps local crash reports for this run
// (enabled by crash_reporter.cfg next to the executable). Windows: fixed when
// veyra.exe starts (chrome_elf.dll), before Veyra code runs: the
// BREAKPAD_DUMP_LOCATION environment variable if the parent set it (tests),
// else <UserDataRoot()>\Crashpad, even for a --veyra-user-data-dir run.
// macOS: <root> itself (CefSettings.root_cache_path), with the reports in
// its new/, pending/ and completed/ subfolders.
std::string CrashReportsDir(const std::string& root);

// Opens |folder| in the system file manager (Explorer / Finder), or shows
// |file| selected in its folder. False if it could not be started.
bool OpenFolder(const std::string& folder);
bool RevealFile(const std::string& file);

}  // namespace veyra::platform
