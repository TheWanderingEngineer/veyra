# Veyra on this mini PC (`/opt/veyra`)

This file is installed at `/opt/veyra/README.md`. Its source of truth is the Veyra repository
(`server/minipc/opt-veyra-README.md`); edit it there and reinstall with `server/minipc/install-readmes.sh`.

## What Veyra is

Veyra is the owner's own privacy-first web browser, built on Chromium (CEF). There are two clients:
**Windows** (main, installed copies update themselves from this box) and **macOS** (Apple Silicon). This mini
PC runs the small servers the browser talks to. Everything here is reachable **only on the owner's Tailscale
network** (not on the LAN, not on the internet).

## What runs here

| Service | Container | Stack folder | Data folder | Address (tailnet only) |
|---|---|---|---|---|
| **Update feed**: signed update manifests + packages, served as static files by nginx | `veyra-feed` (`nginx:1.27-alpine`) | `/opt/veyra/feed` | `/mnt/data/veyra/feed` | `http://100.74.232.97:8787/` |
| **Sync**: end-to-end encrypted sync of bookmarks, history, tabs, settings, passwords; accounts, devices, daily backups | `veyra-sync` (`veyra-sync:<version>`, built here from source) | `/opt/veyra/sync` | `/mnt/data/veyra/sync` | `http://100.74.232.97:8788/` |
| **Vault + Stash** (veyra-sync 0.3.0+): the account's end-to-end encrypted file store and the temporary Stash between devices | part of `veyra-sync` | `/opt/veyra/sync` | `/mnt/data/veyra/vault`, `/mnt/data/veyra/stash` | same as Sync (`/v1/vault/*`, `/v1/stash/*`) |

- Both containers carry Docker labels `com.veyra.project=veyra` and `com.veyra.service=feed|sync`:
  `docker ps --filter label=com.veyra.project=veyra` lists exactly the Veyra containers.
- Compose project names are fixed to `veyra-feed` and `veyra-sync` (`name:` in each `docker-compose.yml`).
- Both bind only the Tailscale address `100.74.232.97` (Tailscale runs here as the `tailscale` container, which
  belongs to another project). Host name on the tailnet: `thelostminipc.tail139b43.ts.net`.

### Old paths (kept as symlinks, do not remove)

Until 2026-11-27 the folders were `/opt/veyra-feed`, `/opt/veyra-sync`, `/mnt/data/veyra-feed` and
`/mnt/data/veyra-sync`. Those four paths are now **symlinks** to the new folders, because release scripts on
the Veyra PC (`tools/release/publish.ps1`, `ship.ps1`) and older docs still use them. The compose files
use the real paths.

## Update feed

- Layout: `windows-x64/{stable,dev}.json` + `veyra-<version>-windows-x64.zip`; `macos-arm64/` the same for
  the Mac; `ping.json` is a small "is it up" file.
- Published from the Veyra PC by `tools/release/publish.ps1` over SSH/scp (packages first, manifest last).
  Nothing to do here by hand.
- Trust comes from Ed25519 signatures made on the owner's PC: clients refuse unsigned or altered manifests and
  packages. **The signing key is never on this box.**
- Check: `curl http://100.74.232.97:8787/windows-x64/stable.json` (shows the current version).

## Sync

- The server stores only ciphertext and routing metadata (usernames, device names, sizes, times). It cannot
  read anyone's data. Accounts: username + password; the password never leaves the device.
- Registration is `open` (anyone on the tailnet can create an account); see `docker-compose.yml`.
- Full documentation: `/opt/veyra/sync/README.md` (copied from the repository with the sources).

### Health

```sh
curl http://100.74.232.97:8788/healthz                      # -> ok
cd /opt/veyra/sync && docker compose ps                     # (healthy)
docker exec veyra-sync veyra-sync admin stats
```

### Admin commands

