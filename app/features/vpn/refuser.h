// The kill switch's stand-in proxy (VPN-004): a loopback port that Veyra holds for the whole run and where every
// connection is accepted and closed at once. While the VPN is on but its engine is not up (starting, reconnecting,
// gone), the request contexts point their SOCKS5 proxy here, so pages fail fast with a proxy error (and Veyra's
// VPN page) instead of waiting or going out directly. Holding the port also means no other program can take it.
// Windows: SO_EXCLUSIVEADDRUSE. Process-wide; started on first use, never stopped (one idle thread).

#pragma once

namespace veyra::vpn {

// The port (127.0.0.1), or 0 if no socket could be opened (callers then use port 9, discard, which is closed on
// both platforms by default: still no direct connection).
int RefuserPort();

}  // namespace veyra::vpn
