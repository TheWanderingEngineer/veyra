// Global CEF settings shared by the platform entry points.

#pragma once

#include "include/cef_app.h"
#include "include/cef_command_line.h"

namespace veyra {

// Command-line switch that points Veyra at a separate user-data root. Used by
// automated tests so they never touch (or lock) the real profile (TST-004).
inline constexpr char kUserDataDirSwitch[] = "veyra-user-data-dir";

// Fills |settings| with Veyra's defaults (profile location, logging, ...).
void ConfigureCefSettings(CefSettings& settings,
                          CefRefPtr<CefCommandLine> command_line);

}  // namespace veyra
