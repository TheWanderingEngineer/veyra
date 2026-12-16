// Windows part of os_auth.h. Covers: PWD-003
#if defined(_WIN32)

#include "app/features/passwords/os_auth.h"

#include <windows.h>
#include <lmcons.h>
#include <wincred.h>
#include <combaseapi.h>
#include <roapi.h>
#include <UserConsentVerifierInterop.h>
#include <windows.foundation.h>
#include <windows.security.credentials.ui.h>
#include <wrl/client.h>
#include <wrl/event.h>
#include <wrl/implements.h>
#include <wrl/wrappers/corewrappers.h>

#include <memory>
#include <string>
#include <vector>

#include "app/features/passwords/core/reauth_policy.h"

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "credui.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "runtimeobject.lib")

namespace veyra::passwords {
namespace {

namespace wui = ABI::Windows::Security::Credentials::UI;
using ABI::Windows::Foundation::IAsyncOperation;
using ABI::Windows::Foundation::IAsyncOperationCompletedHandler;
using Microsoft::WRL::ComPtr;

std::wstring Widen(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring out(static_cast<size_t>(n > 0 ? n : 0), L'\0');
  if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
  return out;
}

// Waits (this thread blocks) for a WinRT async operation, at most |timeout_ms|; false if it did
// not complete (cancelled after a timeout). The completion handler only touches shared state, so a
// late completion after a timeout is harmless.
template <typename T>
bool Await(IAsyncOperation<T>* op, T* result, DWORD timeout_ms = INFINITE) {
  struct State {
    HANDLE event = CreateEventExW(nullptr, nullptr, CREATE_EVENT_MANUAL_RESET, EVENT_ALL_ACCESS);
    AsyncStatus status = AsyncStatus::Started;
    ~State() {
      if (event) CloseHandle(event);
    }
  };
  auto state = std::make_shared<State>();
  if (!op || !state->event) return false;
  auto handler = Microsoft::WRL::Callback<
      Microsoft::WRL::Implements<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                 IAsyncOperationCompletedHandler<T>, Microsoft::WRL::FtmBase>>(
      [state](IAsyncOperation<T>*, AsyncStatus s) {
        state->status = s;
        SetEvent(state->event);
        return S_OK;
      });
  if (!handler || FAILED(op->put_Completed(handler.Get()))) return false;
  if (WaitForSingleObject(state->event, timeout_ms) != WAIT_OBJECT_0) {
    ComPtr<ABI::Windows::Foundation::IAsyncInfo> info;
    if (SUCCEEDED(op->QueryInterface(IID_PPV_ARGS(&info)))) info->Cancel();
    return false;
  }
  return state->status == AsyncStatus::Completed && SUCCEEDED(op->GetResults(result));
}
// Windows Runtime on this (prompt) thread, for the scope.
class RoScope {
 public:
  RoScope() : ok_(SUCCEEDED(RoInitialize(RO_INIT_MULTITHREADED))) {}
  ~RoScope() {
    if (ok_) RoUninitialize();
  }
  RoScope(const RoScope&) = delete;
  RoScope& operator=(const RoScope&) = delete;

