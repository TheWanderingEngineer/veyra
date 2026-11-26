// Windows OS keystore of crypto.h: one DPAPI-protected file per item (current user scope,
// CRYPTPROTECT_UI_FORBIDDEN) under <user data>/Keystore/item-<name>.dpapi. Writes go to a temporary
// file that replaces the item atomically (MoveFileExW, write-through). The DPAPI "optional entropy"
// is bound to the item name, so a file copied over another item's name does not decrypt.
// Covers: ARC-022, PWD-003 (keystore part)

#if defined(_WIN32)

#include "app/services/crypto/crypto.h"
#include "app/services/crypto/keystore_name.h"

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

}  // namespace

void SetKeystoreRoot(const std::string& utf8_dir) {
  std::lock_guard<std::mutex> lock(RootMutex());
  RootStorage() = Widen(utf8_dir);
}

bool KeystorePut(std::string_view name, const Bytes& secret) {
  if (!IsValidKeystoreName(name)) return false;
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

std::optional<Bytes> KeystoreGet(std::string_view name) {
  if (!IsValidKeystoreName(name)) return std::nullopt;
  const std::wstring dir = KeystoreDir();
  if (dir.empty()) return std::nullopt;
  HANDLE f = CreateFileW(ItemPath(dir, name).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) return std::nullopt;
  LARGE_INTEGER size{};
  Bytes blob;
  bool ok = GetFileSizeEx(f, &size) && size.QuadPart > 0 && size.QuadPart < (1 << 20);
  if (ok) {
    blob.resize(static_cast<size_t>(size.QuadPart));
    DWORD got = 0;
    ok = ReadFile(f, blob.data(), static_cast<DWORD>(blob.size()), &got, nullptr) &&
         got == blob.size();
  }
  CloseHandle(f);
  if (!ok) return std::nullopt;
  std::string entropy = EntropyFor(name);
  DATA_BLOB in{static_cast<DWORD>(blob.size()), blob.data()};
  DATA_BLOB ent{static_cast<DWORD>(entropy.size()), reinterpret_cast<BYTE*>(entropy.data())};
  DATA_BLOB out{};
  if (!CryptUnprotectData(&in, nullptr, &ent, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
    return std::nullopt;
  }
  Bytes secret(out.pbData, out.pbData + out.cbData);
  SecureZeroMemory(out.pbData, out.cbData);
  LocalFree(out.pbData);
  return secret;
}

bool KeystoreDelete(std::string_view name) {
  if (!IsValidKeystoreName(name)) return false;
  const std::wstring dir = KeystoreDir();
  if (dir.empty()) return false;
  const std::wstring path = ItemPath(dir, name);
  if (DeleteFileW(path.c_str())) return true;
  const DWORD err = GetLastError();
  return err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND;
}

}  // namespace veyra::crypto

#endif  // defined(_WIN32)
