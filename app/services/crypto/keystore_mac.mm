// macOS OS keystore of crypto.h: generic-password Keychain items, service "Veyra", account = item
// name, accessible after first unlock on this device only (never synced to iCloud Keychain).
// Uses only the Security framework's C API (no Objective-C objects).
// Covers: ARC-022, PWD-003 (keystore part)

#include "app/services/crypto/crypto.h"
#include "app/services/crypto/keystore_name.h"

#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>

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

}  // namespace

void SetKeystoreRoot(const std::string&) {}

bool KeystorePut(std::string_view name, const Bytes& secret) {
  if (!IsValidKeystoreName(name)) return false;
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
  CFMutableDictionaryRef query = ItemQuery(name);
  const OSStatus st = SecItemDelete(query);
  CFRelease(query);
  return st == errSecSuccess || st == errSecItemNotFound;
}

}  // namespace veyra::crypto
