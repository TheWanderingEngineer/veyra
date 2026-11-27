#include "app/features/vault/core/vault_crypto.h"

#include <sodium.h>

#include <algorithm>
#include <cstring>

#include "app/features/sync/core/protocol_crypto.h"
#include "app/features/vault/core/chunk_layout.h"
#include "app/features/vault/core/name_rules.h"
#include "app/features/vault/core/vault_pb.h"
#include "app/services/crypto/crypto.h"

namespace veyra::vault {

namespace {

constexpr size_t kNonce = crypto_aead_xchacha20poly1305_ietf_NPUBBYTES;  // 24
constexpr size_t kTag = crypto_aead_xchacha20poly1305_ietf_ABYTES;       // 16
constexpr size_t kEnvHeader = 1 + 4 + kNonce;                            // format, u32, nonce
constexpr size_t kMaxDecompressed = 1 << 20;                             // §4.3

static_assert(sizeof(crypto_generichash_state) <= 384, "ContentHasher state buffer too small");

Bytes Label(const char* s) { return Bytes(s, s + std::strlen(s)); }

uint32_t ReadU32(const uint8_t* p) {
  return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
         (static_cast<uint32_t>(p[2]) << 8) | p[3];
}

Bytes Nonce(const Bytes& fixed) {
  return fixed.size() == kNonce ? fixed : veyra::crypto::RandomBytes(kNonce);
}

// u8 format || u32 head || nonce || AEAD(key, plain, aad).
Bytes SealRaw(const Bytes& key, uint32_t head, const Bytes& plain, const Bytes& aad, const Bytes& nonce_in) {
  veyra::crypto::Init();
  const Bytes nonce = Nonce(nonce_in);
  Bytes out;
  out.reserve(kEnvHeader + plain.size() + kTag);
  out.push_back(kFormatV1);
  sync::AppendU32(out, head);
  sync::Append(out, nonce);
  const size_t at = out.size();
  out.resize(at + plain.size() + kTag);
  unsigned long long clen = 0;
  crypto_aead_xchacha20poly1305_ietf_encrypt(out.data() + at, &clen, plain.data(), plain.size(), aad.data(),
                                             aad.size(), nullptr, nonce.data(), key.data());
  out.resize(at + static_cast<size_t>(clen));
  return out;
}

std::optional<Bytes> OpenRaw(const Bytes& key, const Bytes& env, const Bytes& aad) {
  veyra::crypto::Init();
  if (env.size() < kEnvHeader + kTag || env[0] != kFormatV1 || key.size() != kKeySize) return std::nullopt;
  Bytes plain(env.size() - kEnvHeader - kTag);
  unsigned long long plen = 0;
  if (crypto_aead_xchacha20poly1305_ietf_decrypt(plain.data(), &plen, nullptr, env.data() + kEnvHeader,
                                                 env.size() - kEnvHeader, aad.data(), aad.size(),
                                                 env.data() + 5, key.data()) != 0) {
    return std::nullopt;
  }
  plain.resize(static_cast<size_t>(plen));
  return plain;
}

// inner = u8 compression || body, padded with the Sync bucket rule.
Bytes Inner(const Bytes& body, bool allow_zstd) {
  Bytes inner;
  if (allow_zstd && body.size() >= sync::kCompressMinBytes) {
    if (auto z = sync::ZstdCompress(body); z && z->size() < body.size()) {
      inner.push_back(sync::kCompressionZstd);
      sync::Append(inner, *z);
      return sync::Pad(inner);
    }
  }
  inner.push_back(sync::kCompressionNone);
  sync::Append(inner, body);
  return sync::Pad(inner);
}

std::optional<Bytes> FromInner(const Bytes& padded) {
  auto inner = sync::Unpad(padded);
  if (!inner || inner->empty()) return std::nullopt;
  const uint8_t compression = (*inner)[0];
  Bytes body(inner->begin() + 1, inner->end());
  if (compression == sync::kCompressionNone) return body;
  if (compression == sync::kCompressionZstd) return sync::ZstdDecompress(body, kMaxDecompressed);
  return std::nullopt;
}

const KeyGeneration* Current(const Keyring& k) {
  const KeyGeneration* g = k.Find(k.current_gen);
  return g && g->key.size() == kKeySize ? g : nullptr;
}

std::optional<Bytes> SealMeta(const Bytes& key, uint32_t gen, const Bytes& body, const Bytes& aad, bool allow_zstd,
                              const Bytes& nonce) {
  Bytes env = SealRaw(key, gen, Inner(body, allow_zstd), aad, nonce);
  if (env.size() > kMaxMetaEnvelope) return std::nullopt;
  return env;
}

std::optional<Bytes> OpenMeta(const Bytes& key, const Bytes& env, const Bytes& aad) {
  if (env.size() > kMaxMetaEnvelope) return std::nullopt;
  auto padded = OpenRaw(key, env, aad);
  if (!padded) return std::nullopt;
  return FromInner(*padded);
}

}  // namespace

// ---------------------------------------------------------------- IDs

std::string NewId() { return sync::B64u(veyra::crypto::RandomBytes(kIdBytes)); }
Bytes NewOpId() { return veyra::crypto::RandomBytes(kIdBytes); }
Bytes NewKey() { return veyra::crypto::RandomBytes(kKeySize); }

bool IsValidId(std::string_view id) {
  if (id.size() != kIdChars) return false;
  for (char c : id) {
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) {
      return false;
    }
  }
  auto raw = sync::FromB64u(id);
  // Canonical only: the 4 unused bits of the last character are zero.
  return raw && raw->size() == kIdBytes && sync::B64u(*raw) == id;
}

