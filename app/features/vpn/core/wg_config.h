// WireGuard configuration files (VPN-001), without CEF: the "wg-quick" .conf format every WireGuard VPN
// provider hands out (Mullvad, Proton, IVPN, AirVPN, Windscribe, ...).
//
//   [Interface]
//   PrivateKey = <base64, 32 bytes>
//   Address = 10.64.1.2/32, fc00:bbbb::2/128
//   DNS = 10.64.0.1
//   MTU = 1420                       (optional)
//   [Peer]
//   PublicKey = <base64, 32 bytes>
//   PresharedKey = <base64, 32 bytes> (optional)
//   AllowedIPs = 0.0.0.0/0, ::/0
//   Endpoint = 185.65.134.66:51820 | [2a03::1]:51820 | se-sto-wg-001.relays.example:51820
//   PersistentKeepalive = 25         (optional)
//
// Veyra runs WireGuard in its own userspace engine (docs/bridge/vpn_engine.md) and only for its own traffic, so the
// system-level keys (ListenPort, FwMark, Table, SaveConfig, PreUp/PostUp/PreDown/PostDown scripts) are read past
// and never acted on; scripts are reported in |ignored| so the import can say so. Exactly one [Peer] is supported
// (provider files have one). Comments may carry hints: "# Country: Germany" / "# Country: de", "# City: Berlin",
// "# Name: ..." (see location_guess.h).
//
// Limits: 64 KiB of text, 16 addresses / DNS servers / allowed IPs each. Keys never appear in error messages.
//
// Unit tested: tests/unit/vpn_config_test.cc.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::vpn {

inline constexpr size_t kMaxConfigBytes = 64 * 1024;
inline constexpr size_t kMaxListItems = 16;

struct WgPeer {
  std::string public_key;     // base64 (44 chars), 32 bytes
  std::string preshared_key;  // base64 or ""
  std::string endpoint_host;  // host name or IP literal (IPv6 without brackets)
  int endpoint_port = 0;      // 1..65535
  std::vector<std::string> allowed_ips;  // normalized CIDRs
  int keepalive = 0;          // seconds, 0 = off (0..65535)
};

struct WgConfig {
  std::string private_key;              // base64 (44 chars), 32 bytes
  std::vector<std::string> addresses;   // CIDRs ("10.64.1.2/32"); a bare address gets /32 or /128
  std::vector<std::string> dns;         // IP literals (host names in DNS = are search domains: kept separately)
  std::vector<std::string> dns_search;  // search domains from DNS = (not used by the engine)
  int mtu = 0;                          // 0 = engine default; else 576..9000
  WgPeer peer;
  // Hints from comments ("" if none).
  std::string hint_country;
  std::string hint_city;
  std::string hint_name;
  // Keys that were read past (scripts, system routing): "PostUp", "Table", ...
  std::vector<std::string> ignored;

  bool has_ipv6_address() const;
  bool routes_ipv6() const;  // AllowedIPs contains ::/0 (or any v6 range)
};

struct ParseResult {
  std::optional<WgConfig> config;
  std::string error;  // Plain English, safe to show (never contains key material).
};

ParseResult ParseWgConfig(std::string_view text);

// The 32 bytes of a base64 WireGuard key, or nullopt (wrong length, bad characters, bad padding).
std::optional<std::vector<uint8_t>> DecodeKey(std::string_view base64);
std::string EncodeKey(const uint8_t* bytes, size_t n);  // standard base64 with padding

// "10.0.0.1/32" style CIDR, IPv4 or IPv6: normalized text (lowercase, prefix added if missing when |default_prefix|),
// or nullopt.
std::optional<std::string> NormalizeCidr(std::string_view text, bool default_prefix);
bool IsIpv4Literal(std::string_view s);
bool IsIpv6Literal(std::string_view s);  // without brackets
bool IsHostName(std::string_view s);     // RFC 1123 host name, <= 253 chars, at least one dot or "localhost"-free

}  // namespace veyra::vpn
