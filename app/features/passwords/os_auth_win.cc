// Windows part of os_auth.h. Covers: PWD-003
#if defined(_WIN32)

#include "app/features/passwords/os_auth.h"

#include <windows.h>
#include <lmcons.h>
#include <wincred.h>
#include <combaseapi.h>

#pragma comment(lib, "ole32.lib")

#include <string>
#include <vector>

#pragma comment(lib, "credui.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "user32.lib")

namespace veyra::passwords {
namespace {

std::wstring Widen(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring out(static_cast<size_t>(n > 0 ? n : 0), L'\0');
  if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
  return out;
}

}  // namespace

const char* ReauthPlatform() { return "windows"; }

void* ForegroundWindowOfThisProcess() {
  HWND hwnd = GetForegroundWindow();
  if (!hwnd) return nullptr;
  DWORD pid = 0;
  GetWindowThreadProcessId(hwnd, &pid);
  return pid == GetCurrentProcessId() ? hwnd : nullptr;
}

AuthResult AuthenticateUser(void* parent, const std::string& reason_utf8) {
  wchar_t user[UNLEN + 1] = {};
  DWORD user_len = UNLEN + 1;
  if (!GetUserNameW(user, &user_len)) return AuthResult::kFailed;

  const std::wstring reason = Widen(reason_utf8);
  CREDUI_INFOW info = {};
  info.cbSize = sizeof(info);
  info.hwndParent = static_cast<HWND>(parent);
  info.pszCaptionText = L"Veyra";
  info.pszMessageText = reason.c_str();

  // The current user, pre-selected.
  DWORD in_size = 0;
  CredPackAuthenticationBufferW(0, user, const_cast<wchar_t*>(L""), nullptr, &in_size);
  std::vector<BYTE> in_buffer(in_size);
  if (in_size == 0 ||
      !CredPackAuthenticationBufferW(0, user, const_cast<wchar_t*>(L""), in_buffer.data(), &in_size)) {
    in_buffer.clear();
    in_size = 0;
  }

  DWORD auth_error = 0;
  for (int attempt = 0; attempt < 3; ++attempt) {
    ULONG package = 0;
    void* out = nullptr;
    ULONG out_size = 0;
    BOOL save = FALSE;
    const DWORD r = CredUIPromptForWindowsCredentialsW(
        &info, auth_error, &package, in_buffer.empty() ? nullptr : in_buffer.data(), in_size, &out,
        &out_size, &save, CREDUIWIN_ENUMERATE_CURRENT_USER);
    if (r == ERROR_CANCELLED) return AuthResult::kCancelled;
    if (r != NO_ERROR || !out) return AuthResult::kFailed;

    wchar_t name[CREDUI_MAX_USERNAME_LENGTH + 1] = {};
    wchar_t domain[CREDUI_MAX_DOMAIN_TARGET_LENGTH + 1] = {};
    wchar_t password[CREDUI_MAX_PASSWORD_LENGTH + 1] = {};
    DWORD name_len = CREDUI_MAX_USERNAME_LENGTH + 1;
    DWORD domain_len = CREDUI_MAX_DOMAIN_TARGET_LENGTH + 1;
    DWORD password_len = CREDUI_MAX_PASSWORD_LENGTH + 1;
    bool ok = false;
    if (CredUnPackAuthenticationBufferW(CRED_PACK_PROTECTED_CREDENTIALS, out, out_size, name,
                                        &name_len, domain, &domain_len, password, &password_len)) {
      // "DOMAIN\user" or "user@domain" in |name|: let LogonUser parse it.
      wchar_t user_part[CREDUI_MAX_USERNAME_LENGTH + 1] = {};
      wchar_t domain_part[CREDUI_MAX_DOMAIN_TARGET_LENGTH + 1] = {};
      const wchar_t* logon_user = name;
      const wchar_t* logon_domain = domain[0] ? domain : nullptr;
      if (CredUIParseUserNameW(name, user_part, CREDUI_MAX_USERNAME_LENGTH + 1, domain_part,
                               CREDUI_MAX_DOMAIN_TARGET_LENGTH + 1) == NO_ERROR) {
        logon_user = user_part;
        logon_domain = domain_part[0] ? domain_part : logon_domain;
      }
      HANDLE token = nullptr;
      ok = LogonUserW(logon_user, logon_domain, password, LOGON32_LOGON_INTERACTIVE,
                      LOGON32_PROVIDER_DEFAULT, &token) != FALSE;
      if (token) CloseHandle(token);
      auth_error = ok ? 0 : GetLastError();
      // An account without a password: Windows refuses blank-password logons by policy, which
      // still proves the empty answer was right (Chromium's check).
      if (!ok && auth_error == ERROR_ACCOUNT_RESTRICTION && password[0] == L'\0') ok = true;
      SecureZeroMemory(user_part, sizeof(user_part));
    }
    SecureZeroMemory(password, sizeof(password));
    SecureZeroMemory(out, out_size);
    CoTaskMemFree(out);
    if (ok) return AuthResult::kOk;
    if (auth_error != ERROR_LOGON_FAILURE) return AuthResult::kFailed;
  }
  return AuthResult::kFailed;
}

uint64_t CopyToClipboard(const std::string& text_utf8, bool sensitive) {
  std::wstring text = Widen(text_utf8);
  if (!OpenClipboard(nullptr)) return 0;
  EmptyClipboard();
  const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
  HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
  bool ok = false;
  if (mem) {
    if (void* p = GlobalLock(mem)) {
      memcpy(p, text.c_str(), bytes);
      GlobalUnlock(mem);
      ok = SetClipboardData(CF_UNICODETEXT, mem) != nullptr;
    }
    if (!ok) GlobalFree(mem);
  }
  if (ok && sensitive) {
    // Keep it out of clipboard history (Win+V), cloud clipboard and clipboard monitors.
    auto set_dword = [](const wchar_t* format, DWORD value) {
      const UINT id = RegisterClipboardFormatW(format);
      HGLOBAL m = id ? GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD)) : nullptr;
      if (!m) return;
      if (void* p = GlobalLock(m)) {
        memcpy(p, &value, sizeof(value));
        GlobalUnlock(m);
        if (SetClipboardData(id, m)) return;
      }
      GlobalFree(m);
    };
    set_dword(L"ExcludeClipboardContentFromMonitorProcessing", 1);
    set_dword(L"CanIncludeInClipboardHistory", 0);
    set_dword(L"CanUploadToCloudClipboard", 0);
  }
  CloseClipboard();
  // The wide copy held the text too.
  SecureZeroMemory(text.data(), text.size() * sizeof(wchar_t));
  return ok ? GetClipboardSequenceNumber() : 0;
}

void ClearClipboardIfUnchanged(uint64_t token) {
  if (!token || GetClipboardSequenceNumber() != token) return;
  if (!OpenClipboard(nullptr)) return;
  EmptyClipboard();
  CloseClipboard();
}

}  // namespace veyra::passwords

#endif  // _WIN32
