// Client-side cryptography of the Veyra Sync protocol v1 (docs/SYNC_PROTOCOL.md 3, 7, 8 and the round-11
// additions in docs/SYNC_ACCOUNTS_SPEC.md B.2-B.5), a C++/libsodium port of the Go reference
// (server/veyra-sync/synccrypto). Checked byte for byte against
// server/veyra-sync/synccrypto/testdata/vectors.json (tests/unit/sync_protocol_crypto_test.cc).
// Covers: SYNC-013, SYNC-020..SYNC-030
//
// Thread-safe, blocking. Argon2id (DeriveRecovery/DeriveLogin) takes ~1 s and 256 MiB: never on the
// UI thread.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::sync {

using Bytes = std::vector<uint8_t>;

inline constexpr uint8_t kFormatV1 = 1;
inline constexpr size_t kKeySize = 32;
inline constexpr size_t kHeaderSize = 1 + 4 + 24;   // format, epoch, nonce
inline constexpr size_t kEnvelopeOverhead = kHeaderSize + 16;
inline constexpr uint8_t kCompressionNone = 0;
inline constexpr uint8_t kCompressionZstd = 1;
inline constexpr uint32_t kKdfArgon2id13 = 1;
inline constexpr uint64_t kArgonOpsLimit = 3;
inline constexpr uint64_t kArgonMemLimit = 268435456;  // 256 MiB
inline constexpr size_t kSaltSize = 16;

inline constexpr char kRecoveryWrapLabel[] = "veyra-sync/v1/recovery-wrap";
inline constexpr char kVaultWrapLabel[] = "veyra-sync/v1/vault-wrap";
inline constexpr char kLoginWrapLabel[] = "veyra-sync/v1/login-wrap";

// ---- encodings ----
Bytes ToBytes(std::string_view s);
Bytes Lp(const Bytes& x);  // u32be(len) || x
Bytes Lp(std::string_view x);
void Append(Bytes& out, const Bytes& more);
void AppendU32(Bytes& out, uint32_t v);
void AppendU64(Bytes& out, uint64_t v);
std::string B64u(const Bytes& b);  // base64url without padding
std::optional<Bytes> FromB64u(std::string_view s);
std::string B64(const Bytes& b);  // standard base64 with padding
std::optional<Bytes> FromB64(std::string_view s);
std::string Hex(const Bytes& b);

// ---- hashing / keys ----
Bytes Blake2b(const Bytes& msg, const Bytes& key, size_t out_len);  // key may be empty
struct CollectionKeys {
  Bytes enc;
  Bytes id;
};
// |root| is the ARK, or the vault key for "passwords_*" collections.
CollectionKeys DeriveCollectionKeys(const Bytes& root, std::string_view collection, uint32_t epoch);
std::string RecordId(const Bytes& id_key, std::string_view natural_id);
Bytes KeyCheck(const Bytes& ark);
Bytes DeviceCert(const Bytes& ark, const Bytes& sign_pub, const Bytes& box_pub);
bool VerifyDeviceCert(const Bytes& ark, const Bytes& sign_pub, const Bytes& box_pub, const Bytes& cert);
Bytes VaultWrapKey(const Bytes& ark);

// ---- record envelope (3.2) ----
size_t BucketSize(size_t inner_len);
Bytes Pad(const Bytes& inner);
std::optional<Bytes> Unpad(const Bytes& padded);
Bytes RecordAad(uint32_t epoch, std::string_view collection, std::string_view record_id,
                uint64_t version);
// Encrypts a serialized PlainRecord with compression 0. |nonce| empty = random (test vectors only pass
// one; they use compression 0 because zstd output may differ between implementations).
Bytes SealRecord(const Bytes& enc_key, uint32_t epoch, std::string_view collection,
                 std::string_view record_id, uint64_t version, const Bytes& body,
                 const Bytes& nonce = {});
// What the engine uploads (3.2): a body of kCompressMinBytes or more is zstd-compressed (compression 1)
// when that makes it smaller, else sent as is. |compressed| (optional) tells which.
inline constexpr size_t kCompressMinBytes = 512;
inline constexpr int kZstdLevel = 3;
Bytes SealRecordCompressed(const Bytes& enc_key, uint32_t epoch, std::string_view collection,
                           std::string_view record_id, uint64_t version, const Bytes& body,
                           bool* compressed = nullptr);
// bytes -> one zstd frame (level kZstdLevel); exposed for tests.
std::optional<Bytes> ZstdCompress(const Bytes& data);
std::optional<uint32_t> EnvelopeEpoch(const Bytes& payload);
// Decrypts and decompresses (zstd, at most 32 MiB of output). nullopt on any integrity failure.
std::optional<Bytes> OpenRecord(const Bytes& enc_key, std::string_view collection,
                                std::string_view record_id, uint64_t version, const Bytes& payload);
