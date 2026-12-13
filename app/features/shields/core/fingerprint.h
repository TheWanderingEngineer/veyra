// Fingerprint protection ("farbling", PRIV-018): the CEF-free part. The
// renderer side (app/features/shields/fingerprint_renderer.h) wraps the page's
// readout APIs and calls these functions on the bytes a page reads back; the
// browser side (ShieldsFeature) makes the session keys and decides where the
// protection applies. Unit tested: tests/unit/shields_fingerprint_test.cc.
//
// Seeds: a random 32-byte session key per profile and launch (private windows
// get their own, new after the last private tab closes) is combined with the
// top-level page's site (registrable domain, eTLD+1) into a 64-bit seed with
// SipHash-2-4. Same site + same session = same seed (a page re-reading a value
// sees the same answer); another site or a new launch = another seed.
//
// Noise is content-dependent: the seed is mixed with a hash of the data read,
// so the same drawing gives the same readout, and a page cannot learn the
// "mask" by reading a canvas it filled itself and subtract it elsewhere.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>

#include "app/features/shields/core/site_policy.h"

namespace veyra::fingerprint {

using SessionKey = std::array<uint8_t, 32>;

// 64 lowercase hex characters <-> key (nullopt for anything else).
std::string KeyToHex(const SessionKey& key);
std::optional<SessionKey> KeyFromHex(std::string_view hex);

// SipHash-2-4 of |data| with a 128-bit key (the reference algorithm; tested
// against its published vectors).
uint64_t SipHash24(const uint8_t key[16], const uint8_t* data, size_t size);

// The site a seed is made for: the registrable domain of |host| (Public
// Suffix List, private section included: alice.github.io and bob.github.io
// are different sites), else the host itself (IP literals, "localhost"),
// lowercase. "" for "".
std::string SiteForHost(std::string_view host);
// The same for a URL ("" for a URL without an http(s) host).
std::string SiteForUrl(std::string_view url);

// The seed of |site| in the session of |key|.
uint64_t SiteSeed(const SessionKey& key, std::string_view site);

// Small deterministic PRNG (SplitMix64).
class Prng {
 public:
  explicit Prng(uint64_t seed) : state_(seed) {}
  uint64_t Next();
  // Uniform in [0, n) (n > 0).
  uint64_t Below(uint64_t n);

 private:
  uint64_t state_;
};

// Fast 64-bit hash of |size| bytes (content dependence of the noise; not
// cryptographic).
uint64_t HashBytes(const uint8_t* data, size_t size);

// Canvas / WebGL pixels: RGBA bytes (|size| / 4 pixels, rest ignored). Flips
// the lowest bit of one color channel (never alpha) of a few pixels chosen by
// the seed and the content: about 8 + pixels / 2048. Opaque pixels first (a
// change survives putImageData exactly); fully transparent pixels are never
// touched, so a blank canvas stays blank. Returns how many pixels changed.
size_t FarblePixels(uint8_t* rgba, size_t size, uint64_t seed);

// Audio samples (AudioBuffer channel data, AnalyserNode float data): every
// finite non-zero value is scaled by 1 + r * 2^-20 (|r| < 1, from the seed and
// the content): about -120 dB, far below hearing, yet any sum or hash of the
// samples changes. Zeros (silence) and non-finite values stay as they are.
// Returns how many values changed.
size_t FarbleFloats(float* values, size_t count, uint64_t seed);

// AnalyserNode byte data: flips the lowest bit of about 1 + count / 64
// non-zero entries. Returns how many changed.
size_t FarbleBytes(uint8_t* values, size_t count, uint64_t seed);

// navigator.hardwareConcurrency: one of 2, 4, 6, 8 (not 2 when the real value
// is 4 or more, so pages still use several workers), never above |real|;
// |real| itself when it is below 2.
int FarbledHardwareConcurrency(int real, uint64_t seed);

// navigator.deviceMemory: 4 or 8 (Chrome's buckets), never above min(real, 8);
// |real| when it is below 4.
double FarbledDeviceMemory(double real, uint64_t seed);

// WEBGL_debug_renderer_info: the GPU family without the model.
//   "ANGLE (NVIDIA, NVIDIA GeForce GTX 1080 Ti (0x00001B06) Direct3D11 vs_5_0 ps_5_0, D3D11)"
//     -> "ANGLE (NVIDIA, NVIDIA Graphics Direct3D11 vs_5_0 ps_5_0, D3D11)"
//   "ANGLE (Apple, ANGLE Metal Renderer: Apple M2, Unspecified Version)"
//     -> "ANGLE (Apple, ANGLE Metal Renderer: Apple GPU, Unspecified Version)"
// SwiftShader (software) strings are generic already and kept; anything that
// is not an "ANGLE (vendor, device, backend)" string becomes
// "ANGLE (Unknown, Generic Renderer, Unknown)".
std::string GeneralizeWebGlRenderer(std::string_view renderer);
// "Google Inc. (NVIDIA)" stays (vendor family only); anything else becomes
// "Google Inc.".
std::string GeneralizeWebGlVendor(std::string_view vendor);

// Where the protection applies: the setting is on, Shields are not off for
// the site (the per-site Shields switch turns everything off, like Brave's),
// and the site is not in the profile's exceptions (|exceptions| holds site
// keys; a parent domain covers its subdomains). |site_key| is
// shields::SiteKeyForUrl of the top-level page.
bool ProtectionApplies(bool enabled, const shields::SiteSettings& sites,
                       const std::set<std::string, std::less<>>& exceptions, std::string_view site_key);

}  // namespace veyra::fingerprint