std::string IdToHex(std::string_view id) {
  if (!IsValidId(id)) return {};
  return sync::Hex(*sync::FromB64u(id));
}

// ---------------------------------------------------------------- keys

Bytes KeyringWrapKey(const Bytes& ark) { return veyra::crypto::Kdf(ark, kLabelKeyringKdf); }
Bytes MetaKey(const Bytes& gen_key) { return veyra::crypto::Kdf(gen_key, kLabelMetaKdf); }
Bytes StashKey(const Bytes& gen_key) { return veyra::crypto::Kdf(gen_key, kLabelStashKdf); }
Bytes PrefsKey(const Bytes& gen_key) { return veyra::crypto::Kdf(gen_key, kLabelPrefsKdf); }

// ---------------------------------------------------------------- keyring

Keyring NewKeyring(uint32_t ark_epoch, int64_t now_ms) {
  Keyring k;
  k.gens.push_back({1, NewKey(), now_ms, ark_epoch});
  k.current_gen = 1;
  k.tag_key = NewKey();
  k.created_ms = now_ms;
  return k;
}

void AddGeneration(Keyring& keyring, uint32_t ark_epoch, int64_t now_ms) {
  uint32_t top = 0;
  for (const KeyGeneration& g : keyring.gens) top = std::max(top, g.gen);
  keyring.gens.push_back({top + 1, NewKey(), now_ms, ark_epoch});
  keyring.current_gen = top + 1;
}

Bytes KeyringAad(uint32_t ark_epoch, std::string_view account_id, uint64_t version) {
  Bytes aad = Label(kLabelKeyringKdf);
  aad.push_back(kFormatV1);
  sync::AppendU32(aad, ark_epoch);
  sync::Append(aad, sync::Lp(account_id));
  sync::AppendU64(aad, version);
  return aad;
}

Bytes SealKeyring(const Keyring& keyring, const Bytes& ark, uint32_t ark_epoch, std::string_view account_id,
                  uint64_t version, const Bytes& nonce24) {
  Bytes plain = pb::EncodeKeyring(keyring);
  Bytes env = SealRaw(KeyringWrapKey(ark), ark_epoch, plain, KeyringAad(ark_epoch, account_id, version), nonce24);
  veyra::crypto::Wipe(plain);
  return env;
}

std::optional<uint32_t> KeyringEpoch(const Bytes& envelope) { return EnvelopeGen(envelope); }

