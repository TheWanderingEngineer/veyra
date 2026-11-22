// Signed update manifests (UPD-002, UPD-006, UPD-007, ADR-0004). No CEF
// dependency; shared by the browser and veyra_release_tool so both sides
// always agree on the format.
//
// Feed layout (static files, served from the mini PC over Tailscale, UPD-005):
//   <feed>/windows-x64/stable.json     signed manifest of the Stable channel
//   <feed>/windows-x64/dev.json        signed manifest of the Dev channel
//   <feed>/windows-x64/<package>.zip   packages named by the manifests
//
// A signed manifest file is one header line followed by the manifest JSON:
//   veyra-signed-manifest-v1 <key id> <base64 Ed25519 signature>\n
//   {"format":1,"product":"veyra",...}
// The signature covers kManifestDomain + the exact JSON bytes, so nothing is
// parsed before the signature checks out, and no canonical JSON is needed.
// Manifest JSON members:
//   format 1 · product "veyra" · platform "windows-x64" | "macos-arm64" ·
//   channel "stable" | "dev" · version "MAJOR.MINOR.PATCH" · cef · chromium ·
//   published (ISO 8601) · critical (bool) · notes (plain text, ≤ 8 KB) ·
//   package {file, size, sha256 (hex), signature (base64; package.h)}

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/services/update/crypto.h"
#include "app/services/update/version.h"

namespace veyra::update {

inline constexpr std::string_view kManifestHeader = "veyra-signed-manifest-v1";
inline constexpr std::string_view kManifestDomain = "veyra-manifest-v1\n";
inline constexpr size_t kMaxManifestBytes = 64 * 1024;
inline constexpr size_t kMaxNotesBytes = 8 * 1024;
inline constexpr int64_t kMaxPackageBytes = int64_t{2} * 1024 * 1024 * 1024;
inline constexpr std::string_view kPlatformWindowsX64 = "windows-x64";
inline constexpr std::string_view kPlatformMacArm64 = "macos-arm64";

enum class Channel { kStable, kDev };
std::string_view ChannelName(Channel channel);
std::optional<Channel> ParseChannel(std::string_view name);

struct PackageInfo {
  std::string file;       // Plain file name in the manifest's folder.
  int64_t size = 0;
  std::string sha256;     // 64 lowercase hex digits.
  Signature signature{};  // Over PackageStatement() (package.h).
};

struct Manifest {
  std::string platform;
  Channel channel = Channel::kStable;
  Version version;
  std::string cef;
  std::string chromium;
  std::string published;
  bool critical = false;
  std::string notes;
  PackageInfo package;
};

struct ManifestResult {
  std::optional<Manifest> manifest;
  std::string error;  // Short user-visible reason when !manifest.
};

// Checks the signature with |keys| first, then parses and validates the JSON
// and that it is meant for |platform| and |channel|.
ManifestResult VerifyManifest(std::string_view signed_file,
                              const std::vector<PublicKey>& keys,
                              std::string_view platform, Channel channel);

// Release tool side.
std::string ManifestToJson(const Manifest& manifest);
std::string SignManifestJson(std::string_view json, const SecretSeed& seed);

// Safe package file name: [A-Za-z0-9._-], 1..128 chars, no leading '.',
// ends with ".zip".
bool IsValidPackageFileName(std::string_view name);

// Feed URL rules: "" (updates off) or an absolute http(s) URL with a host,
// ≤ 512 chars, no user info, query or fragment, no whitespace or controls.
bool IsValidFeedUrl(std::string_view url);
// <feed>/<platform>/<channel>.json (one '/' between parts).
std::string ManifestUrl(std::string_view feed, std::string_view platform, Channel channel);
// The package URL: same folder as the manifest.
std::string PackageUrl(std::string_view manifest_url, std::string_view file);

}  // namespace veyra::update
