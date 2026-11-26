// Keystore item names (crypto.h): [A-Za-z0-9._-]{1,128}, not "." or "..". Shared by the platform
// keystores (keystore_win.cc, keystore_mac.mm).

#pragma once

#include <string_view>

namespace veyra::crypto {

inline bool IsValidKeystoreName(std::string_view name) {
  if (name.empty() || name.size() > 128 || name == "." || name == "..") return false;
  for (char c : name) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                    c == '.' || c == '_' || c == '-';
    if (!ok) return false;
  }
  return true;
}

}  // namespace veyra::crypto