```sh
docker exec veyra-sync veyra-sync admin stats                         # counts and sizes
docker exec veyra-sync veyra-sync admin accounts                      # accounts (username, created, devices, records, bytes)
docker exec veyra-sync veyra-sync admin devices [account-id]          # devices
docker exec veyra-sync veyra-sync admin revoke <device-id>            # revoke a device now
docker exec veyra-sync veyra-sync admin setup-token [--ttl 24h]       # one token = one new account
docker exec veyra-sync veyra-sync admin delete-account <username|id>  # DELETES an account and its data
docker exec veyra-sync veyra-sync admin compact                       # also runs every 6 h by itself
docker exec veyra-sync veyra-sync admin vacuum                        # shrink the file after deleting accounts
docker exec veyra-sync veyra-sync admin backup                        # snapshot now (verified)
docker exec veyra-sync veyra-sync admin backups                       # list snapshots
docker exec veyra-sync veyra-sync admin verify [/data/backups/<file>] # integrity check
```

**The owner's real account lives here. Never delete or modify it.** Test accounts are named `veyratest-*` and
are deleted after tests.

### Deploying a new sync server version

The sources come from the repository on the Veyra PC (`server/veyra-sync`):

```sh
# on the Veyra PC, in the repository (note the trailing slash: /opt/veyra/sync/)
git archive --format=tar HEAD:server/veyra-sync | ssh root@192.168.100.98 \
  'find /opt/veyra/sync/ -mindepth 1 -delete && tar -x -C /opt/veyra/sync/'

# on the mini PC
docker exec veyra-sync veyra-sync admin backup         # 1. backup first, always
cd /opt/veyra/sync
#   2. raise VERSION and image: in docker-compose.yml (keep the previous image for rollback)
docker buildx build --platform linux/amd64,linux/arm64 --build-arg VERSION=<v> -t veyra-sync:<v> .
docker compose up -d                                   # 3. start the new version
curl http://100.74.232.97:8788/healthz                 # 4. must say ok
docker compose ps && docker logs --tail 5 veyra-sync
```

Rollback: put the old image tag back in `docker-compose.yml` and `docker compose up -d` (only if no database
migration happened; otherwise restore the backup from step 1, see `/opt/veyra/sync/README.md`).

The feed stack has nothing to build: `cd /opt/veyra/feed && docker compose up -d` after a config change.

## Backups

- The sync server makes its own backup **every day at 03:30 UTC** (inside the container, no cron job):
  `/mnt/data/veyra/sync/backups/veyra-sync-YYYYMMDD-HHMMSS.db`, verified, newest **30** kept.
- They are on the **same disk** as the live database. An off-disk copy (NAS / other disk) is a roadmap item,
  not set up yet.
- The update feed needs no backup here: the owner's PC can publish it again (but do not delete it).

## Logs

```sh
docker logs --tail 100 veyra-sync     # JSON lines: route, status, duration; no addresses, tokens or data
docker logs --tail 100 veyra-feed     # nginx access log
```

Both are rotated by Docker (sync: 3 x 10 MB).

## What NOT to touch

This box also runs about 20 other Docker services (media, photos, games, dashboards, ...) and the `tailscale`
container. **They belong to other projects.** Veyra work never stops, restarts, changes or prunes them. No
`docker system prune`, `docker image prune` or `docker builder prune` (the build cache is the owner's call), no
apt upgrades, no firewall or network changes, no reboots.

Veyra owns only: `/opt/veyra` (+ the two old-path symlinks), `/mnt/data/veyra` (+ the two old-path symlinks),
the `veyra-feed` and `veyra-sync` containers and the `veyra-sync:*` images.

## More documentation (in the Veyra repository)

- `docs/HANDBOOK.md`: machines, building, releasing, sync, how the owner works
- `docs/RELEASE.md`: update feed, manifests, signing, publishing
- `docs/SYNC_PROTOCOL.md`: the sync protocol and its encryption
- `server/README.md`: overview of the server code and this box's layout
- `server/veyra-sync/README.md`, `server/veyra-feed/README.md`: each service in detail
