// Platform-specific filesystem locations (PLT-008).

#pragma once

#include <string>

namespace veyra::platform {

// Root of all Veyra user data (profiles live underneath).
//  Windows: %LOCALAPPDATA%\Veyra\User Data
//  macOS:   ~/Library/Application Support/Veyra
// Returns an empty string on failure.
std::string UserDataRoot();

}  // namespace veyra::platform
