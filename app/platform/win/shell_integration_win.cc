// Windows shell integration (app/platform/shell_integration.h). Everything
// is per user (HKCU, PLT-006); nothing here needs admin rights. CEF-free:
// compiled into veyra.dll and the launcher.

#include "app/platform/shell_integration.h"

#include <windows.h>

#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <string>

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

// True if HKCU\|key| exists and has no values and no subkeys.
bool IsEmptyKey(const std::wstring& key) {
  HKEY h = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, KEY_QUERY_VALUE, &h) != ERROR_SUCCESS) {
    return false;
  }
  DWORD subkeys = 0;
  DWORD values = 0;
  const bool ok = RegQueryInfoKeyW(h, nullptr, nullptr, nullptr, &subkeys, nullptr, nullptr, &values,
                                   nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
  RegCloseKey(h);
  return ok && subkeys == 0 && values == 0;
}

// PROPVARIANT holding a copy of |s| (VT_LPWSTR), without propsys.lib.
bool StringVariant(const std::wstring& s, PROPVARIANT* v) {
  PropVariantInit(v);
  v->pwszVal = static_cast<wchar_t*>(CoTaskMemAlloc((s.size() + 1) * sizeof(wchar_t)));
  if (!v->pwszVal) return false;
  v->vt = VT_LPWSTR;
  memcpy(v->pwszVal, s.c_str(), (s.size() + 1) * sizeof(wchar_t));
  return true;
}

}  // namespace

bool ShellIntegrationSupported() { return true; }

std::string ReadUserRegistryString(const std::string& key, const std::string& name) {
  const std::wstring wkey = Wide(key);
  const std::wstring wname = Wide(name);
  DWORD bytes = 0;
  if (RegGetValueW(HKEY_CURRENT_USER, wkey.c_str(), wname.empty() ? nullptr : wname.c_str(),
                   RRF_RT_REG_SZ, nullptr, nullptr, &bytes) != ERROR_SUCCESS ||
      bytes == 0 || bytes > 64 * 1024) {
    return {};
  }
  std::wstring buf(bytes / sizeof(wchar_t) + 1, L'\0');
  DWORD size = static_cast<DWORD>(buf.size() * sizeof(wchar_t));
  if (RegGetValueW(HKEY_CURRENT_USER, wkey.c_str(), wname.empty() ? nullptr : wname.c_str(),
                   RRF_RT_REG_SZ, nullptr, buf.data(), &size) != ERROR_SUCCESS) {
    return {};
  }
  buf.resize(wcsnlen(buf.c_str(), buf.size()));
  return Utf8(buf);
}

bool UserRegistryValueExists(const std::string& key, const std::string& name) {
  const std::wstring wkey = Wide(key);
  const std::wstring wname = Wide(name);
  return RegGetValueW(HKEY_CURRENT_USER, wkey.c_str(), wname.empty() ? nullptr : wname.c_str(),
                      RRF_RT_ANY, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

std::string UserChoiceProgId(const std::string& assoc_root, const std::string& scheme) {
  for (const std::string& key : shell::UserChoiceKeys(assoc_root, scheme)) {
    std::string id = ReadUserRegistryString(key, "ProgId");
    if (!id.empty()) return id;
  }
  return {};
}

bool OpenDefaultAppsSettings() {
  const HINSTANCE r = ShellExecuteW(nullptr, L"open", Wide(shell::kDefaultAppsUri).c_str(), nullptr,
                                    nullptr, SW_SHOWNORMAL);
  return reinterpret_cast<INT_PTR>(r) > 32;
}

bool WriteRegistration(const shell::RegistrationPlan& plan) {
  bool ok = true;
  auto write = [&ok](const shell::RegValue& v) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, Wide(v.key).c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr,
                        &key, nullptr) != ERROR_SUCCESS) {
      ok = false;
      return;
    }
    const std::wstring name = Wide(v.name);
    const std::wstring data = Wide(v.data);
    ok = RegSetValueExW(key, name.empty() ? nullptr : name.c_str(), 0, REG_SZ,
                        reinterpret_cast<const BYTE*>(data.c_str()),
                        static_cast<DWORD>((data.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS &&
         ok;
    RegCloseKey(key);
  };
  for (const shell::RegValue& v : plan.values) write(v);
  for (const shell::RegValue& v : plan.shared_values) write(v);
  return ok;
}

bool RemoveRegistration(const shell::RegistrationPlan& plan) {
  bool ok = true;
  for (const std::string& key : plan.owned_keys) {
    const LSTATUS r = RegDeleteTreeW(HKEY_CURRENT_USER, Wide(key).c_str());
    if (r != ERROR_SUCCESS && r != ERROR_FILE_NOT_FOUND) ok = false;
    RegDeleteKeyW(HKEY_CURRENT_USER, Wide(key).c_str());
  }
  for (const shell::RegValue& v : plan.shared_values) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, Wide(v.key).c_str(), 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS) {
      continue;
    }
    const std::wstring name = Wide(v.name);
    const LSTATUS r = RegDeleteValueW(key, name.c_str());
    if (r != ERROR_SUCCESS && r != ERROR_FILE_NOT_FOUND) ok = false;
    RegCloseKey(key);
  }
  // Only keys that are now completely empty (RegDeleteKeyW would also delete
  // a key that still has values).
  for (const std::string& key : plan.prune_if_empty) {
    const std::wstring w = Wide(key);
    if (IsEmptyKey(w)) RegDeleteKeyW(HKEY_CURRENT_USER, w.c_str());
  }
  return ok;
}

