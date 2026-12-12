// The VPN's locations and settings of one profile (VPN-001..VPN-006), without CEF.
//
// A location = one imported WireGuard configuration (one server). Everything except the keys is kept as JSON in
// the profile's prefs ("vpn.locations"; prefs are never synced and never shown to agents: they are not in the
// settings schema). The keys (the interface's private key and the optional preshared key) live only in the OS
// keystore, one item per location ("vpn.<profile dir>.<location id>", KeySecret below), are never logged, never
// synced and never sent to the UI again after the import: the UI can only replace them by importing the file again.
//
// Settings (prefs, read synchronously at startup so the kill switch holds before any page loads):
//   vpn.enabled         bool    the VPN is on for this profile's windows in |scope|
//   vpn.scope           string  "normal" (default: the profile's normal windows), "private" (private windows only),
//                               "all" (both)
//   vpn.location        string  location id for normal windows
//   vpn.privateLocation string  location id for private windows ("" = the same as vpn.location)
//   vpn.bypass          string  the owner's own bypass entries, one per line (BypassEntry rules in proxy_rules.h)
//   vpn.locations       string  JSON array of Location (below)
//
// Unit tested: tests/unit/vpn_store_test.cc.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/features/vpn/core/wg_config.h"

namespace veyra::vpn {

inline constexpr char kEnabledKey[] = "vpn.enabled";
inline constexpr char kScopeKey[] = "vpn.scope";
inline constexpr char kLocationKey[] = "vpn.location";
inline constexpr char kPrivateLocationKey[] = "vpn.privateLocation";
inline constexpr char kBypassKey[] = "vpn.bypass";
inline constexpr char kLocationsKey[] = "vpn.locations";

inline constexpr size_t kMaxLocations = 200;
inline constexpr size_t kMaxNameBytes = 60;

enum class Scope { kNormal, kPrivate, kAll };
std::string_view ScopeName(Scope scope);
Scope ParseScope(std::string_view name);  // Unknown -> kNormal.
inline bool CoversNormal(Scope s) { return s != Scope::kPrivate; }
inline bool CoversPrivate(Scope s) { return s != Scope::kNormal; }

struct Location {
  std::string id;       // 16 lowercase hex characters, random
  std::string name;     // owner-editable, <= 60 bytes
  std::string country;  // ISO alpha-2 upper case, or "" (unknown: the owner picks one)
  std::string city;     // display, or ""
  bool favorite = false;
  int64_t created_ms = 0;
  int64_t last_used_ms = 0;
  // Last measured handshake round trip (ms, 0 = never), shown in the picker after a connect.
  int last_rtt_ms = 0;
  // Everything of the configuration except the keys.
  std::vector<std::string> addresses;
  std::vector<std::string> dns;
  int mtu = 0;
  std::string peer_public_key;
  bool has_preshared_key = false;
  std::string endpoint_host;
  int endpoint_port = 0;
  std::vector<std::string> allowed_ips;
  int keepalive = 0;
};

// Splits a parsed configuration: the location (no keys) and its secret.
Location LocationFromConfig(const WgConfig& config, std::string id, std::string name, std::string country,
                            std::string city, int64_t now_ms);

// JSON (prefs value) <-> locations. Parse skips invalid entries (a damaged pref never stops the browser).
std::string SerializeLocations(const std::vector<Location>& locations);
std::vector<Location> ParseLocations(std::string_view json);

bool IsValidLocationId(std::string_view id);
// A display name: trimmed, control characters removed, at most kMaxNameBytes (UTF-8 safe); nullopt if empty.
std::optional<std::string> CleanLocationName(std::string_view name);

// Keystore item of a location's keys: "vpn.<profile dir>.<id>" with unsafe characters of the folder name replaced.
std::string KeyItemName(std::string_view profile_dir, std::string_view location_id);

// The keystore value: 32 bytes of private key, then 32 bytes of preshared key or nothing.
struct KeySecret {
  std::vector<uint8_t> private_key;    // 32 bytes
  std::vector<uint8_t> preshared_key;  // 32 bytes or empty
};
std::vector<uint8_t> PackSecret(const KeySecret& secret);
std::optional<KeySecret> UnpackSecret(const std::vector<uint8_t>& blob);
std::optional<KeySecret> SecretFromConfig(const WgConfig& config);

}  // namespace veyra::vpn
