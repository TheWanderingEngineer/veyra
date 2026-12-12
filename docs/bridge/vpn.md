# VPN: bridge commands (`vpn.*`)

Veyra's own VPN (VPN-001..VPN-012, ADR-0015): WireGuard locations imported from `.conf` files, used only by Veyra.
Browser side: `app/features/vpn/` (feature "vpn"); engine: `veyra-vpn` (`docs/bridge/vpn_engine.md`); UI:
`ui/src/pages/settings/VpnSection.svelte` (veyra://settings/#vpn), `ui/src/components/vpn/` (the address field's badge
and its popover), `ui/src/lib/vpn/` (model, countries, locally drawn flags), the error page's `vpn` kind.

**Who may call:** the sidebar (`ui`) and veyra://settings/ (`settings`): every command. veyra://error/ (`error`):
`vpn.status` and `vpn.reconnect` only (the kill switch page). Nothing else, and **never agents**: the agent
allowlist forbids the `vpn.` prefix (`app/features/agent/core/allowlist.cc`). The prefs (`vpn.*`) are not in the
settings schema, so `settings.set` cannot change them either.

## How it works (short)

- Each profile has its own locations, choice and on/off (prefs `vpn.enabled`, `vpn.scope`, `vpn.location`,
  `vpn.privateLocation`, `vpn.bypass`, `vpn.locations`). Locations hold everything of a `.conf` file **except the
  keys**: the private key and the optional preshared key are one OS keystore item per location
  (`vpn.<profile folder>.<id>`, 32 + 0/32 bytes; Windows Credential Manager, macOS Keychain). They are never logged,
  synced, sent to a page or shown again; to change them, `vpn.replace` the file.
- On: one engine per location in use, started by the browser process; its SOCKS5 port goes into the profile's
  `proxy` pref (`fixed_servers`, `socks5://127.0.0.1:<port>`, the bypass list; no DIRECT fallback). Until the
  engine listens (and after it dies) the proxy is a local "refuser" port that closes every connection, and a request
  gate fails the covered tabs' requests that are not bypassed: pages get Veyra's "VPN is reconnecting…" page, never
  a direct connection.
- WebRTC: `webrtc.ip_handling_policy = disable_non_proxied_udp` while on (the Privacy setting is put back when off).
  DNS is resolved by the engine inside the tunnel (SOCKS5 with host names). QUIC never goes through a SOCKS proxy.
- Always direct (the bypass list): `localhost`, `*.localhost`, 127.0.0.0/8, ::1, the private ranges (10/8,
  172.16/12, 192.168/16), link-local (169.254/16, fe80::/10), fc00::/7, Tailscale (100.64.0.0/10, `*.ts.net`),
  `*.local`, `*.home.arpa`, plain host names (`<local>`), plus the owner's own entries (`vpn.setBypass`).
- Scope: `normal` (default), `private`, `all`. Private windows share one in-memory context in the whole app, so
  they follow the **Default profile's** VPN (its `scope` and `privateLocation`); other profiles' private windows too.
- Veyra's own background requests (sync, updates, filter lists, translation files) use the Default profile's
  context: they follow its normal-window choice, bypasses included (the sync/update server is on Tailscale).

## Objects

`Target` (what one kind of window uses):

```json
{ "on": true, "state": "connected", "location": "0123456789abcdef", "name": "Stockholm 001", "country": "SE",
  "city": "Stockholm", "rtt": 23, "rx": 123456, "tx": 4567, "since": 1797090000000, "error": "" }
```

`state`: `off`, `connecting` (engine starting or waiting for the first handshake), `connected`, `reconnecting`
(tunnel down or engine restarting; pages wait), `failed` (needs the owner: missing engine, missing or refused keys;
`error` says what). `on` is false when the VPN is off or the scope leaves these windows out.

`Location`:

```json
{ "id": "0123456789abcdef", "name": "Stockholm 001", "country": "SE", "city": "Stockholm", "favorite": false,
  "created": 1797090000000, "lastUsed": 1797090000000, "rtt": 23, "host": "185.65.134.66", "port": 51820,
  "addresses": ["10.64.1.2/32"], "dns": ["10.64.0.1"], "ipv6": false, "presharedKey": true }
```

