# Veyra Sync server

End-to-end encrypted sync server for Veyra (requirements Section 19, ADR-0003, protocol:
`docs/SYNC_PROTOCOL.md`). It stores ciphertext and routing metadata only; it cannot read bookmarks, history,
tabs, settings or passwords. Go + SQLite (WAL) in one static binary, in Docker on the mini PC.

## Where it runs (deployed 2026-11-26)

| What | Value |
|---|---|
| Host | mini PC, Ubuntu 24.04, LAN `192.168.100.98`, Tailscale `100.74.232.97` (`thelostminipc.tail139b43.ts.net`) |
| URL (for Veyra) | **`http://100.74.232.97:8788`** — tailnet only. HTTPS: see "TLS" below |
| Stack | `/opt/veyra-sync/` = this folder (`docker-compose.yml` + sources; the image is built there) |
| Container | `veyra-sync`, image `veyra-sync:<version>` (linux/amd64 + linux/arm64), host network, `restart: unless-stopped`, non-root (uid 65532), read-only root FS, no capabilities, 256 MB memory limit (uses ~10 MB) |
| Data | `/mnt/data/veyra-sync/` (big disk): `sync.db` (+ `-wal`, `-shm`), `backups/`, later `tls/` |
| Backups | daily 03:30 UTC → `/mnt/data/veyra-sync/backups/veyra-sync-YYYYMMDD-HHMMSS.db`, verified, newest 30 kept |
| Logs | `docker logs veyra-sync` (JSON lines: route, status, duration, bytes; no addresses, IDs, tokens or data), rotated 3 × 10 MB |
| Health | `GET /healthz` → `ok`; Docker health check runs `veyra-sync healthcheck` |

Reachability: the server binds only `100.74.232.97:8788`, so it answers on the tailnet and nowhere else (LAN
`192.168.100.98:8788` and `127.0.0.1:8788` refuse; nothing is forwarded from the internet). At boot it
waits until Tailscale has brought that address up (it retries the bind every 3 s), so the start order of the
containers does not matter.

## Everyday commands (on the mini PC)

```sh
cd /opt/veyra-sync
docker compose ps                    # status (healthy?)
docker logs --tail 50 veyra-sync
docker exec veyra-sync veyra-sync admin stats
docker exec veyra-sync veyra-sync admin accounts
docker exec veyra-sync veyra-sync admin devices [account-id]
docker exec veyra-sync veyra-sync admin revoke <device-id>         # takes effect immediately
docker exec veyra-sync veyra-sync admin setup-token [--ttl 24h]    # one token = one new account (one per synced profile)
docker exec veyra-sync veyra-sync admin delete-account <account-id>
docker exec veyra-sync veyra-sync admin compact                    # also runs every 6 h by itself
docker exec veyra-sync veyra-sync admin vacuum                     # shrink the file after deleting accounts
docker exec veyra-sync veyra-sync admin backup                     # snapshot now (verified)
docker exec veyra-sync veyra-sync admin backups                    # list snapshots
docker exec veyra-sync veyra-sync admin verify [/data/backups/<file>]
```

Setting up sync for a profile: run `admin setup-token`, enter the server URL and the token in Veyra
(Settings → Sync, once the client exists), and keep the recovery kit Veyra shows. Further devices join by
pairing with a device that is already set up (code + 6-digit check), or with the recovery key.

## Update

From the Veyra PC (in the repository):

```sh
git archive --format=tar HEAD:server/veyra-sync | ssh root@192.168.100.98 \
  'find /opt/veyra-sync -mindepth 1 -delete && tar -x -C /opt/veyra-sync'
```

Then on the mini PC: raise `VERSION`/`image` in `docker-compose.yml` (keep the previous image for rollback) and

```sh
cd /opt/veyra-sync
docker buildx build --platform linux/amd64,linux/arm64 --build-arg VERSION=<v> -t veyra-sync:<v> .
docker compose up -d
docker compose ps && docker logs --tail 5 veyra-sync
```

Database migrations run automatically at start; a server refuses to start on a database written by a newer
version (SRV-015). Rollback = put the old tag back in `docker-compose.yml` and `docker compose up -d` (only
while no migration happened; otherwise restore the backup made before the update: run `admin backup` first).

Disk: the image is ~7 MB per architecture, but Docker's build cache on the small root disk keeps the Go
module/build caches and the golang base layers: about 3.7 GB after the first deployment's builds
(2026-11-26; the root disk went from 64 to 68 GB used). `docker builder prune` frees it (it also removes the
~0.6 GB of build cache other projects left there; they are rebuilt when needed). Not pruned yet: owner's call.

## Backup and restore

- Automatic: every day at 03:30 UTC the server writes a consistent online snapshot (`VACUUM INTO`), checks
  it with `PRAGMA integrity_check` and deletes all but the newest 30 (SRV-014). Failures are logged as
  `"daily backup failed"` (level ERROR).
- Optional off-disk copy (decision D6, not set up): copy `/mnt/data/veyra-sync/backups/` to another disk or NAS
  (e.g. restic). The files hold only ciphertext and metadata.
