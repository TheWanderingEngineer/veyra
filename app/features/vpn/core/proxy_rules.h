// Chromium proxy settings for the VPN (VPN-003, VPN-004), without CEF.
//
// While the VPN is on for a request context, its "proxy" pref is
//   {mode: "fixed_servers", server: "socks5://127.0.0.1:<port>", bypass_list: BypassList(own)}
// - fixed_servers with a single SOCKS5 server has no DIRECT fallback: if the engine is down, requests fail (the kill
//   switch) instead of going out on the real connection;
// - socks5:// makes Chromium send host names to the proxy (no local DNS lookup for proxied requests);
// - QUIC / HTTP/3 is only ever used for DIRECT connections, so it never runs outside the tunnel;
// - the bypass list sends only these directly: loopback (Chromium's implicit rules), the LAN (RFC 1918, link-local,
//   IPv6 unique-local and link-local), Tailscale (100.64.0.0/10 and *.ts.net: the owner's sync and update server),
//   single-label LAN names (<local>), mDNS *.local and home.arpa, plus the owner's own entries.
// When the engine is not up yet (connecting, reconnecting), the server is a "blackhole" port: a loopback port Veyra
// holds bound but never listens on, so every connection is refused at once (app/features/vpn/blackhole.h).
//
// Unit tested: tests/unit/vpn_config_test.cc.

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::vpn {

inline constexpr size_t kMaxBypassEntries = 50;

// The built-in entries, in order.
const std::vector<std::string_view>& BuiltinBypass();

// One of the owner's own entries: "example.com", "*.example.com", ".example.com", an IPv4 / IPv6 address or a
// CIDR range. Returns the normalized entry (lower case, "*." form for suffixes), or nullopt with |error| set.
std::optional<std::string> NormalizeBypassEntry(std::string_view entry, std::string* error = nullptr);

// "one per line" text (the pref) -> normalized entries; invalid lines are dropped (and counted in |dropped|).
std::vector<std::string> ParseBypassText(std::string_view text, int* dropped = nullptr);
std::string BypassText(const std::vector<std::string>& entries);

// Chromium's bypass_list value: the built-in entries, then |own|, separated by ";".
std::string BypassList(const std::vector<std::string>& own);

// Does a request to |host| (a URL's host: lower case, IPv6 without brackets) go directly, by the same rules Chromium
// applies to BypassList(own)? Used by the kill switch's request gate (vpn_feature.cc), which must agree with the
// proxy settings: loopback (Chromium's implicit rules), the built-in entries, the owner's entries.
bool BypassMatches(std::string_view host, const std::vector<std::string>& own);

// "socks5://127.0.0.1:<port>".
std::string SocksServer(int port);

// "127.0.0.1:1080" (the engine's "socks" field) -> 1080, if it is a loopback IPv4 address with a valid port.
std::optional<int> ParseLoopbackSocks(std::string_view host_port);

// Net errors (negative net::Error values) that mean "the proxy is not there / refused / failed". While the VPN is on
// but its tunnel is not up (connecting, reconnecting, failed), these get the VPN error page (the kill switch) instead
// of a generic connection error; while the tunnel is up they are the site's own errors.
bool IsProxyNetError(int net_error);

}  // namespace veyra::vpn
