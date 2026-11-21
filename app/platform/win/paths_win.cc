#include "app/platform/paths.h"

#include <windows.h>

#include <shlobj.h>

namespace veyra::platform {
namespace {

std::string WideToUtf8(const wchar_t* wide) {
  const int len =
      WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
  if (len <= 1) return {};
  std::string out(static_cast<size_t>(len - 1), '\0');
  WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), len, nullptr, nullptr);
  return out;
}

}  // namespace

std::string UserDataRoot() {
  PWSTR path = nullptr;
  if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE,
                                  nullptr, &path))) {
    return {};
  }
  std::string root = WideToUtf8(path);
  CoTaskMemFree(path);
  if (root.empty()) return {};
  return root + "\\Veyra\\User Data";
}

}  // namespace veyra::platform
