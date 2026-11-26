// libsodium-backed primitives of crypto.h. The OS keystore lives in keystore_win.cc / keystore_mac.mm.

#include "app/services/crypto/crypto.h"

#include <sodium.h>

#include <cstdlib>

namespace veyra::crypto {

bool Init() {
  // sodium_init() is thread-safe and returns 1 when it already ran.
  static const bool ok = sodium_init() >= 0;
  return ok;
}

namespace {

// Without a working libsodium (sodium_init failed: no system RNG) nothing here can be done safely.
void RequireInit() {
  if (!Init()) std::abort();
}

}  // namespace

Bytes RandomBytes(size_t n) {
  RequireInit();
  Bytes out(n);
  if (n > 0) randombytes_buf(out.data(), n);
  return out;
}

Bytes AeadEncrypt(const Bytes& key, const Bytes& plaintext, const Bytes& aad) {
  RequireInit();
  if (key.size() != crypto_aead_xchacha20poly1305_ietf_KEYBYTES) return {};
  constexpr size_t kNonce = crypto_aead_xchacha20poly1305_ietf_NPUBBYTES;
  Bytes out(kNonce + plaintext.size() + crypto_aead_xchacha20poly1305_ietf_ABYTES);
  randombytes_buf(out.data(), kNonce);
  unsigned long long clen = 0;
  crypto_aead_xchacha20poly1305_ietf_encrypt(out.data() + kNonce, &clen, plaintext.data(),
                                             plaintext.size(), aad.data(), aad.size(), nullptr,
                                             out.data(), key.data());
  out.resize(kNonce + static_cast<size_t>(clen));
  return out;
}

std::optional<Bytes> AeadDecrypt(const Bytes& key, const Bytes& sealed, const Bytes& aad) {
  RequireInit();
  constexpr size_t kNonce = crypto_aead_xchacha20poly1305_ietf_NPUBBYTES;
  constexpr size_t kTag = crypto_aead_xchacha20poly1305_ietf_ABYTES;
  if (key.size() != crypto_aead_xchacha20poly1305_ietf_KEYBYTES) return std::nullopt;
  if (sealed.size() < kNonce + kTag) return std::nullopt;
  Bytes out(sealed.size() - kNonce - kTag);
  unsigned long long mlen = 0;
  if (crypto_aead_xchacha20poly1305_ietf_decrypt(out.data(), &mlen, nullptr, sealed.data() + kNonce,
                                                 sealed.size() - kNonce, aad.data(), aad.size(),
                                                 sealed.data(), key.data()) != 0) {
    Wipe(out);
    return std::nullopt;
  }
  out.resize(static_cast<size_t>(mlen));
  return out;
}

Bytes Kdf(const Bytes& ikm, std::string_view info) {
  RequireInit();
  unsigned char prk[crypto_kdf_hkdf_sha256_KEYBYTES];
  // Empty salt (RFC 5869: same as HashLen zero bytes).
  crypto_kdf_hkdf_sha256_extract(prk, nullptr, 0, ikm.data(), ikm.size());
  Bytes out(32);
  crypto_kdf_hkdf_sha256_expand(out.data(), out.size(), info.data(), info.size(), prk);
  sodium_memzero(prk, sizeof prk);
  return out;
}

void Wipe(Bytes& b) {
  if (!b.empty()) sodium_memzero(b.data(), b.size());
  b.clear();
}

void Wipe(std::string& s) {
  if (!s.empty()) sodium_memzero(s.data(), s.size());
  s.clear();
}

}  // namespace veyra::crypto
