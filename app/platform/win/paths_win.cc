#include "app/platform/paths.h"

#include <windows.h>

#include <shellapi.h>
#include <shlobj.h>

#include <string>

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

std::wstring Utf8ToWide(const std::string& utf8) {
  if (utf8.empty()) return {};
  const int len = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                                      nullptr, 0);
  if (len <= 0) return {};
  std::wstring out(static_cast<size_t>(len), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), len);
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

std::string CrashReportsDir(const std::string& /*root*/) {
  // Crashpad starts inside chrome_elf.dll when veyra.exe loads, before any
  // Veyra code runs, so its folder cannot be chosen at run time: it is
  // BREAKPAD_DUMP_LOCATION if the parent process set it (the tests do),
  // else %LOCALAPPDATA%\<AppName of crash_reporter.cfg>\User Data\Crashpad,
  // i.e. <UserDataRoot()>\Crashpad for AppName=Veyra.
  std::wstring value(32768, L'\0');
  const DWORD len = GetEnvironmentVariableW(L"BREAKPAD_DUMP_LOCATION", value.data(),
                                            static_cast<DWORD>(value.size()));
  if (len > 0 && len < value.size()) {
    value.resize(len);
    return WideToUtf8(value.c_str());
  }
  const std::string root = UserDataRoot();
  return root.empty() ? std::string() : root + "\\Crashpad";
}

bool OpenFolder(const std::string& folder) {
  const std::wstring wide = Utf8ToWide(folder);
  if (wide.empty()) return false;
  return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr,
                                                 nullptr, SW_SHOWNORMAL)) > 32;
}

bool RevealFile(const std::string& file) {
  const std::wstring wide = Utf8ToWide(file);
  if (wide.empty()) return false;
  const std::wstring args = L"/select,\"" + wide + L"\"";
  return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", L"explorer.exe",
                                                 args.c_str(), nullptr, SW_SHOWNORMAL)) > 32;
}

}  // namespace veyra::platform
