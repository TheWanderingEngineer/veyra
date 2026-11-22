#include "app/platform/update_platform.h"

#include <windows.h>

#include <aclapi.h>
#include <sddl.h>

#include "app/services/update/win_args.h"

namespace veyra::platform {
namespace {

std::wstring Wide(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring out(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
  return out;
}

std::string Utf8(const std::wstring& w) {
  if (w.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0,
                                    nullptr, nullptr);
  std::string out(static_cast<size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr,
                      nullptr);
  return out;
}

std::wstring MutexName(const std::string& name) { return L"Local\\" + Wide(name); }

}  // namespace

bool UpdaterSupported() { return true; }

std::string ExecutablePath() {
  std::wstring buf(MAX_PATH, L'\0');
  while (true) {
    const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (n == 0) return {};
    if (n < buf.size()) {
      buf.resize(n);
      return Utf8(buf);
    }
    if (buf.size() > 32768) return {};
    buf.resize(buf.size() * 2);
  }
}

int CurrentProcessId() { return static_cast<int>(GetCurrentProcessId()); }

bool LaunchDetached(const std::string& exe, const std::vector<std::string>& args,
                    const std::string& working_dir) {
  std::wstring cmd = Wide(update::BuildWindowsCommandLine(exe, args));
  const std::wstring wexe = Wide(exe);
  const std::wstring wdir = Wide(working_dir);
  STARTUPINFOW si = {};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi = {};
  if (!CreateProcessW(wexe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                      CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP, nullptr,
                      wdir.empty() ? nullptr : wdir.c_str(), &si, &pi)) {
    return false;
  }
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return true;
}

void HoldNamedMutex(const std::string& name) {
  static HANDLE held = nullptr;  // Released by the OS at process exit.
  if (held) return;
  held = CreateMutexW(nullptr, FALSE, MutexName(name).c_str());
}

bool IsNamedMutexHeld(const std::string& name) {
  HANDLE h = OpenMutexW(SYNCHRONIZE, FALSE, MutexName(name).c_str());
  if (!h) return false;
  CloseHandle(h);
  return true;
}

bool GrantSandboxReadAccess(const std::string& dir) {
  // *S-1-15-2-2 = ALL RESTRICTED APPLICATION PACKAGES (as icacls in CEF's
  // SET_LPAC_ACLS): read + execute, inherited by folders and files.
  PSID sid = nullptr;
  if (!ConvertStringSidToSidW(L"S-1-15-2-2", &sid)) return false;
  const std::wstring wdir = Wide(dir);
  PACL old_dacl = nullptr;
  PSECURITY_DESCRIPTOR sd = nullptr;
  bool ok = false;
  if (GetNamedSecurityInfoW(wdir.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr,
                            nullptr, &old_dacl, nullptr, &sd) == ERROR_SUCCESS) {
    EXPLICIT_ACCESSW ea = {};
    ea.grfAccessPermissions = GENERIC_READ | GENERIC_EXECUTE;
    ea.grfAccessMode = GRANT_ACCESS;
    ea.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
    ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ea.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
    ea.Trustee.ptstrName = static_cast<LPWSTR>(sid);
    PACL new_dacl = nullptr;
    if (SetEntriesInAclW(1, &ea, old_dacl, &new_dacl) == ERROR_SUCCESS) {
      ok = SetNamedSecurityInfoW(const_cast<LPWSTR>(wdir.c_str()), SE_FILE_OBJECT,
                                 DACL_SECURITY_INFORMATION, nullptr, nullptr, new_dacl,
                                 nullptr) == ERROR_SUCCESS;
      LocalFree(new_dacl);
    }
    LocalFree(sd);
  }
  LocalFree(sid);
  return ok;
}

}  // namespace veyra::platform