std::optional<Keyring> OpenKeyring(const Bytes& envelope, const Bytes& ark, std::string_view account_id,
                                   uint64_t version) {
  auto epoch = KeyringEpoch(envelope);
  if (!epoch || ark.size() != kKeySize) return std::nullopt;
  auto plain = OpenRaw(KeyringWrapKey(ark), envelope, KeyringAad(*epoch, account_id, version));
  if (!plain) return std::nullopt;
  auto k = pb::DecodeKeyring(*plain);
  veyra::crypto::Wipe(*plain);
  if (!k || k->tag_key.size() != kKeySize || !Current(*k)) return std::nullopt;
  for (const KeyGeneration& g : k->gens) {
    if (g.gen == 0 || g.key.size() != kKeySize) return std::nullopt;
  }
  return k;
}

// ---------------------------------------------------------------- metas

std::optional<uint32_t> EnvelopeGen(const Bytes& envelope) {
  if (envelope.size() < kEnvHeader + kTag || envelope[0] != kFormatV1) return std::nullopt;
  return ReadU32(envelope.data() + 1);
}

Bytes NodeMetaAad(uint32_t gen, const NodeAad& a) {
  Bytes aad = Label(kLabelNodeAad);
  aad.push_back(kFormatV1);
  sync::AppendU32(aad, gen);
  sync::Append(aad, sync::Lp(a.account_id));
  sync::Append(aad, sync::Lp(a.node_id));
  sync::Append(aad, sync::Lp(a.parent_id));
  sync::AppendU64(aad, a.version);
  aad.push_back(a.folder ? 1 : 0);
  return aad;
}

std::optional<Bytes> SealNodeMeta(const NodeMeta& meta, const Keyring& keyring, const NodeAad& aad, bool allow_zstd,
                                  const Bytes& nonce24) {
  const KeyGeneration* g = Current(keyring);
  if (!g) return std::nullopt;
  if ((meta.kind == NodeKind::kFolder) != aad.folder || meta.kind == NodeKind::kUnknown) return std::nullopt;
  Bytes body = pb::EncodeNodeMeta(meta);
  auto env = SealMeta(MetaKey(g->key), g->gen, body, NodeMetaAad(g->gen, aad), allow_zstd, nonce24);
  veyra::crypto::Wipe(body);
  return env;
}

std::optional<NodeMeta> OpenNodeMeta(const Bytes& envelope, const Keyring& keyring, const NodeAad& aad) {
  auto gen = EnvelopeGen(envelope);
  if (!gen) return std::nullopt;
  const KeyGeneration* g = keyring.Find(*gen);
  if (!g || g->key.size() != kKeySize) return std::nullopt;
  auto body = OpenMeta(MetaKey(g->key), envelope, NodeMetaAad(*gen, aad));
  if (!body) return std::nullopt;
  auto m = pb::DecodeNodeMeta(*body);
  veyra::crypto::Wipe(*body);
  if (!m || m->kind == NodeKind::kUnknown || (m->kind == NodeKind::kFolder) != aad.folder) return std::nullopt;
  return m;
}

Bytes StashMetaAad(uint32_t gen, const StashAad& a) {
  Bytes aad = Label(kLabelStashKdf);
  aad.push_back(kFormatV1);
  sync::AppendU32(aad, gen);
  sync::Append(aad, sync::Lp(a.account_id));
  sync::Append(aad, sync::Lp(a.item_id));
  sync::AppendU64(aad, a.version);
  return aad;
}

std::optional<Bytes> SealStashMeta(const StashMeta& meta, const Keyring& keyring, const StashAad& aad,
                                   bool allow_zstd, const Bytes& nonce24) {
  const KeyGeneration* g = Current(keyring);
  if (!g || meta.kind == StashKind::kUnknown) return std::nullopt;
  Bytes body = pb::EncodeStashMeta(meta);
  auto env = SealMeta(StashKey(g->key), g->gen, body, StashMetaAad(g->gen, aad), allow_zstd, nonce24);
  veyra::crypto::Wipe(body);
  return env;
}

std::optional<StashMeta> OpenStashMeta(const Bytes& envelope, const Keyring& keyring, const StashAad& aad) {
  auto gen = EnvelopeGen(envelope);
  if (!gen) return std::nullopt;
  const KeyGeneration* g = keyring.Find(*gen);
  if (!g || g->key.size() != kKeySize) return std::nullopt;
  auto body = OpenMeta(StashKey(g->key), envelope, StashMetaAad(*gen, aad));
  if (!body) return std::nullopt;
  auto m = pb::DecodeStashMeta(*body);
  veyra::crypto::Wipe(*body);
  if (!m || m->kind == StashKind::kUnknown) return std::nullopt;
  return m;
}

