# Veyra Sync server

End-to-end encrypted sync server for Veyra (requirements Section 19, ADR-0003, protocol:
`docs/SYNC_PROTOCOL.md`). It stores ciphertext and routing metadata only; it cannot read bookmarks, history,
tabs, settings or passwords. Go + SQLite (WAL) in one static binary, in Docker on the mini PC.

## Where it runs (deployed 2026-11-26; 0.2.0 with accounts the same day)

| What | Value |
|---|---|
| Host | mini PC, Ubuntu 24.04, LAN `192.168.100.98`, Tailscale `100.74.232.97` (`thelostminipc.tail139b43.ts.net`) |
| URL (for Veyra) | **`http://100.74.232.97:8788`** — tailnet only. HTTPS: see "TLS" below |
| Stack | `/opt/veyra/sync/` = this folder (`docker-compose.yml` + sources; the image is built there) |
| Container | `veyra-sync`, image `veyra-sync:0.2.1` (linux/amd64 + linux/arm64; `0.2.0` and `0.1.3` kept for rollback), host network, `restart: unless-stopped`, non-root (uid 65532), read-only root FS, no capabilities, 256 MB memory limit (uses ~10 MB) |
| Accounts | register with username + password from Veyra (`VEYRA_SYNC_REGISTRATION: open` in `docker-compose.yml`; `token` = needs `admin setup-token`, `closed` = no new accounts). Database schema 2 |
| Data | `/mnt/data/veyra/sync/` (big disk): `sync.db` (+ `-wal`, `-shm`), `backups/`, later `tls/` |
| Backups | daily 03:30 UTC → `/mnt/data/veyra/sync/backups/veyra-sync-YYYYMMDD-HHMMSS.db`, verified, newest 30 kept |
| Logs | `docker logs veyra-sync` (JSON lines: route, status, duration, bytes; no addresses, IDs, tokens or data), rotated 3 × 10 MB |
| Health | `GET /healthz` → `ok`; Docker health check runs `veyra-sync healthcheck` |

Reachability: the server binds only `100.74.232.97:8788`, so it answers on the tailnet and nowhere else (LAN
`192.168.100.98:8788` and `127.0.0.1:8788` refuse; nothing is forwarded from the internet). At boot it
waits until Tailscale has brought that address up (it retries the bind every 3 s), so the start order of the
containers does not matter.

## Everyday commands (on the mini PC)

```sh
cd /opt/veyra/sync
docker compose ps                    # status (healthy?)
docker logs --tail 50 veyra-sync
docker exec veyra-sync veyra-sync admin stats
docker exec veyra-sync veyra-sync admin accounts                   # account ID, username, created, devices, records, bytes
docker exec veyra-sync veyra-sync admin devices [account-id]
docker exec veyra-sync veyra-sync admin revoke <device-id>         # takes effect immediately
docker exec veyra-sync veyra-sync admin setup-token [--ttl 24h]    # one token = one new account (mode "token", or without username)
docker exec veyra-sync veyra-sync admin delete-account <username|account-id>   # also frees the username
docker exec veyra-sync veyra-sync admin compact                    # also runs every 6 h by itself
docker exec veyra-sync veyra-sync admin vacuum                     # shrink the file after deleting accounts
docker exec veyra-sync veyra-sync admin backup                     # snapshot now (verified)
docker exec veyra-sync veyra-sync admin backups                    # list snapshots
docker exec veyra-sync veyra-sync admin verify [/data/backups/<file>]
```

