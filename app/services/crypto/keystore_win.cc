// Windows OS keystore of crypto.h: one DPAPI-protected file per item (current user scope,
// CRYPTPROTECT_UI_FORBIDDEN) under <user data>/Keystore/item-<name>.dpapi. Writes go to a temporary
// file that replaces the item atomically (MoveFileExW, write-through). The DPAPI "optional entropy"
// is bound to the item name, so a file copied over another item's name does not decrypt.
// Reads: only a missing file (or folder) is kNotFound; a file that exists but cannot be opened, read
// or decrypted (DPAPI of another user / PC) is kError and stays untouched.
// Covers: ARC-022, PWD-003 (keystore part)

#if defined(_WIN32)

#include "app/services/crypto/crypto.h"
#include "app/services/crypto/keystore_name.h"

#include "veyra_build_config.h"

#include <windows.h>
#include <wincrypt.h>
#include <dpapi.h>

#include <mutex>
#include <string>

#pragma comment(lib, "crypt32.lib")

namespace veyra::crypto {

namespace {

std::mutex& RootMutex() {
  static std::mutex m;
  return m;
}

std::wstring& RootStorage() {
  static std::wstring root;
  return root;
}

std::wstring Widen(std::string_view utf8) {
  if (utf8.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(),
                                    static_cast<int>(utf8.size()), nullptr, 0);
  if (n <= 0) return {};
  std::wstring out(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()),
                      out.data(), n);
  return out;
}

// <root>\Keystore, or empty when no root was set.
std::wstring KeystoreDir() {
  std::lock_guard<std::mutex> lock(RootMutex());
  if (RootStorage().empty()) return {};
  std::wstring dir = RootStorage();
  if (dir.back() != L'\\' && dir.back() != L'/') dir += L'\\';
  dir += L"Keystore";
  return dir;
}

std::wstring ItemPath(const std::wstring& dir, std::string_view name) {
  return dir + L"\\item-" + Widen(name) + L".dpapi";
}

std::string EntropyFor(std::string_view name) {
  return std::string("veyra-keystore/v1/") + std::string(name);
}

// Serializes writers in this process (the temporary file name is per item).
std::mutex& WriteMutex() {
  static std::mutex m;
  return m;
}

bool WriteAll(HANDLE file, const BYTE* data, DWORD size) {
  DWORD done = 0;
  while (done < size) {
    DWORD wrote = 0;
    if (!WriteFile(file, data + done, size - done, &wrote, nullptr) || wrote == 0) return false;
    done += wrote;
  }
  return true;
}

#if VEYRA_TEST_HOOKS
// "--<name>" as one argument of this process's command line (crypto has no CEF command line).
bool HasProcessSwitch(const char* name) {
  const std::wstring arg = L"--" + Widen(name);
  const wchar_t* line = GetCommandLineW();
  if (!line) return false;
  const std::wstring all(line);
  for (size_t at = all.find(arg); at != std::wstring::npos; at = all.find(arg, at + 1)) {
    const size_t after = at + arg.size();
    const bool starts = at == 0 || all[at - 1] == L' ' || all[at - 1] == L'"' || all[at - 1] == L'\t';
    const bool ends = after == all.size() || all[after] == L' ' || all[after] == L'"' || all[after] == L'\t';
    if (starts && ends) return true;
  }
  return false;
}

// The keystore simulates a refused item (crypto.h): the switch, and <root>/keystore-locked.test.
bool TestLocked() {
  static const bool on = HasProcessSwitch("veyra-keystore-locked-test");
  if (!on) return false;
  std::wstring root;
  {
    std::lock_guard<std::mutex> lock(RootMutex());
    root = RootStorage();
  }
  if (root.empty()) return false;
  if (root.back() != L'\\' && root.back() != L'/') root += L'\\';
  return GetFileAttributesW((root + L"keystore-locked.test").c_str()) != INVALID_FILE_ATTRIBUTES;
}
#else
constexpr bool TestLocked() { return false; }
#endif

}  // namespace

void SetKeystoreRoot(const std::string& utf8_dir) {
  std::lock_guard<std::mutex> lock(RootMutex());
  RootStorage() = Widen(utf8_dir);
}