void NotifyAssociationsChanged() { SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr); }

void SetProcessAppUserModelId(const std::string& id) {
  if (id.empty() || id.size() > 128) return;
  SetCurrentProcessExplicitAppUserModelID(Wide(id).c_str());
}

bool UpdateJumpList(const std::string& app_id, const std::string& exe,
                    const std::vector<shell::JumpTask>& tasks) {
  const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  bool ok = false;
  ICustomDestinationList* list = nullptr;
  IObjectCollection* items = nullptr;
  if (SUCCEEDED(CoCreateInstance(CLSID_DestinationList, nullptr, CLSCTX_INPROC_SERVER,
                                 IID_PPV_ARGS(&list))) &&
      SUCCEEDED(list->SetAppID(Wide(app_id).c_str())) &&
      SUCCEEDED(CoCreateInstance(CLSID_EnumerableObjectCollection, nullptr, CLSCTX_INPROC_SERVER,
                                 IID_PPV_ARGS(&items)))) {
    UINT max_slots = 0;
    IObjectArray* removed = nullptr;
    if (SUCCEEDED(list->BeginList(&max_slots, IID_PPV_ARGS(&removed)))) {
      if (removed) removed->Release();
      // PKEY_Title (propkey.h), spelled out to avoid propsys.lib.
      static const PROPERTYKEY kTitle = {
          {0xF29F85E0, 0x4FF9, 0x1068, {0xAB, 0x91, 0x08, 0x00, 0x2B, 0x27, 0xB3, 0xD9}}, 2};
      for (const shell::JumpTask& task : tasks) {
        IShellLinkW* link = nullptr;
        if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) {
          continue;
        }
        link->SetPath(Wide(exe).c_str());
        link->SetArguments(Wide(task.args).c_str());
        link->SetIconLocation(Wide(exe).c_str(), 0);
        link->SetDescription(Wide(task.title).c_str());
        IPropertyStore* store = nullptr;
        if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&store)))) {
          PROPVARIANT title;
          if (StringVariant(Wide(task.title), &title)) {
            store->SetValue(kTitle, title);
            store->Commit();
          }
          PropVariantClear(&title);
          store->Release();
        }
        items->AddObject(link);
        link->Release();
      }
      IObjectArray* array = nullptr;
      if (SUCCEEDED(items->QueryInterface(IID_PPV_ARGS(&array)))) {
        ok = SUCCEEDED(list->AddUserTasks(array)) && SUCCEEDED(list->CommitList());
        array->Release();
      }
    }
  }
  if (items) items->Release();
  if (list) list->Release();
  if (SUCCEEDED(init)) CoUninitialize();
  return ok;
}

bool IsUserDataRootInUse(const std::string& root) {
  if (root.empty()) return false;
  // Chromium's process singleton keeps <root>\lockfile open for writing for
  // as long as the browser runs; an exclusive open then fails.
  const std::wstring lock = Wide(root) + L"\\lockfile";
  HANDLE h = CreateFileW(lock.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                         nullptr);
  if (h != INVALID_HANDLE_VALUE) {
    CloseHandle(h);
    return false;
  }
  return GetLastError() == ERROR_SHARING_VIOLATION;
}

namespace {

std::function<void()>& SessionEndCallback() {
  static std::function<void()> callback;
  return callback;
}

// A hidden top-level window: only top-level windows get the broadcast
// WM_QUERYENDSESSION / WM_ENDSESSION (a message-only window does not).
LRESULT CALLBACK SessionEndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
  switch (msg) {
    case WM_QUERYENDSESSION:
      return TRUE;  // Never block a log off; the session is saved below.
    case WM_ENDSESSION:
      if (wparam) {
        // Once: the session ends for good and the process ends after this.
        std::function<void()> callback = std::move(SessionEndCallback());
        SessionEndCallback() = nullptr;
        if (callback) callback();
      }
      return 0;
    default:
      return DefWindowProcW(hwnd, msg, wparam, lparam);
  }
}

}  // namespace

void WatchSessionEnd(std::function<void()> on_end) {
  static bool created = false;
  SessionEndCallback() = std::move(on_end);
  if (created) return;
  created = true;
  WNDCLASSEXW wc = {};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = SessionEndProc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = kSessionEndWindowClass;
  RegisterClassExW(&wc);
  // Never shown, no taskbar button (WS_EX_TOOLWINDOW), zero size.
  CreateWindowExW(WS_EX_TOOLWINDOW, kSessionEndWindowClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr,
                  nullptr, wc.hInstance, nullptr);
}

}  // namespace veyra::platform
