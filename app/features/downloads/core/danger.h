// Dangerous file type classification (DL-004). CEF-free; unit tested in
// tests/unit/downloads_danger_test.cc.
//
// The classification decides whether "Open" needs an explicit confirmation.
// It is deliberately broad: anything that runs code when opened on Windows,
// macOS or Linux (executables, scripts, installers, shortcuts, macro-enabled
// Office files) is kDangerous; archives and disk images, which may hold such
// files, are kArchive.

#pragma once

#include <string>
#include <string_view>

#include "app/features/downloads/core/download_model.h"

namespace veyra::downloads {

// Lowercase extension without the dot ("exe" for "Setup.EXE"), after removing
// the trailing dots and spaces Windows ignores ("a.exe. ." -> "exe"). Empty if
// the name has none. A leading dot alone (".bashrc") is not an extension.
std::string FileExtension(std::string_view file_name);

// Danger level from the file name and, if known, its MIME type. The more
// dangerous of the two wins (a "photo.jpg" served as an executable is
// dangerous).
Danger ClassifyDanger(std::string_view file_name, std::string_view mime = {});

}  // namespace veyra::downloads