- **Restore** (tested 2026-11-26 with a copy, see below):

  ```sh
  cd /opt/veyra-sync
  docker exec veyra-sync veyra-sync admin verify /data/backups/veyra-sync-<time>.db   # check the snapshot
  docker compose stop
  mkdir -p /mnt/data/veyra-sync/replaced-$(date +%s)
  mv /mnt/data/veyra-sync/sync.db* /mnt/data/veyra-sync/replaced-*/                  # keep the old one
  cp /mnt/data/veyra-sync/backups/veyra-sync-<time>.db /mnt/data/veyra-sync/sync.db
  chown 65532:65532 /mnt/data/veyra-sync/sync.db && chmod 600 /mnt/data/veyra-sync/sync.db
  docker compose up -d && docker exec veyra-sync veyra-sync admin accounts
  ```

  Clients notice that the server went back in time (lower sequence numbers, SYNC-028), warn, and upload what
  the restored copy lacks. Devices enrolled after the snapshot must pair again.
- Restore drill done on 2026-11-26: snapshot → copy → `admin verify` and `admin accounts` in a throwaway
  container on the copy showed the same accounts, devices and record counts as the live database. The unit
  test `TestBackupVerifyRotate` does the same on every run.

## TLS (decision D1)

Today the server speaks plain HTTP inside the tailnet: WireGuard encrypts and authenticates every packet
between devices, records are end-to-end encrypted, and authentication is a signature challenge, so only the
1-hour access token travels in the tunnel. Requirement SRV-003 asks for HTTPS too. To switch:

1. Tailscale admin console → DNS → enable **HTTPS Certificates** (the name `thelostminipc.tail139b43.ts.net`
   then appears in public Certificate Transparency logs).
2. On the mini PC: `sh /opt/veyra-sync/tls-renew.sh` (fetches the certificate through the `tailscale`
   container into `/mnt/data/veyra-sync/tls/`), then `docker compose restart`.
3. In Veyra use `https://thelostminipc.tail139b43.ts.net:8788` (the certificate is publicly trusted, so
   Chromium accepts it; TLS 1.3 only).
4. Renew monthly: run `tls-renew.sh` again; the server picks up the new certificate without a restart.

## Tested (2026-11-26, from the Windows PC over Tailscale, direct WireGuard path ~2 ms)

- `veyra-sync-client smoke` against the deployed server: PASS — setup-token enrollment (Argon2id moderate),
  pairing with matching SAS, 200 encrypted records up and down, SSE notification + pull median 5 ms,
  conflict merged by HLC, tombstone, revocation refused at once (`device_revoked`), recovery-key enrollment
  decrypting everything. (Runs while the PC was busy with other builds took up to ~300 ms per step.)
- `veyra-sync-client load --n 110000` (SYNC-005 scale: 10,000 bookmarks + 100,000 history): upload of
  110,000 encrypted records (33 MB) in batches of 500 in 17.2 s, download + decryption by a second device in
  1.8 s; server memory 21 MB under load, ~10 MB idle (SRV-005: ≤ 100 MB). Server-side batch time ≤ 8 ms.
- Reachability: answers on `100.74.232.97:8788`; `192.168.100.98:8788` (LAN) and `127.0.0.1:8788` refuse
  or time out; the socket is bound to the Tailscale address only (`ss -ltn`), so nothing reaches it from the
  internet.
- `go test ./...` on Windows and in `golang:1.27.4-alpine` on the mini PC; test vectors cross-checked with
  libsodium (`verify_libsodium.py`, 34 checks).

## Development

```sh
cd server/veyra-sync
go test ./...                       # unit + integration tests (real server on a loopback port)
go run ./cmd/veyra-sync-client smoke --server http://100.74.232.97:8788 --setup-token <token>
buf generate                        # after editing proto/veyra/sync/v1/*.proto (buf + protoc-gen-go)
go test ./synccrypto -run TestVectors -update   # only for an intentional protocol change
python3 synccrypto/testdata/verify_libsodium.py synccrypto/testdata/vectors.json   # libsodium cross-check
```

Layout: `cmd/veyra-sync` (server + admin CLI), `internal/store` (SQLite schema, migrations, CAS writes,
compaction, backups), `internal/server` (HTTP API, auth, pairing, SSE, rate limits), `syncpb` (generated
protobuf), `synccrypto` (reference client crypto + test vectors), `syncclient` (reference client),
`cmd/veyra-sync-client` (smoke test), `integration` (end-to-end tests).

Dependencies (B7 in `docs/NETWORK_ENDPOINTS.md`): `modernc.org/sqlite` (pure-Go SQLite, BSD-3),
`google.golang.org/protobuf` (BSD-3), `golang.org/x/crypto` (BSD-3), `github.com/klauspost/compress` (zstd,
reference client only, BSD-3/MIT), pinned in `go.sum`. Base images (B8): `golang:1.27.4-alpine3.24` and
`gcr.io/distroless/static-debian12:nonroot`, pinned by digest in the `Dockerfile`.
