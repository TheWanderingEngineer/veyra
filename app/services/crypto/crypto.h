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
std::optional<Bytes> KeystoreGet(std::string_view name);
// True if the item is gone afterwards (also when it never existed).
bool KeystoreDelete(std::string_view name);

}  // namespace veyra::crypto