bool KeystorePut(std::string_view name, const Bytes& secret) {
  if (!IsValidKeystoreName(name)) return false;
  if (TestLocked()) return false;
  const std::wstring dir = KeystoreDir();
  if (dir.empty()) return false;
  if (!CreateDirectoryW(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
    return false;
  }
  std::string entropy = EntropyFor(name);
  DATA_BLOB in{static_cast<DWORD>(secret.size()), const_cast<BYTE*>(secret.data())};
  DATA_BLOB ent{static_cast<DWORD>(entropy.size()), reinterpret_cast<BYTE*>(entropy.data())};
  DATA_BLOB out{};
  if (!CryptProtectData(&in, L"Veyra", &ent, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
    return false;
  }
  const std::wstring path = ItemPath(dir, name);
  const std::wstring tmp = path + L".tmp";
  bool ok = false;
  {
    std::lock_guard<std::mutex> lock(WriteMutex());
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
      ok = WriteAll(f, out.pbData, out.cbData) && FlushFileBuffers(f);
      CloseHandle(f);
      if (ok) {
        ok = MoveFileExW(tmp.c_str(), path.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
      }
      if (!ok) DeleteFileW(tmp.c_str());
    }
  }
  SecureZeroMemory(out.pbData, out.cbData);
  LocalFree(out.pbData);
  return ok;
}

KeystoreItem KeystoreRead(std::string_view name) {
  KeystoreItem item;
  if (!IsValidKeystoreName(name)) return item;  // kNotFound: no such item can exist
  auto fail = [&item](DWORD err) {
    item.status = KeystoreStatus::kError;
    item.os_error = static_cast<int>(err);
    return item;
  };
  if (TestLocked()) return fail(ERROR_ACCESS_DENIED);
  const std::wstring dir = KeystoreDir();
  if (dir.empty()) return fail(ERROR_NOT_READY);  // No root set: the keystore is not usable yet.
  HANDLE f = CreateFileW(ItemPath(dir, name).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) {
    const DWORD err = GetLastError();
    // Only "no such file / folder" is a definite answer; a sharing violation, access denied or a
    // disk error leaves the item where it is.
    if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) return item;
    return fail(err);
  }
  LARGE_INTEGER size{};
  Bytes blob;
  bool ok = GetFileSizeEx(f, &size) && size.QuadPart > 0 && size.QuadPart < (1 << 20);
  if (ok) {
    blob.resize(static_cast<size_t>(size.QuadPart));
    DWORD got = 0;
    ok = ReadFile(f, blob.data(), static_cast<DWORD>(blob.size()), &got, nullptr) &&
         got == blob.size();
  }
  const DWORD read_err = ok ? 0 : GetLastError();
  CloseHandle(f);
  // An empty or unreadable file exists: damaged or busy, not "missing".
  if (!ok) return fail(read_err ? read_err : static_cast<DWORD>(ERROR_INVALID_DATA));
  std::string entropy = EntropyFor(name);
  DATA_BLOB in{static_cast<DWORD>(blob.size()), blob.data()};
  DATA_BLOB ent{static_cast<DWORD>(entropy.size()), reinterpret_cast<BYTE*>(entropy.data())};
  DATA_BLOB out{};
  if (!CryptUnprotectData(&in, nullptr, &ent, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
    // Another Windows user, a profile restored on another PC, a damaged file: the file stays.
    return fail(GetLastError());
  }
  item.status = KeystoreStatus::kOk;
  item.value.assign(out.pbData, out.pbData + out.cbData);
  SecureZeroMemory(out.pbData, out.cbData);
  LocalFree(out.pbData);
  return item;
}

bool KeystoreDelete(std::string_view name) {
  if (!IsValidKeystoreName(name)) return false;
  if (TestLocked()) return false;
  const std::wstring dir = KeystoreDir();
  if (dir.empty()) return false;
  const std::wstring path = ItemPath(dir, name);
  if (DeleteFileW(path.c_str())) return true;
  const DWORD err = GetLastError();
  return err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND;
}

}  // namespace veyra::crypto

#endif  // defined(_WIN32)