Setting up sync (round 11): in Veyra, Settings → Sync → **Create account** with the server URL, a username
and a password, and keep the recovery kit Veyra shows. Other devices **sign in** with username and password,
or pair with a device that is already set up (code + 6-digit check), or use the recovery key ("forgot
password"). One account holds all synced profiles. Nothing to do on the server, unless registration is set
to `token` (then run `admin setup-token` first) or `closed`. The server never sees the password: it stores
the username and a public key derived from the password (`docs/SYNC_PROTOCOL.md` §7.0, §7.5, §14).

Forgotten password **and** lost recovery key: the data on the server cannot be decrypted by anyone; delete
the account (`admin delete-account <username>`) and create it again from a device that still has the data.

## Update

From the Veyra PC (in the repository):

```sh
git archive --format=tar HEAD:server/veyra-sync | ssh root@192.168.100.98 \
  'find /opt/veyra/sync -mindepth 1 -delete && tar -x -C /opt/veyra/sync'
```

Then on the mini PC: raise `VERSION`/`image` in `docker-compose.yml` (keep the previous image for rollback) and

```sh
cd /opt/veyra/sync
docker buildx build --platform linux/amd64,linux/arm64 --build-arg VERSION=<v> -t veyra-sync:<v> .
docker compose up -d
docker compose ps && docker logs --tail 5 veyra-sync
```

Database migrations run automatically at start; a server refuses to start on a database written by a newer
version (SRV-015). Rollback = put the old tag back in `docker-compose.yml` and `docker compose up -d` (only
while no migration happened; otherwise restore the backup made before the update: run `admin backup` first).
0.2.0 migrated the database to schema 2 (usernames, password slots): rolling back to 0.1.x needs the
snapshot `/mnt/data/veyra/sync/backups/veyra-sync-20261126-050831.db` taken just before the update (it
held no accounts).

Deployment of 0.2.0 (2026-11-26), as done: `admin backup` → `git archive … | ssh … tar -x` (above) → `docker
buildx build --platform linux/amd64,linux/arm64 --build-arg VERSION=0.2.0 -t veyra-sync:0.2.0 .` → a throwaway
container of the new image on a copy of the snapshot (`--network host`, `VEYRA_SYNC_LISTEN=127.0.0.1:8799`,
read-only) with `veyra-sync-client accounts` against it (migration 1→2 on the copy, PASS) → `docker compose up
-d` → `/healthz`, `admin stats` (schema 2, same server ID) → `veyra-sync-client accounts` and `smoke` against
`http://100.74.232.97:8788` (both PASS; throwaway accounts deleted, `admin accounts` empty afterwards).

Disk: the image is ~7 MB per architecture, but Docker's build cache on the small root disk keeps the Go
module/build caches and the golang base layers: about 3.7 GB after the first deployment's builds
(2026-11-26; the root disk went from 64 to 68 GB used). `docker builder prune` frees it (it also removes the
~0.6 GB of build cache other projects left there; they are rebuilt when needed). Not pruned yet: owner's call.
After the 0.2.0 work (buf, `x/text`, test stages) the build cache is 6.0 GB and the root disk 69 of 98 GB
(2026-11-26).

## Backup and restore

- Automatic: every day at 03:30 UTC the server writes a consistent online snapshot (`VACUUM INTO`), checks
  it with `PRAGMA integrity_check` and deletes all but the newest 30 (SRV-014). Failures are logged as
  `"daily backup failed"` (level ERROR).
- Optional off-disk copy (decision D6, not set up): copy `/mnt/data/veyra/sync/backups/` to another disk or NAS
  (e.g. restic). The files hold only ciphertext and metadata.
- **Restore** (tested 2026-11-26 with a copy, see below):

  ```sh
  cd /opt/veyra/sync
  docker exec veyra-sync veyra-sync admin verify /data/backups/veyra-sync-<time>.db   # check the snapshot
  docker compose stop
  mkdir -p /mnt/data/veyra/sync/replaced-$(date +%s)
  mv /mnt/data/veyra/sync/sync.db* /mnt/data/veyra/sync/replaced-*/                  # keep the old one
  cp /mnt/data/veyra/sync/backups/veyra-sync-<time>.db /mnt/data/veyra/sync/sync.db
  chown 65532:65532 /mnt/data/veyra/sync/sync.db && chmod 600 /mnt/data/veyra/sync/sync.db
  docker compose up -d && docker exec veyra-sync veyra-sync admin accounts
  ```

  Clients notice that the server went back in time (lower sequence numbers, SYNC-028), warn, and upload what
  the restored copy lacks. Devices enrolled after the snapshot must pair again.
- Restore drill done on 2026-11-26: snapshot → copy → `admin verify` and `admin accounts` in a throwaway
  container on the copy showed the same accounts, devices and record counts as the live database. The unit
  test `TestBackupVerifyRotate` does the same on every run.

## Vault and Stash (0.3.0)

Veyra Vault (the account's end-to-end encrypted file store: files, notes, links, folders, trash, versions) and
Veyra Stash (a temporary hand-off between the owner's devices, items deleted by the server after the account's
lifetime, default 24 h) are served by this same server under `/v1/vault/*` and `/v1/stash/*`, with the same
accounts, device tokens and rate limits as Sync. Contract: `docs/VAULT_SPEC.md`; decision: ADR-0013. The
server stores ciphertext only (names, tags, notes, link URLs and file bytes are sealed on the devices).
`GET /v1/info` lists `features: ["vault"]` when the Vault is on.

| What | Where |
|---|---|
| Metadata | `/mnt/data/veyra/vault/vault.db` (its own SQLite file, WAL, `synchronous=FULL`; schema 1; never edit) |
| Files | `/mnt/data/veyra/vault/content/<aa>/<bb>/<32 hex>` (Vault), `/mnt/data/veyra/stash/content/…` (Stash): encrypted, immutable |
| Unfinished uploads | `…/uploads/<32 hex>.part` (preallocated; removed after 48 h idle), `vault/uploads/<hex>.reloc` while a Stash file moves to the Vault |
| Backups | daily 03:40 UTC `vault/backups/vault-YYYYMMDD-HHMMSS.db` (verified, newest 30) — **vault.db only**: the content files are not copied anywhere (owner decision D-2) |
| Folder ownership | both folders `65532:65532`, mode `700` (one-time step at the first deploy, below) |

Configuration (`docker-compose.yml`):

| Variable | Default | Meaning |
|---|---|---|
| `VEYRA_VAULT` | `on` | `off` = Vault routes answer 503 `vault_unavailable` (Sync unchanged). Missing or unwritable folders also give 503 (logged as `vault unavailable`), never a failed start |
| `VEYRA_VAULT_DIR`, `VEYRA_STASH_DIR` | `/vault`, `/stash` | the two bind mounts |
| `VEYRA_VAULT_RESERVE` | max(50 GiB, 5 % of the disk) | free disk space the Vault never uses (compose sets `50GiB`: other projects share `/mnt/data`) |
| `VEYRA_VAULT_ACCOUNT_QUOTA` | `0` | default per-account limit (`0` = none); per account: `admin vault quota` |
| `VEYRA_VAULT_MAX_FILE` | `64GiB` | largest file (plaintext) |
| `VEYRA_VAULT_BACKUP_AT`, `VEYRA_VAULT_BACKUP_KEEP` | `03:40`, `30` | daily vault.db snapshot (UTC) |
| `VEYRA_STASH_MIN_TTL` | `600` (s) | shortest Stash lifetime; throwaway test servers use `5` |

The usable-space meter in Veyra shows "used of capacity", where capacity = used + min(quota left, disk free −
reserve) (spec §10.4, owner decision D-1: usable space, not the whole disk).

Background jobs (one goroutine, counts-only logs): Stash expiry every minute (and right after a lifetime change),
relocation Stash → Vault, every 10 min trash purge (30 days), version expiry (30 days, 20 per file), upload
expiry (48 h), unreferenced contents (dead after 24 h, files deleted 7 days later; Stash at once), tombstone
compaction every 6 h, deleted-account cleanup hourly and right after a deletion, the 03:40 backup, and a
scrub every Sunday 04:00 UTC at 50 MB/s (re-reads every file and checks every chunk hash; mismatches are marked
damaged and shown to clients, never repaired). At start the server reconciles the crash windows of §10.2
(`vault ready … renamed, damaged, stray, orphans` in the log).

Admin (inside the container):

```sh
docker exec veyra-sync veyra-sync admin vault stats                    # accounts, nodes, contents per area/state, uploads, dead, damaged, disk
docker exec veyra-sync veyra-sync admin vault usage <username>         # one account's usage breakdown
docker exec veyra-sync veyra-sync admin vault quota <username> 100GiB  # or 0 (none) / default
docker exec veyra-sync veyra-sync admin vault gc [--now]               # run every job once (--now: dead files without the 7-day grace)
docker exec veyra-sync veyra-sync admin vault scrub [--account X] [--sample N] [--rate 50000000]
docker exec veyra-sync veyra-sync admin vault backup | backups | verify [file]
docker exec veyra-sync veyra-sync admin vault reconcile [--fix]        # report; --fix deletes orphan files, repairs reference counts
```

`admin delete-account` (and `DELETE /v1/account`) also removes the account's Vault and Stash rows and files.
Admin runs send no live events; clients see the changes at their next sync.

**Restore of vault.db** (as Sync's): `docker exec veyra-sync veyra-sync admin vault verify /vault/backups/<file>` →
`docker compose stop` → move `vault.db*` aside into `/mnt/data/veyra/vault/replaced-$(date +%s)/` → copy the
snapshot to `/mnt/data/veyra/vault/vault.db` → `chown 65532:65532` + `chmod 600` → `docker compose up -d` →
`docker exec veyra-sync veyra-sync admin vault reconcile --fix`. Files whose content was deleted after the
snapshot (beyond the 7-day grace) show as damaged.

### First deploy of 0.3.0 (owner's go-ahead; backup first)

From the Veyra PC (repo root, `main` merged):

```sh
git archive --format=tar HEAD:server/veyra-sync | ssh root@192.168.100.98 \
  'find /opt/veyra/sync -mindepth 1 -delete && tar -x -C /opt/veyra/sync'
sh server/minipc/install-readmes.sh        # on-box READMEs (vault/stash rows and README.txt)
```

On the mini PC:

```sh
cd /opt/veyra/sync
docker exec veyra-sync veyra-sync admin backup                    # sync.db snapshot before the update
ls -la /mnt/data/veyra/vault /mnt/data/veyra/stash                # expect only README.txt in each
chown -R 65532:65532 /mnt/data/veyra/vault /mnt/data/veyra/stash   # the container's non-root user
chmod 700 /mnt/data/veyra/vault /mnt/data/veyra/stash
docker buildx build --platform linux/amd64,linux/arm64 --build-arg VERSION=0.3.0 -t veyra-sync:0.3.0 .
docker compose up -d
docker compose ps && docker logs --tail 5 veyra-sync              # "vault ready" + "veyra-sync started" 0.3.0
curl -s -H 'Accept: application/json' http://100.74.232.97:8788/v1/info   # "features":["vault"], "serverVersion":"0.3.0"
docker exec veyra-sync veyra-sync admin vault stats
```

Then run `veyra-sync-client vault-smoke --server http://100.74.232.97:8788` (below; it registers and deletes a
`veyratest-*` account; on the live server the expiry step is skipped because its minimum lifetime is 10 min)
and `admin accounts` (only the owner's account). Rollback: put `veyra-sync:0.2.1` back in
`docker-compose.yml` and `docker compose up -d` — 0.3.0 does not change `sync.db` (schema 2); the Vault folders
are simply unused by 0.2.1.

### Tested (0.3.0, 2026-11-27, mini PC)

- `go test ./...` and `go test -race ./...` in `golang:1.27.4-alpine3.24`: all packages ok (Vault store unit
  tests with injected crash points of §10.2/§10.3 and reconcile, concurrent CAS and chunk PUTs, quota/reserve
  with a fake disk, GC, TTL, scrub of a flipped byte, account cleanup; integration tests on a real server with
  two devices). Vectors: `vaultcrypto/testdata/vectors.json`, `verify_libsodium.py` against libsodium (PyNaCl,
  Alpine 3.20): 190/190 checks.
- `veyra-sync-client vault-smoke --perf-mb 1024` against a throwaway container of the 0.3.0 image (read-only root,
  256 MB limit, temp folders under `/tmp`, `VEYRA_STASH_MIN_TTL=5`): PASS. 1 GiB upload 530–600 MB/s, download
  with full verification 370–390 MB/s (client on the same box over the Tailscale address); from the Windows PC over
  Tailscale 256 MiB at ~107 MB/s up and ~106 MB/s down. Server memory while streaming: at most 15 MB anonymous
  (chunks are streamed through 256 KiB buffers; the rest is reclaimable page cache).
- Admin commands, a container restart (reconcile clean) and `admin delete-account` (all Vault files removed) on
  the throwaway container. Throwaway containers, images and folders were removed afterwards.

To run the smoke test without Go on the PC: build the client in the golang container on the mini PC
(`CGO_ENABLED=0 go build -o /tmp/<dir>/veyra-sync-client ./cmd/veyra-sync-client` in a scratch copy of
`server/veyra-sync` + `proto/`) and run it with `docker run --rm --network host -v /tmp/<dir>:/b:ro alpine:3.20
/b/veyra-sync-client vault-smoke --server http://100.74.232.97:8788`.

## TLS (decision D1)

Today the server speaks plain HTTP inside the tailnet: WireGuard encrypts and authenticates every packet
between devices, records are end-to-end encrypted, and authentication is a signature challenge, so only the
1-hour access token travels in the tunnel. Requirement SRV-003 asks for HTTPS too. To switch:

1. Tailscale admin console → DNS → enable **HTTPS Certificates** (the name `thelostminipc.tail139b43.ts.net`
   then appears in public Certificate Transparency logs).
2. On the mini PC: `sh /opt/veyra/sync/tls-renew.sh` (fetches the certificate through the `tailscale`
   container into `/mnt/data/veyra/sync/tls/`), then `docker compose restart`.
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

## 0.2.1 (2026-11-26): full reads across pages after compaction

Bug found by the C++ sync engine tests: `changes?since=S` answered 410 for every `0 < S < purged_seq`, so a
full resync of a collection bigger than one page could never finish once anything had been compacted
(page 2 starts below `purged_seq`; the Go `SettingsReplica` looped too). Fix: later pages of a full read send
`&purged=<purged_seq of page 1>` and are answered normally while that value is still current (SYNC_PROTOCOL
§6, §12.4; `syncclient.Client.FullRead`); incremental reads without it still get 410. Also: the last page of a
read now returns `next_since` = head `seq`, so a cursor cannot stay below `purged_seq` when the newest records
were compacted. Test: `TestFullReadAcrossPagesAfterCompaction`. No schema change (rollback to 0.2.0 is a tag
change). Deployed like 0.2.0, with an `admin backup` first (`veyra-sync-20261126-053627.db`): healthy,
`/v1/info` 0.2.1, `veyra-sync-client accounts` PASS, `load --n 2500` (full read in three 1,000-record pages
with `FullRead`) PASS; throwaway accounts deleted. (Running `load` right after `accounts` from the same
address can hit the anonymous-request limit, 429 during pairing: wait a minute between them.)

## Tested: accounts (0.2.0, 2026-11-26)

- `go test ./...` (vet + unit + integration) in `golang:1.27.4-alpine3.24` on the mini PC: all packages ok,
  including the new account tests: `TestAccountLifecycle` (register → sign in on a second device → sync
  settings, passwords and profiles records → change password → old password refused → recovery reset →
  delete account, event stream ends with `revoked`, username free again), `TestLoginEnumerationResistance`
  (fake salts deterministic per username and stable across restarts, identical `login_failed` /
  `bad_signature` answers for unknown usernames), `TestLoginRateLimits`, `TestRegistrationModesAndValidation`,
  `TestSignatureMisuse` (substituted device keys, foreign or reused or expired challenges, wrong signature
  labels and keys for password change, other-account signatures, rotation re-wrap without signature),
  `TestSetupTokenAccountHasNoLogin`, `TestMigrationFromSchema1`, `TestRegisterAndLookup`.
- Test vectors: 76 new entries in `synccrypto/testdata/vectors.json` (each group explained by a `_doc_*`
  entry); `verify_libsodium.py` against libsodium (PyNaCl 1.5.0, Alpine 3.20 container): 78/78 checks.
- `veyra-sync-client accounts` against the deployed server (from the mini PC over its Tailscale address,
  Argon2id moderate): register 0.94 s, sign in 0.41 s, sync 10 ms, change password 0.79 s, old password
  refused, forgot password (recovery key by username + reset + sign in) 1.6 s, delete account 0.79 s: PASS.
  `veyra-sync-client smoke` (setup token, pairing, records, SSE, conflict, tombstone, revocation, recovery):
  PASS. Server logs show routes and statuses only, no usernames.

## Development

```sh
cd server/veyra-sync
go test ./...                       # unit + integration tests (real server on a loopback port)
go run ./cmd/veyra-sync-client smoke --server http://100.74.232.97:8788 --setup-token <token>
go run ./cmd/veyra-sync-client accounts --server http://100.74.232.97:8788   # throwaway veyratest-<random>, deleted at the end
buf generate                        # after editing proto/veyra/{sync,vault}/v1/*.proto (buf + protoc-gen-go)
go test ./synccrypto -run TestVectors -update   # only for an intentional protocol change
python3 synccrypto/testdata/verify_libsodium.py synccrypto/testdata/vectors.json   # libsodium cross-check
```

Layout: `cmd/veyra-sync` (server + admin CLI), `internal/store` (SQLite schema, migrations, CAS writes,
compaction, backups), `internal/server` (HTTP API, auth, pairing, SSE, rate limits; `vault*.go`, `stash.go` for
the Vault), `internal/vaultstore` (vault.db, blob store, durable writes, jobs, scrub, reconcile), `syncpb` and
`syncpb/vaultpb` (generated protobuf), `synccrypto` / `vaultcrypto` (reference client crypto + test vectors),
`syncclient` / `vaultclient` (reference clients), `cmd/veyra-sync-client` (smoke tests incl. `vault-smoke`),
`integration` (end-to-end tests). Vault vectors: `go test ./vaultcrypto -run TestVectors -update`, cross-check
`python3 vaultcrypto/testdata/verify_libsodium.py vaultcrypto/testdata/vectors.json`.

Dependencies (B7 in `docs/NETWORK_ENDPOINTS.md`): `modernc.org/sqlite` (pure-Go SQLite, BSD-3),
`google.golang.org/protobuf` (BSD-3), `golang.org/x/crypto` (BSD-3), `golang.org/x/text` (Unicode NFC of
passwords, BSD-3, added in 0.2.0), `github.com/klauspost/compress` (zstd, reference client only,
BSD-3/MIT), pinned in `go.sum`.

Without Go on the Windows PC (round 11 was built that way): copy `proto/` and `server/veyra-sync/` to a
scratch folder on the mini PC and run `buf generate`, `go test ./...` and `go test ./synccrypto -run
TestVectors -update` inside `docker buildx build` stages based on the pinned `golang:1.27.4-alpine3.24`
image, with the same cache mounts as the `Dockerfile` (`veyra-sync-gomod`, `veyra-sync-gobuild-amd64`), and
export the results with `--output type=local,dest=…`. `verify_libsodium.py` runs in an `alpine:3.20` stage
with `apk add py3-pynacl`. Delete the scratch folder afterwards; do not prune the build cache. Base images (B8): `golang:1.27.4-alpine3.24` and
`gcr.io/distroless/static-debian12:nonroot`, pinned by digest in the `Dockerfile`.
