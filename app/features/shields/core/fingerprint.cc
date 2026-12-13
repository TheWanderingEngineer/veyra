#include "app/features/shields/core/fingerprint.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "app/features/passwords/core/public_suffix.h"

namespace veyra::fingerprint {
namespace {

constexpr uint64_t Rotl(uint64_t x, int b) { return (x << b) | (x >> (64 - b)); }

uint64_t Load64(const uint8_t* p) {
  uint64_t v = 0;
  for (int i = 7; i >= 0; --i) v = (v << 8) | p[i];  // little endian
  return v;
}

// SplitMix64's finalizer: a good 64-bit mixer.
uint64_t Mix(uint64_t z) {
  z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
  z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
  return z ^ (z >> 31);
}

std::string Lower(std::string_view s) {
  std::string out(s);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

// A vendor name as GPU strings carry it ("NVIDIA", "Intel Inc.", "ATI
// Technologies Inc."): short and plain, else "Unknown".
std::string CleanVendor(std::string_view v) {
  if (v.empty() || v.size() > 40) return "Unknown";
  for (char c : v) {
    const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == ' ' ||
                    c == '.' || c == '-' || c == '&';
    if (!ok) return "Unknown";
  }
  return std::string(v);
}

// The first word of a vendor name ("Intel Inc." -> "Intel").
std::string Family(std::string_view vendor) {
  const size_t space = vendor.find(' ');
  std::string f(vendor.substr(0, space));
  return f.empty() ? "Unknown" : f;
}

constexpr char kGenericRenderer[] = "ANGLE (Unknown, Generic Renderer, Unknown)";

}  // namespace

std::string KeyToHex(const SessionKey& key) {
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(64);
  for (uint8_t b : key) {
    out.push_back(kHex[b >> 4]);
    out.push_back(kHex[b & 15]);
  }
  return out;
}

std::optional<SessionKey> KeyFromHex(std::string_view hex) {
  if (hex.size() != 64) return std::nullopt;
  auto nibble = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
  };
  SessionKey key{};
  for (size_t i = 0; i < 32; ++i) {
    const int hi = nibble(hex[2 * i]), lo = nibble(hex[2 * i + 1]);
    if (hi < 0 || lo < 0) return std::nullopt;
    key[i] = static_cast<uint8_t>((hi << 4) | lo);
  }
  return key;
}

uint64_t SipHash24(const uint8_t key[16], const uint8_t* data, size_t size) {
  const uint64_t k0 = Load64(key), k1 = Load64(key + 8);
  uint64_t v0 = 0x736f6d6570736575ull ^ k0;
  uint64_t v1 = 0x646f72616e646f6dull ^ k1;
  uint64_t v2 = 0x6c7967656e657261ull ^ k0;
  uint64_t v3 = 0x7465646279746573ull ^ k1;
  auto round = [&] {
    v0 += v1; v1 = Rotl(v1, 13); v1 ^= v0; v0 = Rotl(v0, 32);
    v2 += v3; v3 = Rotl(v3, 16); v3 ^= v2;
    v0 += v3; v3 = Rotl(v3, 21); v3 ^= v0;
    v2 += v1; v1 = Rotl(v1, 17); v1 ^= v2; v2 = Rotl(v2, 32);
  };
  const size_t whole = size - size % 8;
  for (size_t i = 0; i < whole; i += 8) {
    const uint64_t m = Load64(data + i);
    v3 ^= m;
    round();
    round();
    v0 ^= m;
  }
  uint64_t b = static_cast<uint64_t>(size) << 56;
  for (size_t i = whole; i < size; ++i) b |= static_cast<uint64_t>(data[i]) << (8 * (i - whole));
  v3 ^= b;
  round();
  round();
  v0 ^= b;
  v2 ^= 0xff;
  round();
  round();
  round();
  round();
  return v0 ^ v1 ^ v2 ^ v3;
}

std::string SiteForHost(std::string_view host) {
  while (!host.empty() && host.back() == '.') host.remove_suffix(1);
  if (host.empty()) return {};
  std::string site = host.front() == '[' ? std::string() : passwords::PslRegistrableDomain(host, true);
  return site.empty() ? Lower(host) : site;
}

std::string SiteForUrl(std::string_view url) { return SiteForHost(shields::HostOfUrl(url)); }

uint64_t SiteSeed(const SessionKey& key, std::string_view site) {
  // SipHash keyed with the key's first half, over its second half and the site.
  std::string message(reinterpret_cast<const char*>(key.data() + 16), 16);
  message += "veyra-farble-v1|";
  message += site;
  return SipHash24(key.data(), reinterpret_cast<const uint8_t*>(message.data()), message.size());
}

uint64_t Prng::Next() {
  state_ += 0x9e3779b97f4a7c15ull;
  return Mix(state_);
}

uint64_t Prng::Below(uint64_t n) { return n ? Next() % n : 0; }

uint64_t HashBytes(const uint8_t* data, size_t size) {
  uint64_t h = 0x243f6a8885a308d3ull ^ (size * 0x9e3779b97f4a7c15ull);
  if (!data) return Mix(h);
  const size_t whole = size - size % 8;
  for (size_t i = 0; i < whole; i += 8) {
    uint64_t w;
    std::memcpy(&w, data + i, 8);
    h = Rotl((h ^ w) * 0xff51afd7ed558ccdull, 29);
  }
  uint64_t tail = 0;
  for (size_t i = whole; i < size; ++i) tail = (tail << 8) | data[i];
  h = Rotl((h ^ tail) * 0xc4ceb9fe1a85ec53ull, 29);
  return Mix(h);
}

size_t FarblePixels(uint8_t* rgba, size_t size, uint64_t seed) {
  const size_t pixels = size / 4;
  if (!rgba || pixels == 0) return 0;
  Prng prng(seed ^ HashBytes(rgba, pixels * 4));
  const size_t want = std::min<size_t>(pixels, 8 + pixels / 2048);
  size_t changed = 0;
  // Opaque pixels first; then any visible one (a canvas without opaque pixels).
  for (int pass = 0; pass < 2 && changed == 0; ++pass) {
    const uint8_t min_alpha = pass == 0 ? 255 : 1;
    for (size_t tries = 0; tries < want * 8 && changed < want; ++tries) {
      const size_t i = static_cast<size_t>(prng.Below(pixels)) * 4;
      const size_t channel = static_cast<size_t>(prng.Below(3));
      if (rgba[i + 3] < min_alpha) continue;
      rgba[i + channel] ^= 1;
      ++changed;
    }
  }
  return changed;
}

size_t FarbleFloats(float* values, size_t count, uint64_t seed) {
  if (!values || count == 0) return 0;
  Prng prng(seed ^ HashBytes(reinterpret_cast<const uint8_t*>(values), count * sizeof(float)));
  size_t changed = 0;
  for (size_t i = 0; i < count; ++i) {
    const float v = values[i];
    if (v == 0.0f || !std::isfinite(v)) continue;
    // r in [-1, 1).
    const double r = static_cast<double>(prng.Next() >> 11) * 0x1.0p-52 - 1.0;
    const float out = static_cast<float>(static_cast<double>(v) * (1.0 + r * 0x1.0p-20));
    if (out != v && std::isfinite(out)) {
      values[i] = out;
      ++changed;
    }
  }
  return changed;
}

size_t FarbleBytes(uint8_t* values, size_t count, uint64_t seed) {
  if (!values || count == 0) return 0;
  Prng prng(seed ^ HashBytes(values, count));
  const size_t want = 1 + count / 64;
  size_t changed = 0;
  for (size_t tries = 0; tries < want * 8 && changed < want; ++tries) {
    const size_t i = static_cast<size_t>(prng.Below(count));
    if (values[i] == 0) continue;
    values[i] ^= 1;
    ++changed;
  }
  return changed;
}

int FarbledHardwareConcurrency(int real, uint64_t seed) {
  if (real < 2) return real;
  int candidates[4];
  int n = 0;
  for (int v : {2, 4, 6, 8}) {
    if (v <= real && !(v == 2 && real >= 4)) candidates[n++] = v;
  }
  return candidates[Prng(seed ^ 0x6863ull).Below(static_cast<uint64_t>(n))];
}

double FarbledDeviceMemory(double real, uint64_t seed) {
  if (!(real >= 4)) return real;  // also NaN
  const double cap = std::min(real, 8.0);
  return cap >= 8 && Prng(seed ^ 0x646dull).Below(2) == 1 ? 8.0 : 4.0;
}

std::string GeneralizeWebGlRenderer(std::string_view renderer) {
  if (renderer.find("SwiftShader") != std::string_view::npos) return std::string(renderer);
  constexpr std::string_view kPrefix = "ANGLE (";
  if (renderer.substr(0, kPrefix.size()) != kPrefix || renderer.size() < kPrefix.size() + 1 ||
      renderer.back() != ')') {
    return kGenericRenderer;
  }
  const std::string_view inner = renderer.substr(kPrefix.size(), renderer.size() - kPrefix.size() - 1);
  const size_t first = inner.find(", ");
  const size_t last = inner.rfind(", ");
  if (first == std::string_view::npos || last == first) return kGenericRenderer;
  const std::string vendor = CleanVendor(inner.substr(0, first));
  const std::string_view device = inner.substr(first + 2, last - first - 2);
  const std::string_view backend_in = inner.substr(last + 2);
  const std::string family = Family(vendor);

  std::string device_out;
  constexpr std::string_view kMetal = "ANGLE Metal Renderer: ";
  if (device.substr(0, kMetal.size()) == kMetal) {
    device_out = std::string(kMetal) + (family == "Apple" ? "Apple GPU" : family + " Graphics");
  } else {
    device_out = family + " Graphics";
    // Keep the generic Direct3D shader-model tail ("Direct3D11 vs_5_0 ps_5_0").
    const size_t d3d = device.find(" Direct3D");
    if (d3d != std::string_view::npos) {
      bool plain = true;
      for (char c : device.substr(d3d)) {
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == ' ' ||
              c == '_')) {
          plain = false;
        }
      }
      if (plain) device_out += std::string(device.substr(d3d));
    }
  }
  std::string backend;
  if (backend_in == "Unspecified Version") {
    backend = std::string(backend_in);
  } else {
    backend = CleanVendor(backend_in.substr(0, backend_in.find(' ')));  // "D3D11", "OpenGL", "Vulkan"
  }
  return "ANGLE (" + vendor + ", " + device_out + ", " + backend + ")";
}

std::string GeneralizeWebGlVendor(std::string_view vendor) {
  constexpr std::string_view kGoogle = "Google Inc. (";
  if (vendor.substr(0, kGoogle.size()) == kGoogle && vendor.size() > kGoogle.size() + 1 && vendor.back() == ')') {
    const std::string family =
        CleanVendor(vendor.substr(kGoogle.size(), vendor.size() - kGoogle.size() - 1));
    if (family != "Unknown") return std::string(kGoogle) + family + ")";
  }
  return "Google Inc.";
}

bool ProtectionApplies(bool enabled, const shields::SiteSettings& sites,
                       const std::set<std::string, std::less<>>& exceptions, std::string_view site_key) {
  if (!enabled) return false;
  if (site_key.empty()) return true;
  return sites.SiteEnabled(site_key) && !shields::HostMatches(exceptions, site_key);
}

}  // namespace veyra::fingerprint
