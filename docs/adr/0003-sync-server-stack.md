# ADR-0003: Sync server stack

- **Status:** Accepted (2026-11-21, Q-02 / Q-03); concrete Phase 3 choices **Accepted** 2026-11-26 (addendum
  below; items marked "to confirm" wait for the owner)
- **Date:** 2026-11-21 (created and accepted) · 2026-11-26 (Phase 3 addendum, server implemented and deployed;
  round-11 addendum: accounts with username and password, profiles in one account, server 0.2.0)
- **Deciders:** developer (owner)
- **Related requirements:** SRV-001..SRV-018 (esp. SRV-003, SRV-005, SRV-014, SRV-018), PLT-009, SYNC-003, SYNC-006, SYNC-007, SYNC-020..SYNC-030, SIM-001..SIM-005
- **Related ADRs:** ADR-0004 (update feed is hosted on the same mini PC)

## Context

Veyra sync is end-to-end encrypted (Section 18.4): the server only stores ciphertext blobs with routing metadata (SRV-010) and never merges plaintext (SRV-012). It runs on the developer's mini PC in Docker (SRV-001, PLT-009: linux/amd64 + linux/arm64), at single-user scale (≥ 10 devices, SRV-005: idle RAM ≤ 100 MB). It needs a versioned HTTPS API, a push channel (WebSocket/SSE, SYNC-003), nightly consistent backups (SRV-014), automatic migrations (SRV-015), and an admin CLI not exposed on the network (SRV-007). Devices reach it from anywhere.

## Options

| Option | Pros | Cons |
|---|---|---|
| **Go + SQLite (WAL)** | Single static binary, tiny image, low idle RAM; mature stdlib HTTP/TLS; easy cross-compile to amd64/arm64; SQLite online backup API | Second language in the repo (C++ client) |
| Rust + SQLite | Memory safety, small footprint | Slower iteration; Rust already likely only for adblock (ADR-0005) |
| C++ server | One language with the client | Weak HTTP/WebSocket ecosystem; more code to maintain |
| PostgreSQL storage | Concurrency, `pg_dump` | Extra container and RAM; unnecessary at single-user scale |

Remote access: Tailscale/WireGuard tailnet vs. public reverse proxy (Caddy) with exposed ports.

## Decision

- **Language/runtime:** **Go**, single static binary, standard-library `net/http`, a maintained WebSocket library (choice recorded at Phase 3 start).
- **Storage:** **SQLite in WAL mode** on a named Docker volume (SRV-002). No PostgreSQL.
- **Wire format:** **Protocol Buffers** shared with the client from `proto/`, over HTTPS (`/v1`, SRV-011) plus a WebSocket notification stream (SSE acceptable fallback).
- **Network access:** **Tailscale/WireGuard** private network; no ports exposed to the internet (SRV-003). The server still serves HTTPS inside the tailnet (e.g., Tailscale-issued certificates). Caddy public proxy is a documented alternative only.
- **Packaging:** Docker image (multi-arch amd64/arm64) + `docker-compose.yml` in `sync-server/`.
- **Backups:** SQLite online backup API nightly, 30-day retention, optional restic copy (SRV-014).

## Consequences

- Client and server share protobuf schemas; schema evolution rules (SYNC-047) apply to both.
- The client reaches the server through Chromium's network stack (ARC-007), so Tailscale MagicDNS names and Tailscale certificates must validate with the Chrome Root Store / OS trust as Chromium sees it — to verify in Phase 3. Optional pinning (SRV-004).
- When a device is off the tailnet, sync goes offline gracefully (SYNC-040, REL-004).
- Sync simulation tests (SIM-*) run against an in-process server; for Go, either a Go test harness driving C++ clients via a test API or a C++ in-process fake implementing the same protocol — to decide at Phase 3 start (open point).
- `SRV-014` mentions `pg_dump`; with this decision only the SQLite backup path applies.
- Go toolchain and dependency monitoring added to CI (SEC-044).
- Detailed API design is written at the start of Phase 3 as an addendum to this ADR or a follow-up ADR.

## Addendum 2026-11-26: Phase 3 concrete choices

Protocol: `docs/SYNC_PROTOCOL.md` (v1). Code: `server/veyra-sync/` (the module map's `sync-server/` became
`server/veyra-sync/`, next to `server/veyra-feed/`). Schemas: `proto/veyra/sync/v1/`.

