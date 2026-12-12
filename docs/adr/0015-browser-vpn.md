# ADR-0015: A VPN for Veyra only (WireGuard engine + per-profile proxy)

- **Status:** Accepted (owner request 2026-12-12: "built-in VPN" leaves the non-goals)
- **Date:** 2026-12-12
- **Deciders:** developer (owner)
- **Related requirements:** VPN-001..VPN-012 (requirements Section 36)
- **Related ADRs:** ADR-0010 (feature plugins), ADR-0011 (profiles), ADR-0014 (agent connector: agents get no VPN)
- **Contracts:** [`docs/bridge/vpn.md`](../bridge/vpn.md) (browser side and UI),
  [`docs/bridge/vpn_engine.md`](../bridge/vpn_engine.md) (engine protocol)

## Context

The owner wants Veyra's browsing to go through a VPN of his choice (his provider's WireGuard servers, or his own)
without a system VPN: other apps, games and the owner's Tailscale network must keep their normal route, and nothing
may need admin rights, a driver or a system setting. It must not leak: no direct connection when the tunnel is down,
no DNS outside it, no WebRTC address leak, and the keys must stay as safe as the owner's other secrets.

## Decision

1. **The tunnel runs in a separate program, `veyra-vpn`** (Rust: BoringTun WireGuard + smoltcp userspace TCP/IP),
   started by the browser process, controlled by JSON lines over its stdin/stdout, offering **SOCKS5 on 127.0.0.1**.
   No adapter, no routes. It resolves names inside the tunnel, has no direct path at all, exits when its stdin closes
   or its parent dies, and answers only its own Veyra (it checks the process behind every connection).
2. **Chromium routes through it with the profile's `proxy` pref** (`fixed_servers`, `socks5://`, no DIRECT
   fallback), set on the profile's request context; private windows' in-memory context gets its own value. The
   bypass list keeps this device, the local network, Tailscale (100.64.0.0/10, `*.ts.net`) and the owner's own
   entries direct.
3. **Kill switch, always on**, in three layers: the engine refuses SOCKS while its tunnel is down; while no engine
   listens the proxy points at a local "refuser" port (accepts and closes); a request gate in the VPN's resource
   handler fails covered tabs' non-bypassed requests while the tunnel is not up (the moment before Chromium applies
   the pref). The tab shows "VPN is reconnecting…" (error page kind `vpn`) and reloads itself when connected.
4. **Leak protection:** WebRTC `disable_non_proxied_udp` while on (the owner's Privacy choice comes back when off);
   DNS only through the tunnel (Chromium sends host names to SOCKS5); QUIC cannot use a SOCKS proxy (so it is not
   used); connections opened before the switch are closed (`CloseAllConnections`). Network prediction was already off.
5. **Keys live only in the OS keystore** (one item per location; Windows Credential Manager, macOS Keychain under
   Veyra's own item names, no prompt). The profile stores the rest of each `.conf` file. Keys are never logged,
   synced, sent to a page or shown again (only "Replace file"). They reach the engine only through its stdin pipe.
6. **Per profile; private windows follow the Default profile** (they share one context app-wide, like their other
   settings). Scope: normal windows (default), private windows, or both; private windows may use another location.
7. **Agents get nothing:** `vpn.*` is a forbidden prefix of the agent allowlist and the prefs are not in the
   settings schema.

## Alternatives considered

- **System VPN (WireGuard for Windows / NetworkExtension):** needs admin, a driver or an entitlement, changes the
  whole machine and conflicts with Tailscale. Rejected by the owner's rules (no system changes).
- **Proxy with authentication (SOCKS5 user/pass, HTTPS CONNECT with a token):** Chromium's SOCKS5 client cannot
  authenticate; an HTTP proxy would see plain-HTTP requests and needs CONNECT handling for everything. The engine's
  process check gives the same protection without either.
- **Per-request routing from a URLLoader interceptor:** CEF has no hook to re-route a request's socket; only the
  proxy settings decide the route.

## Consequences

- Only Veyra's own traffic uses the VPN; DoH settings (global, Local State) go through the proxy like any other HTTPS
  request while the VPN covers the Default profile.
- One engine per location in use (normal windows and private windows may use two). A location switch starts a new
  engine and closes existing connections (WebSockets and WebRTC calls drop once).
- Known gaps (KNOWN_GAPS): private windows of every profile follow the Default profile; extensions' own requests use
  their profile's proxy like pages. Veyra sends `network_changed` when the interface addresses change or the machine
  wakes (a 2 s check while an engine runs, `net_watch.cc`); a change that keeps the same addresses is noticed by the
  engine's keepalive only. No UDP through the engine: Chromium never uses QUIC through a SOCKS5 proxy, so HTTP/3 falls
  back to TCP while the VPN covers a window; bypassed (direct) sites may still use QUIC, outside the tunnel by design.
