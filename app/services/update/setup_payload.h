// Installer layout (PLT-006, OSW-009, UPD-009): veyra-setup-<version>.exe is
// the launcher executable with the signed update package appended and a
// fixed-size trailer at the very end:
//   [launcher exe bytes][package zip][SetupTrailer, kTrailerSize bytes]
// Run without the trailer the same binary is the installed launcher. The
// installer verifies the payload's SHA-256 and Ed25519 package signature
// before unpacking anything. No CEF dependency.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "app/services/update/crypto.h"

namespace veyra::update {

inline constexpr size_t kTrailerSize = 256;
inline constexpr std::string_view kTrailerMagic = "VEYRA-SETUP-V1";

struct SetupTrailer {
  uint64_t payload_offset = 0;  // == size of the launcher part.
  uint64_t payload_size = 0;
  std::string version;
  std::string platform;
  std::string sha256;  // Of the payload (hex).
  Signature signature{};  // Package signature (package.h).
};

std::string SerializeTrailer(const SetupTrailer& trailer);
// |tail| = the last kTrailerSize bytes of the file; |file_size| its size.
std::optional<SetupTrailer> ParseTrailer(std::string_view tail, uint64_t file_size);

}  // namespace veyra::update