| Topic | Choice | Why |
|---|---|---|
| Go | Go 1.27 (`go.mod`), standard-library `net/http` (method + pattern routing) | no web framework needed |
| SQLite driver | `modernc.org/sqlite` (pure Go) | `CGO_ENABLED=0` static binary, trivial amd64/arm64 cross-builds, no C toolchain in the image |
| Storage settings | WAL, `synchronous=FULL`, one writer connection + read pool, `user_version` migrations (refuses a newer schema, SRV-015) | an acknowledged upload must survive power loss: clients drop their outbox entry on success |
| Protobuf | `google.golang.org/protobuf`, generated with `buf` + `protoc-gen-go`, generated code committed | ADR decision kept; the server also speaks protojson (`application/json`) for `curl` debugging and as a fallback for the C++ client |
| Notifications | **Server-Sent Events** (`GET /v1/events`), no WebSocket library | `CefURLRequest` (ARC-007) cannot open WebSockets but streams responses; SSE needs no dependency. The ADR allowed SSE |
| Concurrency model | per-record compare-and-swap (`expected_version`), per-collection sequence numbers, client-side merge by HLC | SRV-012; the server never merges or picks winners (SYNC_PROTOCOL §5) |
| Crypto | libsodium-compatible: XChaCha20-Poly1305, **HKDF-SHA256** collection keys, keyed BLAKE2b record IDs, Argon2id (moderate) recovery, Ed25519 device auth, X25519 pairing with commitment + 6-digit SAS | all available in libsodium ≥ 1.0.19 and in Go's `x/crypto`/stdlib, so the Go reference client checks the C++ client byte for byte (test vectors) |
| Pairing | code shown on the existing device (8 characters, rendezvous only) + numeric comparison (commit-then-reveal nonces) | secure against a relaying or malicious server with a short code; works desktop to desktop without a camera |
| Accounts | ~~one account per synced Veyra profile; first device via a one-time setup token~~ superseded by the round-11 addendum below (one account per install/user, register/sign in with username and password); setup tokens remain for registration mode `token` and accounts without username | SYNC-001, SRV-011 |
| Network | container on the **host network**; the server binds only `100.74.232.97:8788` and retries until the Tailscale address exists | a published Docker port on the Tailscale IP fails at boot if Docker starts before Tailscale, and Docker does not retry a failed start; host networking also gives real client addresses for rate limits |
| TLS | **HTTP inside the tailnet for now**; HTTPS with a Tailscale certificate (hot-reloaded from `/data/tls/`) once the owner enables HTTPS certificates for the tailnet (D1) | the tailnet has no certificate domains enabled (checked 2026-11-26); WireGuard already encrypts and authenticates peers; records are E2EE and auth is challenge-response, so the 1-hour bearer token is the only secret on the wire |
| Image | multi-stage: `golang:1.27-alpine` builder (`--platform=$BUILDPLATFORM`, cross-compiled per `TARGETARCH`) → `gcr.io/distroless/static-debian12:nonroot`, uid 65532, read-only root FS, all capabilities dropped; base images digest-pinned | small, non-root, linux/amd64 + linux/arm64 (PLT-009) without QEMU |
| Backups | in-process daily `VACUUM INTO` at 03:30 UTC + `integrity_check`, keep 30, `admin backup` on demand | consistent online snapshot without extra tools and without a cron entry on the host |
| Admin | `docker exec veyra-sync veyra-sync admin …` (setup-token, accounts, devices, revoke, stats, compact, backup, verify, delete-account) on the same database file | SRV-007, no admin API on the network |

Retention: tombstones 120 days (≥ 90 days offline, SYNC-048), op IDs 30 days, history-delete rules 180 days
(client side), send-tab messages 30 days.

Open point from the Consequences above, decided: the sync simulation tests (SIM-*) run the real Go server
in-process (`httptest`) against Go clients now; the C++ client's simulation will run against a subprocess of
the same binary (`veyra-sync serve` on a temporary database), so there is one server implementation only.

## Addendum 2026-11-26 (round 11): accounts, sign-in with password, profiles in one account

Owner request: register and sign in to sync, and sync profiles and passwords. Design: `docs/SYNC_ACCOUNTS_SPEC.md`,
folded into `docs/SYNC_PROTOCOL.md` §2, §3.1, §3.4, §3.7, §4, §7.0, §7.3, §7.5–§7.7, §11, §13, §14.

