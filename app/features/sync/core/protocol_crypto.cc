#include "app/features/sync/core/protocol_crypto.h"

#include <sodium.h>
#include <zstd.h>

#include <cstdio>

#include "app/services/crypto/crypto.h"

namespace veyra::sync {

namespace {

constexpr char kCrockford[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

Bytes KeyedHash256(const Bytes& key, const Bytes& msg) { return Blake2b(msg, key, 32); }

}  // namespace

// ---- encodings ----

Bytes ToBytes(std::string_view s) { return Bytes(s.begin(), s.end()); }

void AppendU32(Bytes& out, uint32_t v) {
  for (int s = 24; s >= 0; s -= 8) out.push_back(static_cast<uint8_t>(v >> s));
}

void AppendU64(Bytes& out, uint64_t v) {
  for (int s = 56; s >= 0; s -= 8) out.push_back(static_cast<uint8_t>(v >> s));
}

void Append(Bytes& out, const Bytes& more) { out.insert(out.end(), more.begin(), more.end()); }

Bytes Lp(const Bytes& x) {
  Bytes out;
  out.reserve(4 + x.size());
  AppendU32(out, static_cast<uint32_t>(x.size()));
  Append(out, x);
  return out;
}

Bytes Lp(std::string_view x) { return Lp(ToBytes(x)); }

namespace {

std::string Base64(const Bytes& b, int variant) {
  veyra::crypto::Init();
  std::string out(sodium_base64_ENCODED_LEN(b.size(), variant), '\0');
  sodium_bin2base64(out.data(), out.size(), b.data(), b.size(), variant);
  out.resize(std::char_traits<char>::length(out.c_str()));
  return out;
}

std::optional<Bytes> FromBase64(std::string_view s, int variant) {
  veyra::crypto::Init();
  Bytes out(s.size() * 3 / 4 + 3);
  size_t len = 0;
  const char* end = nullptr;
  if (sodium_base642bin(out.data(), out.size(), s.data(), s.size(), nullptr, &len, &end, variant) !=
          0 ||
      end != s.data() + s.size()) {
    return std::nullopt;
  }
  out.resize(len);
  return out;
}

}  // namespace

std::string B64u(const Bytes& b) { return Base64(b, sodium_base64_VARIANT_URLSAFE_NO_PADDING); }
std::optional<Bytes> FromB64u(std::string_view s) {
  return FromBase64(s, sodium_base64_VARIANT_URLSAFE_NO_PADDING);
}
std::string B64(const Bytes& b) { return Base64(b, sodium_base64_VARIANT_ORIGINAL); }
std::optional<Bytes> FromB64(std::string_view s) {
  return FromBase64(s, sodium_base64_VARIANT_ORIGINAL);
}

std::string Hex(const Bytes& b) {
  static const char* kDigits = "0123456789abcdef";
  std::string s;
  s.reserve(b.size() * 2);
  for (uint8_t c : b) {
    s += kDigits[c >> 4];
    s += kDigits[c & 15];
  }
  return s;
}

// ---- hashing / keys ----

Bytes Blake2b(const Bytes& msg, const Bytes& key, size_t out_len) {
  veyra::crypto::Init();
  Bytes out(out_len);
  crypto_generichash(out.data(), out.size(), msg.data(), msg.size(),
                     key.empty() ? nullptr : key.data(), key.size());
  return out;
}

CollectionKeys DeriveCollectionKeys(const Bytes& root, std::string_view collection,
                                    uint32_t epoch) {
  std::string base = "veyra-sync/v1/collection/";
  base += collection;
  base += "/epoch/" + std::to_string(epoch) + "/";
  return {veyra::crypto::Kdf(root, base + "enc"), veyra::crypto::Kdf(root, base + "id")};
}

std::string RecordId(const Bytes& id_key, std::string_view natural_id) {
  return B64u(Blake2b(ToBytes(natural_id), id_key, 16));
}

Bytes KeyCheck(const Bytes& ark) {
  Bytes h = KeyedHash256(veyra::crypto::Kdf(ark, "veyra-sync/v1/key-check"),
                         ToBytes("veyra-sync/v1/key-check"));
  h.resize(16);
  return h;
}

Bytes DeviceCert(const Bytes& ark, const Bytes& sign_pub, const Bytes& box_pub) {
  Bytes msg = ToBytes("veyra-sync/v1/device-cert");
  Append(msg, Lp(sign_pub));
  Append(msg, Lp(box_pub));
  return KeyedHash256(veyra::crypto::Kdf(ark, "veyra-sync/v1/device-cert"), msg);
}

bool VerifyDeviceCert(const Bytes& ark, const Bytes& sign_pub, const Bytes& box_pub,
                      const Bytes& cert) {
  if (cert.size() != 32) return false;
  const Bytes want = DeviceCert(ark, sign_pub, box_pub);
  return sodium_memcmp(want.data(), cert.data(), 32) == 0;
}

Bytes VaultWrapKey(const Bytes& ark) { return veyra::crypto::Kdf(ark, "veyra-sync/v1/vault-wrap"); }

// ---- envelope ----

size_t BucketSize(size_t n) {
  const size_t need = n + 1;
  if (need <= 65536) {
    size_t b = 64;
    while (b < need) b <<= 1;
    return b;
  }
  return (need + 65535) / 65536 * 65536;
}

Bytes Pad(const Bytes& inner) {
  Bytes out(BucketSize(inner.size()), 0);
  std::copy(inner.begin(), inner.end(), out.begin());
  out[inner.size()] = 0x80;
  return out;
}

std::optional<Bytes> Unpad(const Bytes& p) {
  for (size_t i = p.size(); i-- > 0;) {
    if (p[i] == 0x00) continue;
    if (p[i] == 0x80) return Bytes(p.begin(), p.begin() + static_cast<std::ptrdiff_t>(i));
    return std::nullopt;
  }
  return std::nullopt;
}

Bytes RecordAad(uint32_t epoch, std::string_view collection, std::string_view record_id,
                uint64_t version) {
  Bytes aad = ToBytes("veyra-sync/v1/record");
  aad.push_back(kFormatV1);
  AppendU32(aad, epoch);
  Append(aad, Lp(collection));
  Append(aad, Lp(record_id));
  AppendU64(aad, version);
  return aad;
}

namespace {

Bytes SealInner(const Bytes& enc_key, uint32_t epoch, std::string_view collection,
                std::string_view record_id, uint64_t version, uint8_t compression, const Bytes& body,
                const Bytes& nonce_in) {
  veyra::crypto::Init();
  Bytes inner;
  inner.reserve(body.size() + 1);
  inner.push_back(compression);
  Append(inner, body);
  const Bytes padded = Pad(inner);
  const Bytes nonce = nonce_in.size() == 24 ? nonce_in : veyra::crypto::RandomBytes(24);
  const Bytes aad = RecordAad(epoch, collection, record_id, version);
  Bytes out;
  out.reserve(kEnvelopeOverhead + padded.size());
  out.push_back(kFormatV1);
  AppendU32(out, epoch);
  Append(out, nonce);
  const size_t head = out.size();
  out.resize(head + padded.size() + crypto_aead_xchacha20poly1305_ietf_ABYTES);
  unsigned long long clen = 0;
  crypto_aead_xchacha20poly1305_ietf_encrypt(out.data() + head, &clen, padded.data(), padded.size(),
                                             aad.data(), aad.size(), nullptr, nonce.data(),
                                             enc_key.data());
  out.resize(head + static_cast<size_t>(clen));
  return out;
}

}  // namespace

Bytes SealRecord(const Bytes& enc_key, uint32_t epoch, std::string_view collection,
                 std::string_view record_id, uint64_t version, const Bytes& body,
                 const Bytes& nonce_in) {
  return SealInner(enc_key, epoch, collection, record_id, version, kCompressionNone, body, nonce_in);
}

std::optional<Bytes> ZstdCompress(const Bytes& data) {
  Bytes out(ZSTD_compressBound(data.size()));
  const size_t n = ZSTD_compress(out.data(), out.size(), data.data(), data.size(), kZstdLevel);
  if (ZSTD_isError(n)) return std::nullopt;
  out.resize(n);
  return out;
}

Bytes SealRecordCompressed(const Bytes& enc_key, uint32_t epoch, std::string_view collection,
                           std::string_view record_id, uint64_t version, const Bytes& body,
                           bool* compressed) {
  if (compressed) *compressed = false;
  if (body.size() >= kCompressMinBytes) {
    if (auto z = ZstdCompress(body); z && z->size() < body.size()) {
      if (compressed) *compressed = true;
      return SealInner(enc_key, epoch, collection, record_id, version, kCompressionZstd, *z, {});
    }
  }
  return SealInner(enc_key, epoch, collection, record_id, version, kCompressionNone, body, {});
}

std::optional<uint32_t> EnvelopeEpoch(const Bytes& payload) {
  if (payload.size() < kEnvelopeOverhead || payload[0] != kFormatV1) return std::nullopt;
  return (static_cast<uint32_t>(payload[1]) << 24) | (static_cast<uint32_t>(payload[2]) << 16) |
         (static_cast<uint32_t>(payload[3]) << 8) | payload[4];
}

std::optional<Bytes> ZstdDecompress(const Bytes& frame, size_t max_out) {
  ZSTD_DStream* ds = ZSTD_createDStream();
  if (!ds) return std::nullopt;
  ZSTD_initDStream(ds);
  // Bound the decoder's window too (zstd frames can ask for up to 2 GiB).
  ZSTD_DCtx_setParameter(ds, ZSTD_d_windowLogMax, 25);
  Bytes out;
  ZSTD_inBuffer in{frame.data(), frame.size(), 0};
  Bytes chunk(ZSTD_DStreamOutSize());
  size_t ret = 1;
  while (true) {
    ZSTD_outBuffer ob{chunk.data(), chunk.size(), 0};
    ret = ZSTD_decompressStream(ds, &ob, &in);
    if (ZSTD_isError(ret)) break;
    out.insert(out.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(ob.pos));
    if (out.size() > max_out) {
      ret = 1;
      break;
    }
    if (ret == 0 && in.pos == in.size) break;     // Frame complete, all input used.
    if (in.pos == in.size && ob.pos < ob.size) {  // Truncated frame.
      ret = 1;
      break;
    }
  }
  ZSTD_freeDStream(ds);
  if (ret != 0) return std::nullopt;
  return out;
}

std::optional<Bytes> OpenRecord(const Bytes& enc_key, std::string_view collection,
                                std::string_view record_id, uint64_t version,
                                const Bytes& payload) {
  veyra::crypto::Init();
  const auto epoch = EnvelopeEpoch(payload);
  if (!epoch || enc_key.size() != kKeySize) return std::nullopt;
  const Bytes aad = RecordAad(*epoch, collection, record_id, version);
  Bytes padded(payload.size() - kEnvelopeOverhead);
  unsigned long long plen = 0;
  if (crypto_aead_xchacha20poly1305_ietf_decrypt(
          padded.data(), &plen, nullptr, payload.data() + kHeaderSize, payload.size() - kHeaderSize,
          aad.data(), aad.size(), payload.data() + 5, enc_key.data()) != 0) {
    return std::nullopt;
  }
  padded.resize(static_cast<size_t>(plen));
  auto inner = Unpad(padded);
  if (!inner || inner->empty()) return std::nullopt;
  const uint8_t compression = (*inner)[0];
  Bytes body(inner->begin() + 1, inner->end());
  if (compression == kCompressionNone) return body;
  if (compression == kCompressionZstd) return ZstdDecompress(body, 32u << 20);
  return std::nullopt;
}

// ---- wrapping ----

Bytes WrapKey(const Bytes& wrap_key, const Bytes& key, std::string_view label, uint32_t epoch,
              const Bytes& nonce_in) {
  veyra::crypto::Init();
  Bytes aad = ToBytes(label);
  AppendU32(aad, epoch);
  const Bytes nonce = nonce_in.size() == 24 ? nonce_in : veyra::crypto::RandomBytes(24);
  Bytes out = nonce;
  out.resize(24 + key.size() + crypto_aead_xchacha20poly1305_ietf_ABYTES);
  unsigned long long clen = 0;
  crypto_aead_xchacha20poly1305_ietf_encrypt(out.data() + 24, &clen, key.data(), key.size(),
                                             aad.data(), aad.size(), nullptr, nonce.data(),
                                             wrap_key.data());
  out.resize(24 + static_cast<size_t>(clen));
  return out;
}

std::optional<Bytes> UnwrapKey(const Bytes& wrap_key, const Bytes& wrapped, std::string_view label,
                               uint32_t epoch) {
  Bytes aad = ToBytes(label);
  AppendU32(aad, epoch);
  return veyra::crypto::AeadDecrypt(wrap_key, wrapped, aad);
}

// ---- recovery key / passwords ----

std::string EncodeRecoveryKey(const Bytes& raw) {
  std::string s;
  uint64_t acc = 0;
  int bits = 0;
  int n = 0;
  for (uint8_t b : raw) {
    acc = (acc << 8) | b;
    bits += 8;
    while (bits >= 5) {
      bits -= 5;
      if (n > 0 && n % 4 == 0) s += '-';
      s += kCrockford[(acc >> bits) & 31];
      ++n;
    }
  }
  return s;
}

std::optional<std::string> NormalizeRecoveryKey(std::string_view in) {
  std::string out;
  for (char c : in) {
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    if (c == ' ' || c == '-' || c == '\t') continue;
    if (c == 'O') c = '0';
    if (c == 'I' || c == 'L') c = '1';
    if (std::string_view(kCrockford).find(c) == std::string_view::npos) return std::nullopt;
    out += c;
  }
  if (out.size() != 32) return std::nullopt;
  return out;
}

bool ValidArgonParams(const Bytes& salt, uint64_t opslimit, uint64_t memlimit) {
  return salt.size() == kSaltSize && opslimit >= 1 && memlimit >= 8192 &&
         memlimit <= (uint64_t{4} << 30) && opslimit <= 64;
}

namespace {

std::optional<PassKeys> DerivePass(std::string_view secret, const Bytes& salt, uint64_t opslimit,
                                   uint64_t memlimit, std::string_view wrap_info,
                                   std::string_view auth_info) {
  veyra::crypto::Init();
  if (!ValidArgonParams(salt, opslimit, memlimit)) return std::nullopt;
  PassKeys k;
  k.master.resize(32);
  if (crypto_pwhash(k.master.data(), k.master.size(), secret.data(), secret.size(), salt.data(),
                    opslimit, static_cast<size_t>(memlimit), crypto_pwhash_ALG_ARGON2ID13) != 0) {
    return std::nullopt;  // Out of memory.
  }
  k.wrap_key = veyra::crypto::Kdf(k.master, wrap_info);
  Bytes seed = veyra::crypto::Kdf(k.master, auth_info);
  k.auth = SignKeyPairFromSeed(seed);
  veyra::crypto::Wipe(seed);
  return k;
}

}  // namespace

std::optional<PassKeys> DeriveRecovery(std::string_view recovery_key, const Bytes& salt,
                                       uint64_t opslimit, uint64_t memlimit) {
  auto norm = NormalizeRecoveryKey(recovery_key);
  if (!norm) return std::nullopt;
  auto k = DerivePass(*norm, salt, opslimit, memlimit, "veyra-sync/v1/recovery/wrap",
                      "veyra-sync/v1/recovery/auth");
  veyra::crypto::Wipe(*norm);
  return k;
}

std::optional<PassKeys> DeriveLogin(std::string_view password_nfc, const Bytes& salt,
                                    uint64_t opslimit, uint64_t memlimit) {
  return DerivePass(password_nfc, salt, opslimit, memlimit, "veyra-sync/v1/login/wrap",
                    "veyra-sync/v1/login/auth");
}

// ---- signatures ----

SignKeyPair GenerateSignKeyPair() {
  veyra::crypto::Init();
  SignKeyPair k{Bytes(32), Bytes(64)};
  crypto_sign_keypair(k.pub.data(), k.sk.data());
  return k;
}

SignKeyPair SignKeyPairFromSeed(const Bytes& seed) {
  veyra::crypto::Init();
  SignKeyPair k{Bytes(32), Bytes(64)};
  if (seed.size() == 32) crypto_sign_seed_keypair(k.pub.data(), k.sk.data(), seed.data());
  return k;
}

Bytes Sign(const Bytes& sk, const Bytes& msg) {
  veyra::crypto::Init();
  Bytes sig(64);
  if (sk.size() == 64) crypto_sign_detached(sig.data(), nullptr, msg.data(), msg.size(), sk.data());
  return sig;
}

bool Verify(const Bytes& pub, const Bytes& msg, const Bytes& sig) {
  veyra::crypto::Init();
  return pub.size() == 32 && sig.size() == 64 &&
         crypto_sign_verify_detached(sig.data(), msg.data(), msg.size(), pub.data()) == 0;
}

Bytes AuthMessage(std::string_view server_id, std::string_view device_id, const Bytes& challenge) {
  Bytes m = ToBytes("veyra-sync/v1/auth");
  Append(m, Lp(server_id));
  Append(m, Lp(device_id));
  Append(m, Lp(challenge));
  return m;
}

namespace {
Bytes EnrollMessage(std::string_view label, std::string_view server_id, std::string_view who,
                    const Bytes& challenge, const Bytes& sign_pub, const Bytes& box_pub) {
  Bytes m = ToBytes(label);
  Append(m, Lp(server_id));
  Append(m, Lp(who));
  Append(m, Lp(challenge));
  Append(m, Lp(sign_pub));
  Append(m, Lp(box_pub));
  return m;
}
}  // namespace

Bytes RecoveryEnrollMessage(std::string_view server_id, std::string_view account_id,
                            const Bytes& challenge, const Bytes& sign_pub, const Bytes& box_pub) {
  return EnrollMessage("veyra-sync/v1/recovery-enroll", server_id, account_id, challenge, sign_pub,
                       box_pub);
}

Bytes RecoveryEnrollUsernameMessage(std::string_view server_id, std::string_view username,
                                    const Bytes& challenge, const Bytes& sign_pub,
                                    const Bytes& box_pub) {
  return EnrollMessage("veyra-sync/v1/recovery-enroll-username", server_id, username, challenge,
                       sign_pub, box_pub);
}

Bytes LoginEnrollMessage(std::string_view server_id, std::string_view username,
                         const Bytes& challenge, const Bytes& sign_pub, const Bytes& box_pub) {
  return EnrollMessage("veyra-sync/v1/login-enroll", server_id, username, challenge, sign_pub,
                       box_pub);
}

Bytes LoginChangeMessage(std::string_view server_id, std::string_view account_id,
                         const Bytes& new_auth_pub, bool reset) {
  Bytes m = ToBytes(reset ? "veyra-sync/v1/login-reset" : "veyra-sync/v1/login-change");
  Append(m, Lp(server_id));
  Append(m, Lp(account_id));
  Append(m, Lp(new_auth_pub));
  return m;
}

Bytes AccountDeleteMessage(std::string_view server_id, std::string_view account_id) {
  Bytes m = ToBytes("veyra-sync/v1/account-delete");
  Append(m, Lp(server_id));
  Append(m, Lp(account_id));
  return m;
}

// ---- pairing ----

BoxKeyPair GenerateBoxKeyPair() {
  veyra::crypto::Init();
  BoxKeyPair k{Bytes(32), Bytes(32)};
  crypto_box_keypair(k.pub.data(), k.sk.data());
  return k;
}

Bytes BoxPublicFromSecret(const Bytes& sk) {
  veyra::crypto::Init();
  Bytes pub(32);
  if (sk.size() != 32 || crypto_scalarmult_base(pub.data(), sk.data()) != 0) return {};
  return pub;
}

Bytes PairingCommit(const Bytes& box_pub, const Bytes& sign_pub, const Bytes& joiner_nonce) {
  Bytes m = ToBytes("veyra-sync/v1/pairing/commit");
  Append(m, Lp(box_pub));
  Append(m, Lp(sign_pub));
  Append(m, Lp(joiner_nonce));
  return Blake2b(m, {}, 32);
}

std::string PairingSas(std::string_view server_id, std::string_view pairing_id,
                       const Bytes& initiator_pub, const Bytes& box_pub, const Bytes& sign_pub,
                       const Bytes& initiator_nonce, const Bytes& joiner_nonce) {
  Bytes m = ToBytes("veyra-sync/v1/pairing/sas");
  Append(m, Lp(server_id));
  Append(m, Lp(pairing_id));
  Append(m, Lp(initiator_pub));
  Append(m, Lp(box_pub));
  Append(m, Lp(sign_pub));
  Append(m, Lp(initiator_nonce));
  Append(m, Lp(joiner_nonce));
  const Bytes h = Blake2b(m, {}, 32);
  uint64_t v = 0;
  for (int i = 0; i < 8; ++i) v = (v << 8) | h[static_cast<size_t>(i)];
  char buf[16];
  std::snprintf(buf, sizeof buf, "%06u", static_cast<unsigned>(v % 1000000));
  return buf;
}

Bytes SealPairingPayload(const Bytes& payload, const Bytes& recipient_pub, const Bytes& sender_sk,
                         const Bytes& nonce_in) {
  veyra::crypto::Init();
  const Bytes nonce = nonce_in.size() == 24 ? nonce_in : veyra::crypto::RandomBytes(24);
  Bytes out = nonce;
  out.resize(24 + payload.size() + crypto_box_MACBYTES);
  if (recipient_pub.size() != 32 || sender_sk.size() != 32 ||
      crypto_box_easy(out.data() + 24, payload.data(), payload.size(), nonce.data(),
                      recipient_pub.data(), sender_sk.data()) != 0) {
    return {};
  }
  return out;
}

std::optional<Bytes> OpenPairingPayload(const Bytes& sealed, const Bytes& sender_pub,
                                        const Bytes& recipient_sk) {
  veyra::crypto::Init();
  if (sealed.size() < 24 + crypto_box_MACBYTES || sender_pub.size() != 32 ||
      recipient_sk.size() != 32) {
    return std::nullopt;
  }
  Bytes out(sealed.size() - 24 - crypto_box_MACBYTES);
  if (crypto_box_open_easy(out.data(), sealed.data() + 24, sealed.size() - 24, sealed.data(),
                           sender_pub.data(), recipient_sk.data()) != 0) {
    return std::nullopt;
  }
  return out;
}

Bytes SealToDevice(const Bytes& key, const Bytes& box_pub) {
  veyra::crypto::Init();
  Bytes out(key.size() + crypto_box_SEALBYTES);
  if (box_pub.size() != 32 || crypto_box_seal(out.data(), key.data(), key.size(), box_pub.data()) != 0) {
    return {};
  }
  return out;
}

std::optional<Bytes> OpenSealed(const Bytes& sealed, const Bytes& box_pub, const Bytes& box_sk) {
  veyra::crypto::Init();
  if (sealed.size() < crypto_box_SEALBYTES || box_pub.size() != 32 || box_sk.size() != 32) {
    return std::nullopt;
  }
  Bytes out(sealed.size() - crypto_box_SEALBYTES);
  if (crypto_box_seal_open(out.data(), sealed.data(), sealed.size(), box_pub.data(),
                           box_sk.data()) != 0) {
    return std::nullopt;
  }
  return out;
}

}  // namespace veyra::sync
