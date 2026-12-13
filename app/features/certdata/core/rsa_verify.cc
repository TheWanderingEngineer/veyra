#include "app/features/certdata/core/rsa_verify.h"

#include <cstring>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")
#elif defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#endif

namespace veyra::certdata {
namespace {

// One DER element: tag, contents. Definite lengths only (DER), at most 4
// length bytes, minimal encoding not enforced beyond that.
struct Der {
  uint8_t tag = 0;
  std::string_view body;
};

bool ReadDer(std::string_view* in, Der* out) {
  if (in->size() < 2) return false;
  const auto* p = reinterpret_cast<const uint8_t*>(in->data());
  out->tag = p[0];
  size_t len = p[1];
  size_t header = 2;
  if (len & 0x80) {
    const size_t n = len & 0x7f;
    if (n == 0 || n > 4 || in->size() < 2 + n) return false;
    len = 0;
    for (size_t i = 0; i < n; ++i) len = (len << 8) | p[2 + i];
    if (len < 0x80) return false;  // Long form for a short length: not DER.
    header += n;
  }
  if (in->size() - header < len) return false;
  out->body = in->substr(header, len);
  in->remove_prefix(header + len);
  return true;
}

// A positive INTEGER without its sign-padding zero byte.
bool ReadPositiveInteger(std::string_view* in, std::string_view* value) {
  Der d;
  if (!ReadDer(in, &d) || d.tag != 0x02 || d.body.empty()) return false;
  std::string_view v = d.body;
  if (static_cast<uint8_t>(v[0]) & 0x80) return false;  // Negative.
  if (v[0] == 0) {
    if (v.size() == 1 || !(static_cast<uint8_t>(v[1]) & 0x80)) return false;  // Not minimal.
    v.remove_prefix(1);
  }
  *value = v;
  return true;
}

// rsaEncryption, 1.2.840.113549.1.1.1.
constexpr char kRsaOid[] = "\x2a\x86\x48\x86\xf7\x0d\x01\x01\x01";

#if defined(_WIN32)
bool PlatformVerify(const RsaPublicKey& key, const Digest& digest, std::string_view sig) {
  BCRYPT_ALG_HANDLE alg = nullptr;
  if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_RSA_ALGORITHM, nullptr, 0) != 0) return false;
  std::vector<uint8_t> blob(sizeof(BCRYPT_RSAKEY_BLOB) + key.exponent.size() + key.modulus.size());
  BCRYPT_RSAKEY_BLOB header{};
  header.Magic = BCRYPT_RSAPUBLIC_MAGIC;
  header.BitLength = static_cast<ULONG>(key.bits);
  header.cbPublicExp = static_cast<ULONG>(key.exponent.size());
  header.cbModulus = static_cast<ULONG>(key.modulus.size());
  std::memcpy(blob.data(), &header, sizeof(header));
  std::memcpy(blob.data() + sizeof(header), key.exponent.data(), key.exponent.size());
  std::memcpy(blob.data() + sizeof(header) + key.exponent.size(), key.modulus.data(),
              key.modulus.size());
  BCRYPT_KEY_HANDLE handle = nullptr;
  bool ok = false;
  if (BCryptImportKeyPair(alg, nullptr, BCRYPT_RSAPUBLIC_BLOB, &handle, blob.data(),
                          static_cast<ULONG>(blob.size()), 0) == 0) {
    BCRYPT_PKCS1_PADDING_INFO padding{BCRYPT_SHA256_ALGORITHM};
    std::vector<uint8_t> s(sig.begin(), sig.end());
    Digest d = digest;
    ok = BCryptVerifySignature(handle, &padding, d.data(), static_cast<ULONG>(d.size()), s.data(),
                               static_cast<ULONG>(s.size()), BCRYPT_PAD_PKCS1) == 0;
    BCryptDestroyKey(handle);
  }
  BCryptCloseAlgorithmProvider(alg, 0);
  return ok;
}
#elif defined(__APPLE__)
bool PlatformVerify(const RsaPublicKey& key, const Digest& digest, std::string_view sig) {
  CFDataRef key_data = CFDataCreate(nullptr, reinterpret_cast<const UInt8*>(key.pkcs1.data()),
                                    static_cast<CFIndex>(key.pkcs1.size()));
  const void* names[] = {kSecAttrKeyType, kSecAttrKeyClass};
  const void* values[] = {kSecAttrKeyTypeRSA, kSecAttrKeyClassPublic};
  CFDictionaryRef attrs = CFDictionaryCreate(nullptr, names, values, 2,
                                             &kCFTypeDictionaryKeyCallBacks,
                                             &kCFTypeDictionaryValueCallBacks);
  // A key made from bytes: nothing is stored in or read from a keychain.
  SecKeyRef sec_key = (key_data && attrs) ? SecKeyCreateWithData(key_data, attrs, nullptr) : nullptr;
  bool ok = false;
  if (sec_key) {
    CFDataRef digest_data = CFDataCreate(nullptr, digest.data(), static_cast<CFIndex>(digest.size()));
    CFDataRef sig_data = CFDataCreate(nullptr, reinterpret_cast<const UInt8*>(sig.data()),
                                      static_cast<CFIndex>(sig.size()));
    if (digest_data && sig_data) {
      ok = SecKeyVerifySignature(sec_key, kSecKeyAlgorithmRSASignatureDigestPKCS1v15SHA256,
                                 digest_data, sig_data, nullptr);
    }
    if (digest_data) CFRelease(digest_data);
    if (sig_data) CFRelease(sig_data);
    CFRelease(sec_key);
  }
  if (attrs) CFRelease(attrs);
  if (key_data) CFRelease(key_data);
  return ok;
}
#else
bool PlatformVerify(const RsaPublicKey&, const Digest&, std::string_view) { return false; }
#endif

}  // namespace

