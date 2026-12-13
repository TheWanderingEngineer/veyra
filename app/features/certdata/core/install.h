// Installing a downloaded certificate data component (PRIV-004; certdata.h).
// No CEF dependency: unit tested with Google's genuine files
// (tests/unit/certdata_test.cc). Blocking file work: call off the UI thread.

#pragma once

#include <filesystem>
#include <string>
#include <string_view>

#include "app/features/certdata/core/certdata.h"

namespace veyra::certdata {

// Unpacks a ZIP archive held in memory into |dest| (which must exist and be
// empty): regular files and folders with safe names only (IsSafeEntryName),
// no links, at most 64 entries and |max_total| bytes unpacked, CRC checked.
// "" or the reason it failed (|dest| may then hold part of the files).
std::string UnpackArchive(std::string_view zip, const std::filesystem::path& dest, int64_t max_total);

// Checks |crx| against |spec|'s pinned key (VerifyCrx3), unpacks it into
// <root>/<spec.dir>/.veyra-staging, checks that manifest.json names |version|
// and that |spec.required_file| is there, then renames the folder to
// <root>/<spec.dir>/<version>, where Chromium's installer finds it at the next
// start. On failure nothing is left behind. "" or the reason.
std::string InstallComponent(const std::filesystem::path& root, const ComponentSpec& spec,
                             std::string_view version, std::string_view crx);

}  // namespace veyra::certdata
