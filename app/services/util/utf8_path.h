// std::filesystem::path <-> UTF-8 std::string, the same on every platform.
//
// Veyra keeps paths as UTF-8 std::strings (CEF strings, prefs, SQLite).
// std::filesystem::u8path() did this until C++20 deprecated it (libc++ warns,
// which -Werror turns into an error on macOS); the C++20 way is to go through
// std::u8string, which every standard library converts to its native
// encoding (UTF-16 on Windows, bytes as they are on macOS). No CEF, header
// only: used by the browser, the launcher/installer, tools and tests.

#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace veyra {

// The path named by the UTF-8 string |utf8|.
inline std::filesystem::path PathFromUtf8(std::string_view utf8) {
  return std::filesystem::path(
      std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

// UTF-8 string of |path| (C++20's u8string() returns std::u8string).
inline std::string PathToUtf8(const std::filesystem::path& path) {
  const std::u8string s = path.u8string();
  return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

}  // namespace veyra