std::optional<RsaPublicKey> ParseRsaSpki(std::string_view spki) {
  std::string_view in = spki;
  Der outer;
  if (!ReadDer(&in, &outer) || outer.tag != 0x30 || !in.empty()) return std::nullopt;
  std::string_view body = outer.body;
  Der algorithm, bits;
  if (!ReadDer(&body, &algorithm) || algorithm.tag != 0x30) return std::nullopt;
  if (!ReadDer(&body, &bits) || bits.tag != 0x03 || !body.empty()) return std::nullopt;
  // AlgorithmIdentifier: rsaEncryption with NULL parameters.
  std::string_view alg = algorithm.body;
  Der oid, params;
  if (!ReadDer(&alg, &oid) || oid.tag != 0x06 ||
      oid.body != std::string_view(kRsaOid, sizeof(kRsaOid) - 1)) {
    return std::nullopt;
  }
  if (!ReadDer(&alg, &params) || params.tag != 0x05 || !params.body.empty() || !alg.empty()) {
    return std::nullopt;
  }
  // BIT STRING with no unused bits, holding RSAPublicKey ::= SEQUENCE { n, e }.
  if (bits.body.empty() || bits.body[0] != 0) return std::nullopt;
  RsaPublicKey key;
  key.pkcs1 = bits.body.substr(1);
  std::string_view pkcs1 = key.pkcs1;
  Der seq;
  if (!ReadDer(&pkcs1, &seq) || seq.tag != 0x30 || !pkcs1.empty()) return std::nullopt;
  std::string_view ints = seq.body;
  if (!ReadPositiveInteger(&ints, &key.modulus) || !ReadPositiveInteger(&ints, &key.exponent) ||
      !ints.empty()) {
    return std::nullopt;
  }
  if (key.exponent.size() > 4) return std::nullopt;
  const auto top = static_cast<uint8_t>(key.modulus[0]);
  int lead = 0;
  for (int b = 7; b >= 0 && !(top & (1 << b)); --b) ++lead;
  key.bits = static_cast<int>(key.modulus.size()) * 8 - lead;
  if (key.bits < 2048 || key.bits > 8192) return std::nullopt;
  return key;
}

bool VerifyRsaPkcs1Sha256(std::string_view spki, const Digest& digest, std::string_view signature) {
  const std::optional<RsaPublicKey> key = ParseRsaSpki(spki);
  if (!key || signature.size() != key->modulus.size()) return false;
  return PlatformVerify(*key, digest, signature);
}

}  // namespace veyra::certdata
