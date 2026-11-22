// Veyra versions: strictly MAJOR.MINOR.PATCH (UPD-008), each part 0..99999
// without leading zeros. Ordering is numeric. No CEF dependency.

#pragma once

#include <compare>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace veyra::update {

struct Version {
  uint32_t major = 0;
  uint32_t minor = 0;
  uint32_t patch = 0;

  auto operator<=>(const Version&) const = default;
  std::string ToString() const;
};

// nullopt for anything that is not exactly "N.N.N" (no prefix "v", no
// pre-release or build suffix, no whitespace).
std::optional<Version> ParseVersion(std::string_view text);

// True if |text| is a version (a safe directory name too: digits and dots).
inline bool IsVersion(std::string_view text) { return ParseVersion(text).has_value(); }

}  // namespace veyra::update