Bytes PrefsAad(uint32_t gen, std::string_view account_id, uint64_t version) {
  Bytes aad = Label(kLabelPrefsKdf);
  aad.push_back(kFormatV1);
  sync::AppendU32(aad, gen);
  sync::Append(aad, sync::Lp(account_id));
  sync::AppendU64(aad, version);
  return aad;
}

std::optional<Bytes> SealPrefs(const VaultPrefs& prefs, const Keyring& keyring, std::string_view account_id,
                               uint64_t version, bool allow_zstd, const Bytes& nonce24) {
  const KeyGeneration* g = Current(keyring);
  if (!g) return std::nullopt;
  return SealMeta(PrefsKey(g->key), g->gen, pb::EncodePrefs(prefs), PrefsAad(g->gen, account_id, version),
                  allow_zstd, nonce24);
}

std::optional<VaultPrefs> OpenPrefs(const Bytes& envelope, const Keyring& keyring, std::string_view account_id,
                                    uint64_t version) {
  auto gen = EnvelopeGen(envelope);
  if (!gen) return std::nullopt;
  const KeyGeneration* g = keyring.Find(*gen);
  if (!g || g->key.size() != kKeySize) return std::nullopt;
  auto body = OpenMeta(PrefsKey(g->key), envelope, PrefsAad(*gen, account_id, version));
  if (!body) return std::nullopt;
  return pb::DecodePrefs(*body);
}

// ---------------------------------------------------------------- chunks

Bytes ChunkAadBytes(const ChunkAad& a) {
  Bytes aad = Label(kLabelChunkAad);
  aad.push_back(kFormatV1);
  sync::Append(aad, sync::Lp(a.content_id));
  sync::AppendU32(aad, a.index);
  sync::AppendU32(aad, a.chunk_count);
  sync::AppendU64(aad, a.plain_size);
  return aad;
}

namespace {

Bytes SealChunkImpl(const Bytes& fk, const ChunkAad& a, const uint8_t* plain, size_t plain_len, const Bytes& nonce_in) {
  veyra::crypto::Init();
  const bool last = a.index + 1 == a.chunk_count;
  const uint64_t padded_len = last ? LastPaddedSize(a.plain_size) : kChunkSize;
  Bytes buf(static_cast<size_t>(padded_len), 0);
  if (plain_len) std::memcpy(buf.data(), plain, std::min<size_t>(plain_len, buf.size()));
  if (last) buf[plain_len] = 0x80;  // sodium_pad: 0x80 then zeros up to P (P > r always).
  const Bytes nonce = Nonce(nonce_in);
  const Bytes aad = ChunkAadBytes(a);
  Bytes out(1 + kNonce + buf.size() + kTag);
  out[0] = kFormatV1;
  std::memcpy(out.data() + 1, nonce.data(), kNonce);
  unsigned long long clen = 0;
  crypto_aead_xchacha20poly1305_ietf_encrypt(out.data() + 1 + kNonce, &clen, buf.data(), buf.size(), aad.data(),
                                             aad.size(), nullptr, nonce.data(), fk.data());
  sodium_memzero(buf.data(), buf.size());
  out.resize(1 + kNonce + static_cast<size_t>(clen));
  return out;
}

}  // namespace

Bytes SealChunk(const Bytes& file_key, const ChunkAad& aad, const uint8_t* plain, size_t plain_len) {
  return SealChunkImpl(file_key, aad, plain, plain_len, {});
}

Bytes SealChunkWithNonceForTesting(const Bytes& file_key, const ChunkAad& aad, const uint8_t* plain,
                                   size_t plain_len, const Bytes& nonce24) {
  return SealChunkImpl(file_key, aad, plain, plain_len, nonce24);
}