// zstd frame -> bytes (bounded); exposed for tests.
std::optional<Bytes> ZstdDecompress(const Bytes& frame, size_t max_out);

// ---- key wrapping ----
Bytes WrapKey(const Bytes& wrap_key, const Bytes& key, std::string_view label, uint32_t epoch,
              const Bytes& nonce = {});
std::optional<Bytes> UnwrapKey(const Bytes& wrap_key, const Bytes& wrapped, std::string_view label,
                               uint32_t epoch);

// ---- recovery key and passwords (3.1, B.2) ----
std::string EncodeRecoveryKey(const Bytes& raw20);  // "XXXX-XXXX-…" (8 groups of 4)
std::optional<std::string> NormalizeRecoveryKey(std::string_view s);

struct SignKeyPair {
  Bytes pub;  // 32
  Bytes sk;   // 64 (libsodium secret key: seed || pub)
};
struct BoxKeyPair {
  Bytes pub;  // 32
  Bytes sk;   // 32
};

// Keys derived from a secret with Argon2id (recovery key or account password).
struct PassKeys {
  Bytes master;
  Bytes wrap_key;
  SignKeyPair auth;
};
bool ValidArgonParams(const Bytes& salt, uint64_t opslimit, uint64_t memlimit);
std::optional<PassKeys> DeriveRecovery(std::string_view recovery_key, const Bytes& salt,
                                       uint64_t opslimit, uint64_t memlimit);
// |password_nfc| must already be Unicode NFC (NormalizeNfc).
std::optional<PassKeys> DeriveLogin(std::string_view password_nfc, const Bytes& salt,
                                    uint64_t opslimit, uint64_t memlimit);

// ---- signatures (7.3, 8, B.4, B.5) ----
SignKeyPair GenerateSignKeyPair();
SignKeyPair SignKeyPairFromSeed(const Bytes& seed32);
Bytes Sign(const Bytes& sk64, const Bytes& msg);
bool Verify(const Bytes& pub, const Bytes& msg, const Bytes& sig);
Bytes AuthMessage(std::string_view server_id, std::string_view device_id, const Bytes& challenge);
Bytes RecoveryEnrollMessage(std::string_view server_id, std::string_view account_id,
                            const Bytes& challenge, const Bytes& sign_pub, const Bytes& box_pub);
Bytes RecoveryEnrollUsernameMessage(std::string_view server_id, std::string_view username,
                                    const Bytes& challenge, const Bytes& sign_pub,
                                    const Bytes& box_pub);
Bytes LoginEnrollMessage(std::string_view server_id, std::string_view username,
                         const Bytes& challenge, const Bytes& sign_pub, const Bytes& box_pub);
// "veyra-sync/v1/login-change" (old login key) or "veyra-sync/v1/login-reset" (recovery key).
Bytes LoginChangeMessage(std::string_view server_id, std::string_view account_id,
                         const Bytes& new_auth_pub, bool reset);
Bytes AccountDeleteMessage(std::string_view server_id, std::string_view account_id);

// ---- pairing and key delivery (7.2, 3.6) ----
BoxKeyPair GenerateBoxKeyPair();
Bytes BoxPublicFromSecret(const Bytes& sk);
Bytes PairingCommit(const Bytes& box_pub, const Bytes& sign_pub, const Bytes& joiner_nonce);
std::string PairingSas(std::string_view server_id, std::string_view pairing_id,
                       const Bytes& initiator_pub, const Bytes& box_pub, const Bytes& sign_pub,
                       const Bytes& initiator_nonce, const Bytes& joiner_nonce);
Bytes SealPairingPayload(const Bytes& payload, const Bytes& recipient_pub, const Bytes& sender_sk,
                         const Bytes& nonce = {});
std::optional<Bytes> OpenPairingPayload(const Bytes& sealed, const Bytes& sender_pub,
                                        const Bytes& recipient_sk);
Bytes SealToDevice(const Bytes& key, const Bytes& box_pub);
std::optional<Bytes> OpenSealed(const Bytes& sealed, const Bytes& box_pub, const Bytes& box_sk);

// Unicode NFC of UTF-8 text (B.1). nullopt for invalid UTF-8. Platform API (Windows NormalizeString,
// macOS CFStringNormalize); ASCII passes through unchanged.
std::optional<std::string> NormalizeNfc(std::string_view utf8);

}  // namespace veyra::sync
