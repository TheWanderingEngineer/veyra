#include "app/services/update/crypto.h"

#include <algorithm>
#include <cstring>

#include "app/services/update/sha256.h"
#include "monocypher-ed25519.h"
#include "monocypher.h"

namespace veyra::update {
namespace {

constexpr char kHexDigits[] = "0123456789abcdef";
constexpr char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

int HexValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

int B64Value(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

std::string_view Trim(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) {
    s.remove_prefix(1);
  }
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) {
    s.remove_suffix(1);
  }
  return s;
}

// Calls |fn| for every non-empty, non-comment line.
template <typename Fn>
void ForEachLine(std::string_view text, Fn&& fn) {
  while (!text.empty()) {
    const size_t nl = text.find('\n');
    std::string_view line = Trim(text.substr(0, nl));
    text = nl == std::string_view::npos ? std::string_view() : text.substr(nl + 1);
    if (line.empty() || line.front() == '#') continue;
    fn(line);
  }
}

}  // namespace

std::string ToHex(const uint8_t* data, size_t size) {
  std::string out;
  out.reserve(size * 2);
  for (size_t i = 0; i < size; ++i) {
    out.push_back(kHexDigits[data[i] >> 4]);
    out.push_back(kHexDigits[data[i] & 15]);
  }
  return out;
}

bool FromHex(std::string_view hex, std::vector<uint8_t>* out) {
  if (hex.size() % 2 != 0) return false;
  out->clear();
  out->reserve(hex.size() / 2);
  for (size_t i = 0; i < hex.size(); i += 2) {
    const int hi = HexValue(hex[i]);
    const int lo = HexValue(hex[i + 1]);
    if (hi < 0 || lo < 0) return false;
    out->push_back(static_cast<uint8_t>(hi * 16 + lo));
  }
  return true;
}

std::string Base64Encode(const uint8_t* data, size_t size) {
  std::string out;
  out.reserve((size + 2) / 3 * 4);
  size_t i = 0;
  for (; i + 3 <= size; i += 3) {
    const uint32_t v = (uint32_t{data[i]} << 16) | (uint32_t{data[i + 1]} << 8) | data[i + 2];
    out.push_back(kB64[v >> 18]);
    out.push_back(kB64[(v >> 12) & 63]);
    out.push_back(kB64[(v >> 6) & 63]);
    out.push_back(kB64[v & 63]);
  }
  if (size - i == 1) {
    const uint32_t v = uint32_t{data[i]} << 16;
    out.push_back(kB64[v >> 18]);
    out.push_back(kB64[(v >> 12) & 63]);
    out += "==";
  } else if (size - i == 2) {
    const uint32_t v = (uint32_t{data[i]} << 16) | (uint32_t{data[i + 1]} << 8);
    out.push_back(kB64[v >> 18]);
    out.push_back(kB64[(v >> 12) & 63]);
    out.push_back(kB64[(v >> 6) & 63]);
    out.push_back('=');
  }
  return out;
}

bool Base64Decode(std::string_view text, std::vector<uint8_t>* out) {
  out->clear();
  if (text.size() % 4 != 0) return false;
  out->reserve(text.size() / 4 * 3);
  for (size_t i = 0; i < text.size(); i += 4) {
    const bool last = i + 4 == text.size();
    int v[4];
    int pad = 0;
    for (int j = 0; j < 4; ++j) {
      const char c = text[i + j];
      if (c == '=' && last && j >= 2) {
        v[j] = 0;
        ++pad;
        continue;
      }
      if (pad > 0) return false;  // Data after padding.
      v[j] = B64Value(c);
      if (v[j] < 0) return false;
    }
    const uint32_t n = (uint32_t(v[0]) << 18) | (uint32_t(v[1]) << 12) |
                       (uint32_t(v[2]) << 6) | uint32_t(v[3]);
    out->push_back(static_cast<uint8_t>(n >> 16));
    if (pad < 2) out->push_back(static_cast<uint8_t>(n >> 8));
    if (pad < 1) out->push_back(static_cast<uint8_t>(n));
    // Canonical encoding: the bits dropped by the padding must be zero.
    if ((pad == 1 && (n & 0xff) != 0) || (pad == 2 && (n & 0xffff) != 0)) return false;
  }
  return true;
}

