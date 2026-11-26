// macOS OS keystore of crypto.h: generic-password Keychain items, service "Veyra", account = item
// name, accessible after first unlock on this device only (never synced to iCloud Keychain).
// Uses only the Security framework's C API (no Objective-C objects).
//
// Test builds only (VEYRA_TEST_HOOKS): with --veyra-test-file-keystore, or Chromium's mock keychain
// switch (which every automated macOS run passes), items are plain files under
// <user data>/TestKeystore/item-<name>.bin (mode 0600) instead of Keychain items, so test runs
// never write into the login keychain and never cause a Keychain dialog (docs/MAC_BUILD.md).
// Covers: ARC-022, PWD-003 (keystore part)

#include "app/services/crypto/crypto.h"
#include "app/services/crypto/keystore_name.h"

#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>

#include "veyra_build_config.h"

#if VEYRA_TEST_HOOKS
#include <crt_externs.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstring>
#include <mutex>
#include <string>
#endif

namespace veyra::crypto {

namespace {

constexpr char kService[] = "Veyra";

CFStringRef MakeString(std::string_view s) {
  return CFStringCreateWithBytes(kCFAllocatorDefault, reinterpret_cast<const UInt8*>(s.data()),
                                 static_cast<CFIndex>(s.size()), kCFStringEncodingUTF8, false);
}

// A query dictionary for one item; the caller releases it.
CFMutableDictionaryRef ItemQuery(std::string_view name) {
  CFMutableDictionaryRef q = CFDictionaryCreateMutable(
      kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
  CFStringRef service = MakeString(kService);
  CFStringRef account = MakeString(name);
  CFDictionarySetValue(q, kSecClass, kSecClassGenericPassword);
  CFDictionarySetValue(q, kSecAttrService, service);
  CFDictionarySetValue(q, kSecAttrAccount, account);
  CFRelease(service);
  CFRelease(account);
  return q;
}

#if VEYRA_TEST_HOOKS
// ---- Test keystore: plain files in the test profile (test builds only) ----

// "--<name>" on this process's command line (crypto has no CEF command line to ask).
bool HasProcessSwitch(const char* name) {
  char** argv = *_NSGetArgv();
  const int argc = *_NSGetArgc();
  for (int i = 1; i < argc; ++i) {
    if (std::strncmp(argv[i], "--", 2) == 0 && std::strcmp(argv[i] + 2, name) == 0) return true;
  }
  return false;
}

bool UseTestFileKeystore() {
  static const bool on =
      HasProcessSwitch("veyra-test-file-keystore") ||
      HasProcessSwitch("use-mock-keychain");  // veyra-allow-forbidden-switch: only read, test builds
  return on;
}

std::mutex& TestRootMutex() {
  static std::mutex m;
  return m;
}

std::string& TestRoot() {
  static std::string root;
  return root;
}

// <root>/TestKeystore, or empty when no root was set.
std::string TestDir() {
  std::lock_guard<std::mutex> lock(TestRootMutex());
  if (TestRoot().empty()) return {};
  std::string dir = TestRoot();
  if (dir.back() != '/') dir += '/';
  return dir + "TestKeystore";
}

std::string TestItemPath(const std::string& dir, std::string_view name) {
  return dir + "/item-" + std::string(name) + ".bin";
}

std::mutex& TestWriteMutex() {
  static std::mutex m;
  return m;
}

bool TestPut(std::string_view name, const Bytes& secret) {
  const std::string dir = TestDir();
  if (dir.empty()) return false;
  if (mkdir(dir.c_str(), 0700) != 0 && errno != EEXIST) return false;
  const std::string path = TestItemPath(dir, name);
  const std::string tmp = path + ".tmp";
  std::lock_guard<std::mutex> lock(TestWriteMutex());
  const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  if (fd < 0) return false;
  size_t done = 0;
  bool ok = true;
  while (ok && done < secret.size()) {
    const ssize_t n = write(fd, secret.data() + done, secret.size() - done);
    if (n <= 0) {
      ok = false;
    } else {
      done += static_cast<size_t>(n);
    }
  }
  ok = ok && fsync(fd) == 0;
  close(fd);
  ok = ok && rename(tmp.c_str(), path.c_str()) == 0;
  if (!ok) unlink(tmp.c_str());
  return ok;
}

std::optional<Bytes> TestGet(std::string_view name) {
  const std::string dir = TestDir();
  if (dir.empty()) return std::nullopt;
  const int fd = open(TestItemPath(dir, name).c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) return std::nullopt;
  Bytes out;
  unsigned char buf[4096];
  bool ok = true;
  for (;;) {
    const ssize_t n = read(fd, buf, sizeof(buf));
    if (n < 0) {
      ok = false;
      break;
    }
    if (n == 0) break;
    out.insert(out.end(), buf, buf + n);
    if (out.size() > (1u << 20)) {
      ok = false;
      break;
    }
  }
  close(fd);
  if (!ok || out.empty()) return std::nullopt;
  return out;
}

bool TestDelete(std::string_view name) {
  const std::string dir = TestDir();
  if (dir.empty()) return false;
  return unlink(TestItemPath(dir, name).c_str()) == 0 || errno == ENOENT;
}
#endif  // VEYRA_TEST_HOOKS

}  // namespace

#if VEYRA_TEST_HOOKS
// Only the test keystore uses the root (the Keychain needs none).
void SetKeystoreRoot(const std::string& utf8_dir) {
  std::lock_guard<std::mutex> lock(TestRootMutex());
  TestRoot() = utf8_dir;
}
#else
void SetKeystoreRoot(const std::string&) {}
#endif

bool KeystorePut(std::string_view name, const Bytes& secret) {
  if (!IsValidKeystoreName(name)) return false;
#if VEYRA_TEST_HOOKS
  if (UseTestFileKeystore()) return TestPut(name, secret);
#endif
  CFDataRef data = CFDataCreate(kCFAllocatorDefault, secret.data(),
                                static_cast<CFIndex>(secret.size()));
  CFMutableDictionaryRef query = ItemQuery(name);
  CFMutableDictionaryRef update = CFDictionaryCreateMutable(
      kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
  CFDictionarySetValue(update, kSecValueData, data);
  OSStatus st = SecItemUpdate(query, update);
  if (st == errSecItemNotFound) {
    CFDictionarySetValue(query, kSecValueData, data);
    CFDictionarySetValue(query, kSecAttrAccessible, kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly);
    st = SecItemAdd(query, nullptr);
  }
  CFRelease(update);
  CFRelease(query);
  CFRelease(data);
  return st == errSecSuccess;
}

std::optional<Bytes> KeystoreGet(std::string_view name) {
  if (!IsValidKeystoreName(name)) return std::nullopt;
#if VEYRA_TEST_HOOKS
  if (UseTestFileKeystore()) return TestGet(name);
#endif
  CFMutableDictionaryRef query = ItemQuery(name);
  CFDictionarySetValue(query, kSecReturnData, kCFBooleanTrue);
  CFDictionarySetValue(query, kSecMatchLimit, kSecMatchLimitOne);
  CFTypeRef result = nullptr;
  const OSStatus st = SecItemCopyMatching(query, &result);
  CFRelease(query);
  if (st != errSecSuccess || !result) return std::nullopt;
  std::optional<Bytes> out;
  if (CFGetTypeID(result) == CFDataGetTypeID()) {
    CFDataRef data = static_cast<CFDataRef>(result);
    const UInt8* p = CFDataGetBytePtr(data);
    out = Bytes(p, p + CFDataGetLength(data));
  }
  CFRelease(result);
  return out;
}

bool KeystoreDelete(std::string_view name) {
  if (!IsValidKeystoreName(name)) return false;
#if VEYRA_TEST_HOOKS
  if (UseTestFileKeystore()) return TestDelete(name);
#endif
  CFMutableDictionaryRef query = ItemQuery(name);
  const OSStatus st = SecItemDelete(query);
  CFRelease(query);
  return st == errSecSuccess || st == errSecItemNotFound;
}

}  // namespace veyra::crypto
