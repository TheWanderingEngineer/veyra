# VPN engine (`veyra-vpn`): control protocol

The browser-only VPN (spec: the VPN ADR; browser side and UI: `docs/bridge/vpn.md`) runs WireGuard in a separate
program, **`veyra-vpn`**: a userspace WireGuard client with its own TCP/IP stack that offers a **SOCKS5 proxy on
`127.0.0.1:<random port>`** to the Veyra process that started it. Nothing else on the machine changes: no driver, no
virtual network adapter, no routes, no admin rights, no registry. Source: `app/vpn_engine/` (Rust).

| | Windows | macOS |
|---|---|---|
| Engine | `veyra-vpn.exe` next to `veyra.exe` | `Veyra.app/Contents/MacOS/veyra-vpn` (signed with the bundle) |
| Test peer + benchmark (test builds only) | `veyra-vpn-testpeer.exe` next to `veyra.exe` | `<build>/app/Release/veyra-vpn-testpeer` (outside the bundle) |

## Starting and stopping

- The browser starts the engine **directly** (it must be the engine's parent: see Security) with stdin and stdout
  as pipes; stderr may go to a log or nowhere (the engine prints nothing there in normal operation).
  Windows: `CreateProcess` with `CREATE_NO_WINDOW` (the engine is a console program), the pipe handles passed
  through `PROC_THREAD_ATTRIBUTE_HANDLE_LIST` so no other child inherits them. macOS: `posix_spawn` with the pipes
  on fds 0/1 and `POSIX_SPAWN_CLOEXEC_DEFAULT`.
- **One engine per active location set** (for example one for normal windows, one for private windows with their own
  location). An engine serves one tunnel at a time; `up` again switches location on the same proxy port.
- The engine **exits when stdin closes** (the browser closed it, quit or crashed): within milliseconds, every
  connection dropped. It also exits when its parent process ends (Windows: it waits on a handle of the parent;
  macOS: it watches its parent PID), so an engine can never outlive Veyra. Restart with backoff if it dies while
  wanted (crash, killed): until the new one is `ready`, the proxy port refuses connections, which is the kill switch.
- `veyra-vpn --version` prints `veyra-vpn <version>` and exits; any other argument is an error (exit code 2).

## Messages

One JSON object per line, UTF-8, `\n`-terminated, both ways. Lines longer than 64 KiB are refused. Commands may carry
an `id` (number or string); replies to that command echo it. **Ignore unknown events and unknown fields** (the
engine may add some); the engine rejects unknown commands and unknown `config` fields.

### Commands (browser -> engine, stdin)

| Command | Meaning | Replies |
|---|---|---|
| `{"cmd":"up","id":1,"config":{...}}` | Bring the tunnel up (or switch: the old tunnel and its connections close first). | `ready` or `error` (same `id`), then `handshake` |
| `{"cmd":"down","id":2}` | Tunnel off, proxy port closed. The engine stays alive for another `up`. | `down` with `reason:"requested"` |
| `{"cmd":"stats","id":3,"on":true}` | `true`: a `stats` event now and every 2 s; `false`: stop; no `on`: one event now. | `stats` |
| `{"cmd":"network_changed","id":4}` | The OS network changed or the machine woke: new UDP socket, endpoint looked up again, handshake now. Existing connections survive when the peer is reachable again (WireGuard roaming). | `pong` |
| `{"cmd":"ping","id":5}` | Liveness. | `pong` |

`config` (keys are standard base64, 44 characters, exactly as in a WireGuard `.conf`):

```json
{
  "private_key": "<[Interface] PrivateKey>",
  "address": ["10.64.12.34/32", "fc00:bbbb:bbbb:bb01::1:c21/128"],
  "dns": ["10.64.0.1"],
  "mtu": 1420,
  "peer": {
    "public_key": "<[Peer] PublicKey>",
    "preshared_key": "<[Peer] PresharedKey, optional>",
    "endpoint": "185.65.135.1:51820",
    "allowed_ips": ["0.0.0.0/0", "::/0"],
    "keepalive": 25
  }
}
```

- `address`: the tunnel addresses; the first IPv4 and the first IPv6 are used. **No IPv6 address = no IPv6 at all**
  (v6 destinations are refused, AAAA is never asked), so nothing can escape over v6.
- `dns`: required; only servers of a family the tunnel has and inside `allowed_ips` count (names in the `DNS =`
  line, i.e. search domains, are skipped). If none is left the config is refused (`bad_config`): the engine never
  resolves names outside the tunnel.
- `endpoint`: `ip:port`, `[v6]:port` or `host:port`. A host name is looked up with the system resolver when the
  tunnel starts and on `network_changed` (the only lookup the engine ever makes outside the tunnel).
- `allowed_ips`: what may go through the tunnel. Destinations outside it are refused (never sent directly).
  Decrypted packets whose source is outside it are dropped.
- `keepalive`: WireGuard `PersistentKeepalive`, clamped to 10..3600. Missing or 0: none, so an idle tunnel sends
  nothing (no radio wake-ups). A dead server is noticed from use instead: when requests get no answer at all from
  the server for 5 s the engine starts a handshake, and `down` follows about 10 s after the first unanswered request.
- `mtu`: 1280..1500, default 1420.

### Events (engine -> browser, stdout)

| Event | When |
|---|---|
| `{"ev":"hello","version":"0.1.0","protocol":1}` | First line after start. |
| `{"ev":"ready","id":1,"socks":"127.0.0.1:53211"}` | The proxy listens (typically < 20 ms after `up`). Point the profile's proxy at `socks5://<socks>` **now**: requests wait for the first handshake by themselves, and nothing ever leaves outside the tunnel. The port stays the same for the engine's life across `up` (location switches) until `down`. |
| `{"ev":"handshake","rtt_ms":21,"first":true}` | A WireGuard handshake completed: the tunnel is up. `first` only for the first one after `up`; later ones come with rekeying (about every 2 min) and after an outage (then the state is back to up). `rtt_ms` = handshake round trip (latency to the server; may be `null`). |
| `{"ev":"down","reason":"no_handshake"}` | The tunnel is down: a handshake has been outstanding for 10 s, or requests got no answer at all from the server for 10 s (server unreachable or gone, network gone, keys refused). An idle tunnel is only checked when it is used. While down, **SOCKS requests fail at once** (reply 1, general failure): show "VPN is reconnecting…". The engine keeps retrying (every 5 s for a minute, then every 15 s) and sends `handshake` when it is back. |
| `{"ev":"down","id":2,"reason":"requested"}` | Reply to `down`. |
| `{"ev":"stats","state":"up","rx":123,"tx":456,"last_handshake_s":12,"rtt_ms":21,"conns":7,"connects":40,"connect_failures":1,"dns_queries":55,"rejected_clients":0}` | `state`: `off`, `connecting` (before the first handshake), `up`, `down`. `rx`/`tx`: bytes through the tunnel (inner packets). |
| `{"ev":"error","id":1,"code":"bad_config","message":"..."}` | `code`: `bad_command`, `bad_config`, `endpoint` (host name lookup failed), `socket`, `listen`, `peer_check_unavailable`. After a failed `up` there is no tunnel; an existing proxy port stays open and refuses everything (kill switch) until the next `up` or `down`. Messages never contain key material or other config values. |
| `{"ev":"client_rejected","reason":"...","count":3}` | A local program that is not this Veyra tried the proxy and was refused (at most one event per 10 s; `count` is the total). Log it; nothing to show. |
| `{"ev":"pong","id":5}` | Reply to `ping` / `network_changed`. |

## The proxy

- SOCKS5 (RFC 1928), **CONNECT only, no authentication** (Chromium's SOCKS5 client offers nothing else). BIND and
  UDP ASSOCIATE get reply 7. Chromium sends host names (remote resolution): the engine resolves them **inside the
  tunnel** with the config's DNS servers (A, plus AAAA when the tunnel has IPv6; IPv4 tried first; TTL respected,
  10 s..5 min; NXDOMAIN cached 15 s). `localhost` and `*.localhost` are never resolved.
- Replies: 0 success; 1 general failure (tunnel down, no tunnel); 2 not allowed (loopback, unspecified, multicast,
  v6 without a v6 address, outside `allowed_ips`); 4 host unreachable (no such name, connect timeout 10 s per
  address, up to 3 addresses); 5 connection refused (RST from the destination).
- WebRTC: Chromium proxies WebRTC only over TCP (TURN/TCP) through a SOCKS proxy; with
  `disable_non_proxied_udp` nothing else leaves. QUIC never goes through a SOCKS5 proxy in Chromium.
- Bypasses (localhost, LAN, Tailscale, the owner's own sites) are the browser's job (proxy bypass list); the engine
  itself has no "direct" path at all.
- Up to 2048 simultaneous connections per engine.

## Security: only Veyra may use the proxy

Chromium's SOCKS5 client cannot authenticate, so a per-launch secret cannot be presented by the browser's own
network stack. The engine therefore identifies **the process at the other end of every accepted connection** before
answering a single byte, and closes the connection unless that process is:

- the engine's parent (the Veyra browser process that started it and owns the control pipe), or
- a direct child of that parent running Veyra's executable: Windows, the same `veyra.exe` path as the parent
  (Chromium's network service is a `veyra.exe` utility process); macOS, an executable inside the parent's
  `Veyra.app` bundle (the "Veyra Helper" processes).

How: Windows `GetExtendedTcpTable(TCP_TABLE_OWNER_PID_CONNECTIONS)` maps the client's address and port to a PID; the
parent PID comes from a process snapshot, the image path from `QueryFullProcessImageNameW`, and the child must have
been created after the parent. The engine keeps a handle to its parent open, so the parent's PID cannot be reused
while the engine runs. macOS: the candidates are the parent and `proc_listchildpids(parent)`;
`proc_pidinfo(PROC_PIDLISTFDS)` + `proc_pidfdinfo(PROC_PIDFDSOCKETINFO)` find which of them holds the socket, and
`proc_pidpath` / `PROC_PIDTBSDINFO` give its path, parent and start time. Results are cached per process instance
(PID + start time). This shuts out other programs of the same user, other users, and other Veyra instances (another
profile's engine serves only its own browser process). It cannot stop code that already runs inside Veyra or with
debug rights over it (that code could read the keys anyway).

Also: the listener binds `127.0.0.1` only, with `SO_EXCLUSIVEADDRUSE` on Windows (no other socket can bind the same
port); the UDP socket is connected to the endpoint (the OS drops datagrams from anyone else, and WireGuard
authenticates every packet). Keys travel only over the pipe, are decoded into memory that is wiped when dropped, and
are never logged or echoed (errors name fields, never values). The engine makes no other outbound connections.

## Performance (local test tunnel, test peer on the same machine)

Measured with `veyra-vpn-testpeer bench --engine <veyra-vpn> --seconds 5 --streams 1|4` (release builds, test peer and
engine on the same machine, so both share the CPU):

| | M2 MacBook Air (8 GB, macOS 26.5) | Windows 11 PC (other builds running, CPU at 100 %) |
|---|---|---|
| Download, 1 stream / 4 streams | 1700 / 1720 Mbit/s | 300-840 / 260-800 Mbit/s |
| Upload, 1 stream / 4 streams | 2770 / 2760 Mbit/s | 130-560 / 90-560 Mbit/s |
| `up` -> `ready` | < 1 ms | 60-200 ms (process start included) |
| Handshake after `ready` (local) | 1-2 ms | 60-230 ms |
| First request through the tunnel / by name | 0.7 / 0.6 ms | 2-4 / 1.5-2 ms |
| Exit after stdin closes | 12-15 ms | 10-145 ms |

The engine runs on one thread (smoltcp + BoringTun, ChaCha20-Poly1305 from `ring` with SIMD); the proxy
reads and writes straight into the TCP stack's buffers (no extra copy). Per-connection receive window 1 MiB.

## Testing

- `cargo test --release --features test-peer` in `app/vpn_engine` (ctest `vpn_engine_cargo_tests` in test builds):
  unit tests (config, DNS wire format, SOCKS5, protocol) and the real engine against the test peer: pages, DNS in the
  tunnel, forwarding, refusals, 20 MB download, 5 MB echo, kill switch + recovery, location switch, bad configs,
  foreign processes refused.
- `veyra-vpn-testpeer bench --engine <path> [--seconds 5] [--streams 4] [--json]` (ctest `vpn_engine_bench_smoke`).
- e2e (browser side): `veyra-vpn-testpeer serve [--listen 127.0.0.1:0] [--forward loopback|real|none] [--v6]
  [--conf-out <file.conf>]` prints one line `{"ev":"listening","endpoint":"127.0.0.1:P","client_config":{...},
  "conf":"[Interface]..."}` (import `conf` or send `client_config` to the engine), then `peer_handshake`,
  `conn` (`dst`, `src`) and `dns` (`name`) events. stdin `{"cmd":"pause"}` drops all tunnel traffic (kill-switch
  test without killing anything), `{"cmd":"resume"}`, `{"cmd":"quit"}` (EOF quits too). Its tunnel side:
  - `10.77.0.1` (+ `fd77::1` with `--v6`): HTTP on 80 (`/` page with the client's tunnel address in `<p id=ip>`,
    `/ip` -> `{"ip":"10.77.0.2",...}`, `/dns-log`, `/bytes?n=N`), echo 7, discard 9, chargen 19; DNS on 53:
    `*.vpn.test` -> 10.77.0.1, `*.nx.vpn.test` -> NXDOMAIN.
  - other destinations, `--forward loopback` (default): to `127.0.0.1:<same port>` on this machine, other names
    resolve to `198.18.x.y`. So an e2e serves a page on `127.0.0.1:P` and opens `http://site.example:P/` or
    `http://203.0.113.9:P/`: it loads only through the tunnel. `--forward real`: the real destination via this
    machine's network (names resolved by the system): a mini VPN exit for manual tests with live sites.
    `--forward none`: refused.
  - The client's tunnel address is `10.77.0.2` (`fd77::2`): what "the public IP" looks like to the test peer.