PublicKey Ed25519PublicKey(const SecretSeed& seed) {
  uint8_t s[32];
  std::memcpy(s, seed.data(), 32);
  uint8_t secret[64];
  PublicKey pub;
  crypto_ed25519_key_pair(secret, pub.data(), s);  // Wipes |s|.
  crypto_wipe(secret, sizeof(secret));
  return pub;
}

Signature Ed25519Sign(const SecretSeed& seed, std::string_view message) {
  uint8_t s[32];
  std::memcpy(s, seed.data(), 32);
  uint8_t secret[64];
  uint8_t pub[32];
  crypto_ed25519_key_pair(secret, pub, s);
  Signature sig;
  crypto_ed25519_sign(sig.data(), secret,
                      reinterpret_cast<const uint8_t*>(message.data()), message.size());
  crypto_wipe(secret, sizeof(secret));
  return sig;
}

bool Ed25519Verify(const PublicKey& key, std::string_view message,
                   const Signature& signature) {
  return crypto_ed25519_check(signature.data(), key.data(),
                              reinterpret_cast<const uint8_t*>(message.data()),
                              message.size()) == 0;
}

std::string KeyId(const PublicKey& key) {
  const Sha256Digest d = Sha256Of(
      std::string_view(reinterpret_cast<const char*>(key.data()), key.size()));
  return ToHex(d.data(), 8);
}

std::vector<PublicKey> ParseTrustedKeys(const char* const* hex_keys) {
  std::vector<PublicKey> out;
  for (; hex_keys && *hex_keys; ++hex_keys) {
    PublicKey k;
    if (FromHexExact(*hex_keys, &k)) out.push_back(k);
  }
  return out;
}

std::vector<PublicKey> ParsePublicKeyFile(std::string_view text) {
  std::vector<PublicKey> out;
  bool bad = false;
  ForEachLine(text, [&](std::string_view line) {
    constexpr std::string_view kPrefix = "ed25519:";
    PublicKey k;
    if (line.substr(0, kPrefix.size()) == kPrefix &&
        FromHexExact(line.substr(kPrefix.size()), &k)) {
      out.push_back(k);
    } else {
      bad = true;  // PLACEHOLDER or garbage: trust nothing.
    }
  });
  if (bad) out.clear();
  return out;
}

std::string FormatPublicKeyFile(const PublicKey& key) {
  return "# Veyra update signing public key (Ed25519, key id " + KeyId(key) +
         "). See docs/RELEASE.md.\ned25519:" + ToHex(key) + "\n";
}

std::optional<SecretSeed> ParseSecretKeyFile(std::string_view text) {
  std::optional<SecretSeed> out;
  int count = 0;
  ForEachLine(text, [&](std::string_view line) {
    constexpr std::string_view kPrefix = "ed25519-secret:";
    ++count;
    SecretSeed s;
    if (line.substr(0, kPrefix.size()) == kPrefix &&
        FromHexExact(line.substr(kPrefix.size()), &s)) {
      out = s;
    }
  });
  if (count != 1) return std::nullopt;
  return out;
}

std::string FormatSecretKeyFile(const SecretSeed& seed) {
  return "# Veyra update SIGNING KEY (Ed25519 private key, key id " +
         KeyId(Ed25519PublicKey(seed)) +
         ").\n# Keep offline. Never commit, upload or copy it into the repository.\n"
         "ed25519-secret:" + ToHex(seed) + "\n";
}

bool VerifyWithAny(const std::vector<PublicKey>& keys, std::string_view message,
                   const Signature& signature) {
  for (const PublicKey& k : keys) {
    if (Ed25519Verify(k, message, signature)) return true;
  }
  return false;
}

}  // namespace veyra::update