| Topic | Choice | Why |
|---|---|---|
| Account model | one account per Veyra install/user holding several profiles; per-profile collections `<type>_<sync id>`, account-wide `profiles` and `send_tab`; 256 collections per account (was 64) | one sign-in per device instead of one setup token per profile; 6 per-profile types × up to ~40 profiles fit |
| Registration | `POST /v1/accounts/register`, mode `VEYRA_SYNC_REGISTRATION` = `open` (default) / `token` / `closed`, 10 registrations per hour per address | the server is reachable only inside the owner's tailnet, so open registration is safe enough and needs no admin step; `token` and `closed` exist for a wider tailnet |
| Password handling | the password never leaves the device: Argon2id (moderate, same limits as recovery) → login master → wrap key (wraps the ARK in `KeyBundle.login`) and an Ed25519 auth key whose public half the server stores; sign-in = challenge signed by that key | no password or password hash on the server; the same primitives as the recovery key (reviewed, test-vectored); no SRP/OPAQUE library needed in Go or C++ |
| Enumeration | `GET /v1/login/params` serves a deterministic fake salt (HMAC-SHA256 with a 32-byte secret in the `meta` table) for unknown usernames; sign-in failures are one 401 `login_failed` after the same work (verify against a dummy key); recovery by username behaves the same | the existence of a username is not revealed by sign-in or recovery; registration necessarily reveals "taken" (rate-limited) |
| Brute force | online: 10 failed sign-ins per 15 min per username, 30 per address (in memory); offline (stolen database/backups): one Argon2id (256 MiB) per guess against `login.auth_pub` | accepted as THREAT_MODEL R19; strength rests on the password rules of the client |
| Password change | `PUT /v1/keys` accepts a changed `login` slot only with a signature by the stored login key (`login_change_sig`) or the stored recovery key (`recovery_change_sig`, forgot password), checked in the compare-and-swap transaction | a stolen bearer token alone cannot replace the password; recovery stays the last resort |
| Delete account | `DELETE /v1/account` with a login- or recovery-key signature; admin `delete-account <username or account-id>` | a stolen bearer token alone cannot delete the account |
| Schema | migration 2: `accounts.username` (unique when set) and the login slot columns | setup-token accounts migrate unchanged (NULL username) |
| Unicode | password = NFC UTF-8 (Go: `golang.org/x/text/unicode/norm`, new dependency, BSD-3; C++: ICU NFC in Chromium) | the same password typed on macOS and Windows derives the same key |

### Decisions to confirm (owner)

| # | Decision | Default taken | Alternative |
|---|---|---|---|
| D1 | Transport security inside the tailnet | plain HTTP over WireGuard (like the update feed, ADR-0004); SRV-003 asks for HTTPS | enable "HTTPS Certificates" in the Tailscale admin console, then run `server/veyra-sync/tls-renew.sh` on the mini PC (the name `thelostminipc.tail139b43.ts.net` then appears in public Certificate Transparency logs; renew every 60–90 days by hand or with a cron entry you add) |
| D2 | Collection-key KDF | HKDF-SHA256 (requirements name `crypto_kdf`/HKDF-BLAKE2b) | libsodium `crypto_kdf_derive_from_key` (BLAKE2b with salt/personal; no standard Go implementation to cross-check) |
| D3 | Push channel | SSE | WebSocket via a hidden page or a native library (would bypass ARC-007) |
| D4 | Recovery secret | generated 160-bit recovery key only (round 11 adds a user-chosen account **password** for sign-in, which is open to offline guessing by a compromised server, R19; the recovery key stays generated) | user-chosen recovery passphrase |
| D9 | Registration mode | `open` inside the tailnet | `token` (setup token per new account) or `closed` after the owner's accounts exist: set `VEYRA_SYNC_REGISTRATION` in `docker-compose.yml` |
| D5 | Device names | stored in clear on the server (shown in every device's list) | generic names on the server and the real names in an encrypted record |
| D6 | Backup copies | 30 daily snapshots on the same disk (`/mnt/data/veyra-sync/backups`) | also copy to another disk/NAS (restic), the optional part of SRV-014 |
| D7 | Server-side "versioned snapshots" (SYNC-045) | the 30 daily backups | per-record version history on the server |
| D8 | Passwords (P2) | vault key wrapped by an ARK-derived key, separate collection keys | vault key also protected by OS re-auth or its own passphrase |
