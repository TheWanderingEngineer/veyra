// Small crypto and OS-keystore helpers shared by sync (app/features/sync) and the password manager
// (app/features/passwords). All primitives come from libsodium (SYNC-030; cmake/FetchSodium.cmake,
// target veyra_sodium). This header is the contract between those features: extend it, but do not
// change existing declarations without updating every user.
// Covers: ARC-022 (secrets only in the OS keystore), SYNC-030, PWD-003 (keystore part)
//
// Threading: every function is thread-safe and blocking; keystore calls may take a few ms (DPAPI,
// Keychain), so call them off the UI thread when convenient.

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::crypto {

using Bytes = std::vector<uint8_t>;

// libsodium initialized (sodium_init). Every other function calls it; cheap after the first call.
bool Init();

Bytes RandomBytes(size_t n);

// XChaCha20-Poly1305 (IETF). |key| is 32 bytes. Output: nonce(24) || ciphertext || tag(16).
// Decrypt returns nullopt for a wrong key, altered data or wrong |aad|.
Bytes AeadEncrypt(const Bytes& key, const Bytes& plaintext, const Bytes& aad);
std::optional<Bytes> AeadDecrypt(const Bytes& key, const Bytes& sealed, const Bytes& aad);

// HKDF-SHA256 with an empty salt, 32-byte output (docs/SYNC_PROTOCOL.md 3.1).
Bytes Kdf(const Bytes& ikm, std::string_view info);

// Overwrites |b| with zeros (sodium_memzero) and clears it.
void Wipe(Bytes& b);
void Wipe(std::string& s);

// ---- OS keystore (Windows: DPAPI-protected files under <user data>/Keystore; macOS: Keychain,
// generic password items, service "Veyra") ----
//
// |name| is a stable item name, [A-Za-z0-9._-]{1,128}, e.g. "sync.device-sign" or
// "passwords.vault.<profile dir>". Items belong to the current OS user only.

// Where the Windows implementation keeps its files; set once at startup (the user data directory).
// macOS uses it only for the test keystore of test builds (keystore_mac.mm).
void SetKeystoreRoot(const std::string& utf8_dir);

bool KeystorePut(std::string_view name, const Bytes& secret);

// The result of reading an item. A read that fails is NOT the same as an item that does not exist:
// on macOS a Keychain item can be there but refused (the app's code signature changed after an
// update, the user clicked Deny, the keychain is locked, no UI to ask); on Windows a DPAPI file
// can exist but not decrypt (another Windows user, a restored profile) or not be readable right
// now. Callers must treat kError as "the secret is still there, try again later": never wipe,
// regenerate or sign out on it (that would destroy access to data that still exists). Only
// kNotFound means the item definitely does not exist.
enum class KeystoreStatus {
  kOk,        // |value| holds the secret
  kNotFound,  // the keystore answered: no such item (an invalid name is also kNotFound)
  kError,     // the item may exist but could not be read now (see |os_error|)
};
struct KeystoreItem {
  KeystoreStatus status = KeystoreStatus::kNotFound;
  Bytes value;       // only for kOk
  int os_error = 0;  // kError: the OS status (OSStatus on macOS, GetLastError on Windows), for logs
  bool ok() const { return status == KeystoreStatus::kOk; }
  bool not_found() const { return status == KeystoreStatus::kNotFound; }
  bool error() const { return status == KeystoreStatus::kError; }
};
KeystoreItem KeystoreRead(std::string_view name);

// The value only (nullopt for kNotFound and kError alike). Only for callers that never act on
// absence (diagnostics, tests); anything that might wipe, regenerate or sign out uses KeystoreRead.
inline std::optional<Bytes> KeystoreGet(std::string_view name) {
  KeystoreItem item = KeystoreRead(name);
  if (!item.ok()) return std::nullopt;
  return std::move(item.value);
}

// True if the item is gone afterwards (also when it never existed).
bool KeystoreDelete(std::string_view name);

// Test builds only (VEYRA_TEST_HOOKS): with the switch --veyra-keystore-locked-test, every keystore
// read, write and delete fails as kError / false while the file <keystore root>/keystore-locked.test
// exists, as a refused Keychain item does (tests/sync/sync_keystore_e2e.ps1). Release builds: never.
// (Declared here so both platform files document the same rule; there is no function to call.)

}  // namespace veyra::crypto