## Commands

| Command | Args | Reply |
|---|---|---|
| `vpn.status` | – | `{enabled, scope, available, defaultProfile, count, normal: Target, private: Target, here}`; `here` = `"normal"` or `"private"` (the caller's window). Test builds add `debug` (the contexts' real proxy and WebRTC prefs, engine pids and ports, `rejected_<id>`: local programs the engine refused). |
| `vpn.list` | – | `{locations: [Location], location, privateLocation, scope, enabled, bypass: [..], builtinBypass: [..], defaultProfile}` |
| `vpn.import` | `{files: [{name, text}]}` (1..50; text ≤ 64 KB; zips are opened by the page) | `{added, results: [{file, ok, error?, location?, ignored?}]}`. Country and city come from the file name (Mullvad `se-sto-wg-001`, Proton `NL-FREE#12` / Secure Core `IS-DE#1`, IVPN `nl1`, AirVPN `AirVPN_Germany_UDP-…`, Windscribe `Windscribe-Amsterdam-…`), else from `# Country:` / `# City:` / `# Name:` comments, else the endpoint's host name; else `country` is `""` and the owner picks. Duplicates (same peer, addresses and endpoint) are refused. The first import also becomes `location`. `ignored`: keys of the file Veyra reads past (`PostUp`, `Table`, ...). |
| `vpn.replace` | `{id, text}` | the updated `Location` (new keys in the keystore; name, country, city, favorite kept; a running tunnel restarts) |
| `vpn.update` | `{id, name?, country?, city?, favorite?}` | the `Location` (`country`: two letters or `""`; a new country clears the city) |
| `vpn.remove` | `{id}` | the new `vpn.list` reply; the keystore item is deleted. The location in use is replaced by another of its country (else the first; with none left the VPN turns off). |
| `vpn.set` | `{enabled?, location?, privateLocation?, scope?}` | `vpn.status`. `enabled:true` without locations: 409. On without a chosen location picks a favorite, else the last used. |
| `vpn.setBypass` | `{entries: [..]}` (the whole list; ≤ 50) | `{entries, rejected: [{entry, error}]}`. Entries: `example.com`, `*.example.com` (`.example.com`), an IP, `[v6]`, a CIDR. |
| `vpn.watch` | – | `{ok:true}`; asks the engines for `vpn.stats` every 2 s for the next 12 s (call every ~10 s while a page shows the numbers). |
| `vpn.reconnect` | – | `vpn.status`; restarts the engines that are not connected (backoff reset). |
| `vpn.testNetworkChanged` | – | **Test builds only** (`VEYRA_TEST_HOOKS`): `{ok:true}` after sending `network_changed` to every running engine, the path `net_watch.cc` takes when the interface addresses change or the machine wakes. |

Errors: 400 (bad arguments), 404 (unknown location), 409, 422 (`vpn.replace`: the file's problem, in plain words),
500 (keystore), 503 (the profile closed meanwhile).

## Events

| Event | Data |
|---|---|
| `vpn.changed` | the `vpn.status` object (without `here`: a window picks `normal` or `private` itself). On every state, choice or location change; sent to every window of the profile (and of other profiles when the Default profile's private-window state changes). |
| `vpn.stats` | `{location, rx, tx}` while watched. |

## Error page

When a covered tab's load fails with a proxy error while its tunnel is not connected, the browser shows
`veyra://error/?kind=vpn&…` (`app/core/veyra_window_errors.cc` asks the feature: `BrowserUiState("killswitch
<normal|private> <net error>")`). The page reads `vpn.status`, listens for `vpn.changed`, and loads the address again
by itself once its target is connected (or the VPN is off for it). `failed` shows the reason.

## Test builds

`--veyra-vpn-engine-test=<path>` starts that program as the engine (e.g. `tests/vpn/stub_engine.rs`, a plain local
SOCKS5 speaking the protocol). e2e: `tests/vpn/`.
