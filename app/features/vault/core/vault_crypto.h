// Client-side cryptography of Veyra Vault v1 (docs/VAULT_SPEC.md §3.3, §4): keyring envelope, key
// derivation, node / stash / prefs meta envelopes, content chunks, hashes and name tags. A libsodium port of
// the Go reference (server/veyra-sync/vaultcrypto), checked byte for byte against
// server/veyra-sync/vaultcrypto/testdata/vectors.json (tests/unit/vault_crypto_test.cc).
// Built on app/features/sync/core/protocol_crypto.h (KDF, Blake2b, Pad/Unpad, zstd, NormalizeNfc, B64u).
// CONTRACT HEADER (2026-11-27): signatures may be refined by the implementer; behaviour may not.
// Thread-safe, blocking, no CEF. Covers: VLT-002, VLT-004, VLT-005, VLT-019, STH-008

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "app/features/vault/core/vault_types.h"

namespace veyra::vault {

// ---- randomness / IDs ----
std::string NewId();     // 16 random bytes, b64u (node, content, item IDs)
Bytes NewOpId();         // 16 random bytes
Bytes NewKey();          // 32 random bytes (VK_g, tag key, FK)
bool IsValidId(std::string_view id);  // 22 chars of [A-Za-z0-9_-] that decode to 16 bytes
std::string IdToHex(std::string_view id);  // lowercase hex of the raw bytes ("" if invalid)

// ---- key derivation (§4.1) ----
Bytes KeyringWrapKey(const Bytes& ark);   // KDF(ARK, "veyra-vault/v1/keyring")
Bytes MetaKey(const Bytes& gen_key);      // KDF(VK_g, "veyra-vault/v1/meta")
Bytes StashKey(const Bytes& gen_key);     // KDF(VK_g, "veyra-vault/v1/stash")
Bytes PrefsKey(const Bytes& gen_key);     // KDF(VK_g, "veyra-vault/v1/prefs")

// ---- keyring (§4.2) ----
// A fresh keyring: gen 1 (current), a new tag key.
Keyring NewKeyring(uint32_t ark_epoch, int64_t now_ms);
// Adds generation current+1 (made under |ark_epoch|) and makes it current.
void AddGeneration(Keyring& keyring, uint32_t ark_epoch, int64_t now_ms);
// envelope = u8 1 || u32 ark_epoch || nonce || AEAD(KeyringWrapKey(ark), VaultKeyring pb, AAD); |version| is
// the version the stored keyring will have (expected + 1).
Bytes SealKeyring(const Keyring& keyring, const Bytes& ark, uint32_t ark_epoch,
                  std::string_view account_id, uint64_t version, const Bytes& nonce24 = {});
std::optional<uint32_t> KeyringEpoch(const Bytes& envelope);  // from the header
std::optional<Keyring> OpenKeyring(const Bytes& envelope, const Bytes& ark,
                                   std::string_view account_id, uint64_t version);

// ---- node meta (§4.3) ----
struct NodeAad {
  std::string_view account_id;
  std::string_view node_id;
  std::string_view parent_id;  // "" = root
  uint64_t version = 0;        // after this write
  bool folder = false;
};
// Serializes, compresses (zstd when >= 512 bytes and smaller; never in vectors: |allow_zstd| false),
// pads (Sync bucket rule), seals with MetaKey(gen key of |keyring.current_gen|). Fails (nullopt) above 64 KiB.
std::optional<Bytes> SealNodeMeta(const NodeMeta& meta, const Keyring& keyring, const NodeAad& aad,
                                  bool allow_zstd = true, const Bytes& nonce24 = {});
std::optional<uint32_t> EnvelopeGen(const Bytes& envelope);  // u32 after the format byte
// Opens with the generation named in the header; nullopt for an unknown gen, a bad AEAD, bad padding,
// a protobuf error, or a kind that contradicts aad.folder (integrity error, §4.3).
std::optional<NodeMeta> OpenNodeMeta(const Bytes& envelope, const Keyring& keyring, const NodeAad& aad);

// ---- stash item meta (§4.4) ----
struct StashAad {
  std::string_view account_id;
  std::string_view item_id;
  uint64_t version = 0;
};
std::optional<Bytes> SealStashMeta(const StashMeta& meta, const Keyring& keyring, const StashAad& aad,
                                   bool allow_zstd = true, const Bytes& nonce24 = {});
std::optional<StashMeta> OpenStashMeta(const Bytes& envelope, const Keyring& keyring, const StashAad& aad);

// ---- prefs (§4.5) ----
std::optional<Bytes> SealPrefs(const VaultPrefs& prefs, const Keyring& keyring,
                               std::string_view account_id, uint64_t version, bool allow_zstd = true,
                               const Bytes& nonce24 = {});
std::optional<VaultPrefs> OpenPrefs(const Bytes& envelope, const Keyring& keyring,
                                    std::string_view account_id, uint64_t version);

// ---- content chunks (§4.6) ----
struct ChunkAad {
  std::string_view content_id;  // b64u as on the wire
  uint32_t index = 0;
  uint32_t chunk_count = 0;
  uint64_t plain_size = 0;
};
// |plain| is the chunk's plaintext: exactly kChunkSize bytes for every chunk but the last; the last chunk's
// r bytes are padded here to P (chunk_layout.h LastPaddedSize). Random nonce. Returns the ciphertext chunk
// (u8 1 || nonce || AEAD) of ChunkCipherSize(...) bytes.
Bytes SealChunk(const Bytes& file_key, const ChunkAad& aad, const uint8_t* plain, size_t plain_len);
// Opens and (last chunk) unpads; checks the plaintext length against the geometry. nullopt on any failure.
std::optional<Bytes> OpenChunk(const Bytes& file_key, const ChunkAad& aad, const uint8_t* cipher,
                               size_t cipher_len);
// Vectors only: SealChunk with a fixed nonce.
Bytes SealChunkWithNonceForTesting(const Bytes& file_key, const ChunkAad& aad, const uint8_t* plain,
                                   size_t plain_len, const Bytes& nonce24);

// AADs, exposed for the vectors test.
Bytes KeyringAad(uint32_t ark_epoch, std::string_view account_id, uint64_t version);
Bytes NodeMetaAad(uint32_t gen, const NodeAad& aad);
Bytes StashMetaAad(uint32_t gen, const StashAad& aad);
Bytes PrefsAad(uint32_t gen, std::string_view account_id, uint64_t version);
Bytes ChunkAadBytes(const ChunkAad& aad);

// ---- local secrets (client only, §11.3): FKs of unfinished uploads sealed with the keystore item vault.local ----
Bytes SealLocal(const Bytes& local_key, const Bytes& plain, std::string_view label);
std::optional<Bytes> OpenLocal(const Bytes& local_key, const Bytes& sealed, std::string_view label);

// ---- hashes (§4.7) ----
Bytes Sha256(const uint8_t* data, size_t len);
// SHA-256("veyra-vault/v1/manifest" || u32 chunk_count || u64 cipher_size || sha_0 || ... || sha_{n-1}).
Bytes ManifestHash(uint32_t chunk_count, uint64_t cipher_size, const std::vector<Bytes>& chunk_sha256);
// Streaming BLAKE2b-256 of a plaintext (content_hash).
class ContentHasher {
 public:
  ContentHasher();
  ~ContentHasher();
  void Update(const uint8_t* data, size_t len);
  Bytes Finish();  // 32 bytes; the hasher is spent afterwards
 private:
  alignas(64) unsigned char state_[384];  // crypto_generichash_state (size checked in the .cc)
};

// ---- name tags (§3.3) ----
// b64u(BLAKE2b-128(key = tag_key, "veyra-vault/v1/name-tag" || lp(parent_id) || lp(Fold(name)))).
// nullopt if |name| is not valid UTF-8.
std::optional<std::string> NameTag(const Bytes& tag_key, std::string_view parent_id, std::string_view name);

}  // namespace veyra::vault
