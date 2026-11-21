# ADR-0003: Sync server stack

- **Status:** Accepted (2026-11-21, Q-02 / Q-03)
- **Date:** 2026-11-21 (created and accepted)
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