 private:
  bool ok_;
};

// Asking Windows whether Hello is set up answers at once; a stuck call falls back to the password.
constexpr DWORD kCheckTimeoutMs = 10000;

template <typename I>
ComPtr<I> HelloFactory() {
  ComPtr<I> factory;
  const Microsoft::WRL::Wrappers::HStringReference name(
      RuntimeClass_Windows_Security_Credentials_UI_UserConsentVerifier);
  if (FAILED(RoGetActivationFactory(name.Get(), IID_PPV_ARGS(&factory)))) return nullptr;
  return factory;
}

HelloAvailability HelloCheck() {
  ComPtr<wui::IUserConsentVerifierStatics> statics =
      HelloFactory<wui::IUserConsentVerifierStatics>();
  ComPtr<IAsyncOperation<wui::UserConsentVerifierAvailability>> op;
  wui::UserConsentVerifierAvailability a = wui::UserConsentVerifierAvailability_DeviceNotPresent;
  if (!statics || FAILED(statics->CheckAvailabilityAsync(&op)) || !Await(op.Get(), &a, kCheckTimeoutMs)) {
    return HelloAvailability::kError;
  }
  switch (a) {
    case wui::UserConsentVerifierAvailability_Available:
      return HelloAvailability::kAvailable;
    case wui::UserConsentVerifierAvailability_DeviceNotPresent:
      return HelloAvailability::kDeviceNotPresent;
    case wui::UserConsentVerifierAvailability_NotConfiguredForUser:
      return HelloAvailability::kNotConfiguredForUser;
    case wui::UserConsentVerifierAvailability_DisabledByPolicy:
      return HelloAvailability::kDisabledByPolicy;
    case wui::UserConsentVerifierAvailability_DeviceBusy:
      return HelloAvailability::kDeviceBusy;
    default:
      return HelloAvailability::kError;
  }
}

// The Windows Hello prompt (PIN, fingerprint or face) in front of |parent|.
HelloResult HelloVerify(HWND parent, const std::wstring& reason) {
  if (!parent) return HelloResult::kError;  // The interop needs the window it belongs to.
  ComPtr<IUserConsentVerifierInterop> interop = HelloFactory<IUserConsentVerifierInterop>();
  const Microsoft::WRL::Wrappers::HStringReference message(reason.c_str(),
                                                           static_cast<unsigned>(reason.size()));
  ComPtr<IAsyncOperation<wui::UserConsentVerificationResult>> op;
  wui::UserConsentVerificationResult r = wui::UserConsentVerificationResult_Canceled;
  if (!interop ||
      FAILED(
          interop->RequestVerificationForWindowAsync(parent, message.Get(), IID_PPV_ARGS(&op))) ||
      !Await(op.Get(), &r)) {
    return HelloResult::kError;
  }
  switch (r) {
    case wui::UserConsentVerificationResult_Verified:
      return HelloResult::kVerified;
    case wui::UserConsentVerificationResult_DeviceNotPresent:
      return HelloResult::kDeviceNotPresent;
    case wui::UserConsentVerificationResult_NotConfiguredForUser:
      return HelloResult::kNotConfiguredForUser;
    case wui::UserConsentVerificationResult_DisabledByPolicy:
      return HelloResult::kDisabledByPolicy;
    case wui::UserConsentVerificationResult_DeviceBusy:
      return HelloResult::kDeviceBusy;
    case wui::UserConsentVerificationResult_RetriesExhausted:
      return HelloResult::kRetriesExhausted;
    case wui::UserConsentVerificationResult_Canceled:
      return HelloResult::kCanceled;
    default:
      return HelloResult::kError;
  }
}

AuthResult PasswordPrompt(void* parent, const std::string& reason_utf8);

}  // namespace

const char* ReauthPlatform() { return "windows"; }

void* ForegroundWindowOfThisProcess() {
  HWND hwnd = GetForegroundWindow();
  if (!hwnd) return nullptr;
  DWORD pid = 0;
  GetWindowThreadProcessId(hwnd, &pid);
  return pid == GetCurrentProcessId() ? hwnd : nullptr;
}

uint64_t ReauthLockEpoch() { return 0; }

AuthResult AuthenticateUser(void* parent, const std::string& reason_utf8) {
  ReauthStep step;
  {
    RoScope ro;
    step = FirstStep(HelloCheck());
    if (step == ReauthStep::kUseHello)
      step = AfterHello(HelloVerify(static_cast<HWND>(parent), Widen(reason_utf8)));
  }
  switch (step) {
    case ReauthStep::kSucceeded:
      return AuthResult::kOk;
    case ReauthStep::kCancelled:
      return AuthResult::kCancelled;
    case ReauthStep::kUsePasswordPrompt:
      return PasswordPrompt(parent, reason_utf8);
    default:
      return AuthResult::kFailed;
  }
}

namespace {

// The Windows Security credential prompt for the signed-in user, verified with LogonUser.
AuthResult PasswordPrompt(void* parent, const std::string& reason_utf8) {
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

}  // namespace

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