std::optional<Bytes> OpenChunk(const Bytes& file_key, const ChunkAad& a, const uint8_t* cipher, size_t cipher_len) {
  veyra::crypto::Init();
  if (file_key.size() != kKeySize || a.chunk_count == 0 || a.index >= a.chunk_count ||
      a.chunk_count != ChunkCount(a.plain_size)) {
    return std::nullopt;
  }
  if (cipher_len != ChunkCipherSize(a.plain_size, a.index) || cipher[0] != kFormatV1) return std::nullopt;
  const Bytes aad = ChunkAadBytes(a);
  Bytes plain(cipher_len - 1 - kNonce - kTag);
  unsigned long long plen = 0;
  if (crypto_aead_xchacha20poly1305_ietf_decrypt(plain.data(), &plen, nullptr, cipher + 1 + kNonce,
                                                 cipher_len - 1 - kNonce, aad.data(), aad.size(), cipher + 1,
                                                 file_key.data()) != 0) {
    return std::nullopt;
  }
  plain.resize(static_cast<size_t>(plen));
  const bool last = a.index + 1 == a.chunk_count;
  if (!last) {
    if (plain.size() != kChunkSize) return std::nullopt;
    return plain;
  }
  const size_t padded = static_cast<size_t>(LastPaddedSize(a.plain_size));
  size_t unpadded = 0;
  if (plain.size() != padded || sodium_unpad(&unpadded, plain.data(), plain.size(), padded) != 0 ||
      unpadded != LastPlainSize(a.plain_size)) {
    return std::nullopt;
  }
  plain.resize(unpadded);
  return plain;
}

// ---------------------------------------------------------------- local secrets

Bytes SealLocal(const Bytes& local_key, const Bytes& plain, std::string_view label) {
  return veyra::crypto::AeadEncrypt(local_key, plain, sync::ToBytes(label));
}

std::optional<Bytes> OpenLocal(const Bytes& local_key, const Bytes& sealed, std::string_view label) {
  if (local_key.size() != kKeySize) return std::nullopt;
  return veyra::crypto::AeadDecrypt(local_key, sealed, sync::ToBytes(label));
}

// ---------------------------------------------------------------- hashes

Bytes Sha256(const uint8_t* data, size_t len) {
  veyra::crypto::Init();
  Bytes out(crypto_hash_sha256_BYTES);
  crypto_hash_sha256(out.data(), data, len);
  return out;
}

Bytes ManifestHash(uint32_t chunk_count, uint64_t cipher_size, const std::vector<Bytes>& chunk_sha256) {
  veyra::crypto::Init();
  crypto_hash_sha256_state st;
  crypto_hash_sha256_init(&st);
  const Bytes label = Label(kLabelManifest);
  crypto_hash_sha256_update(&st, label.data(), label.size());
  Bytes head;
  sync::AppendU32(head, chunk_count);
  sync::AppendU64(head, cipher_size);
  crypto_hash_sha256_update(&st, head.data(), head.size());
  for (const Bytes& h : chunk_sha256) crypto_hash_sha256_update(&st, h.data(), h.size());
  Bytes out(crypto_hash_sha256_BYTES);
  crypto_hash_sha256_final(&st, out.data());
  return out;
}

ContentHasher::ContentHasher() {
  veyra::crypto::Init();
  crypto_generichash_init(reinterpret_cast<crypto_generichash_state*>(state_), nullptr, 0, 32);
}

ContentHasher::~ContentHasher() { sodium_memzero(state_, sizeof state_); }

void ContentHasher::Update(const uint8_t* data, size_t len) {
  crypto_generichash_update(reinterpret_cast<crypto_generichash_state*>(state_), data, len);
}

Bytes ContentHasher::Finish() {
  Bytes out(32);
  crypto_generichash_final(reinterpret_cast<crypto_generichash_state*>(state_), out.data(), out.size());
  return out;
}

// ---------------------------------------------------------------- name tags

std::optional<std::string> NameTag(const Bytes& tag_key, std::string_view parent_id, std::string_view name) {
  auto folded = Fold(name);
  if (!folded || tag_key.size() != kKeySize) return std::nullopt;
  Bytes msg = Label(kLabelNameTag);
  sync::Append(msg, sync::Lp(parent_id));
  sync::Append(msg, sync::Lp(*folded));
  return sync::B64u(sync::Blake2b(msg, tag_key, 16));
}

}  // namespace veyra::vault
