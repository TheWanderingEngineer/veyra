# Veyra data (`/mnt/data/veyra`)

This file is installed at `/mnt/data/veyra/README.md`. Source of truth: the Veyra repository,
`server/minipc/data-veyra-README.md`. What Veyra is and how to run the services: `/opt/veyra/README.md`.

**Rule: nothing in here is safe to delete without asking the owner first.**

| Folder | What it holds | Owner (uid:gid), mode | Used by |
|---|---|---|---|
| `sync/` | Sync server data: `sync.db` (+ `sync.db-wal`, `sync.db-shm`: SQLite write-ahead log, part of the live database), `backups/` (daily snapshots), later `tls/` (HTTPS certificate, `tls-renew.sh`) | `65532:65532`, `700` (the container's non-root user) | `veyra-sync` container, mounted as `/data` |
| `feed/` | Update feed: `windows-x64/` and `macos-arm64/` (`stable.json`, `dev.json` manifests + `veyra-<version>-<platform>.zip` packages), `ping.json` | `root:root`, `755`, files `644` | `veyra-feed` container (read-only), written by `publish.ps1` from the Veyra PC |
| `vault/` | **Veyra Vault**: `vault.db` (+ `-wal`, `-shm`: metadata, encrypted names/tree/tags), `content/<aa>/<bb>/<32 hex>` (encrypted files, immutable), `uploads/` (unfinished uploads `.part`, deleted after 48 h idle; `.reloc` during a move from the Stash), `backups/vault-YYYYMMDD-HHMMSS.db` (daily vault.db snapshots), `README.txt` | `65532:65532`, `700` | `veyra-sync` container (0.3.0+), mounted as `/vault` |
| `stash/` | **Veyra Stash**: `content/<aa>/<bb>/<32 hex>` (encrypted stash files, deleted when the item expires), `uploads/`, `README.txt` | `65532:65532`, `700` | `veyra-sync` container (0.3.0+), mounted as `/stash` |
| `migration-YYYYMMDD/` | Safety copies from a reorganization (2026-11-27: cold copy of `sync/` taken while the server was stopped, the old compose files, sha256 lists of the feed and the database before and after the move) | `root:root`, `700` | nothing; the owner may delete it once happy |

Old paths `/mnt/data/veyra-sync` and `/mnt/data/veyra-feed` are symlinks to `sync/` and `feed/`. Keep them:
release scripts and docs use them.

## Sync data

- `sync.db` holds every account's **encrypted** data (ciphertext + routing metadata such as usernames and
  device names). Never edit it, never copy it over while the server runs, never delete `-wal`/`-shm` files by
  hand (they hold recent writes).
- Read-only inspection: `sqlite3 -readonly /mnt/data/veyra/sync/sync.db 'select name, seq, records from collections;'`
- Keep ownership `65532:65532` and mode `600` on files you restore, or the container cannot open them.

## Backups

- `sync/backups/veyra-sync-YYYYMMDD-HHMMSS.db`: written by the server itself every day at **03:30 UTC**
  (`VACUUM INTO`, checked with `PRAGMA integrity_check`), newest **30** kept, older ones deleted automatically.
  An extra one is made by `docker exec veyra-sync veyra-sync admin backup` (always before an update).
- They live on the same disk as the database: if this disk dies, they die with it. An off-disk copy is a
  roadmap item (not set up). The files hold only ciphertext and metadata.
- Restore: see "Backup and restore" in `/opt/veyra/sync/README.md` (stop, keep the old file, copy the
  snapshot to `sync.db`, `chown 65532:65532`, `chmod 600`, start).

## Vault and Stash data

- Everything is **ciphertext**: the server never sees file contents, names, tags, notes or link URLs. Never
  edit `vault.db`, never rename or touch files under `content/` (they are immutable and named by their ID);
  `docker exec veyra-sync veyra-sync admin vault stats` shows what is there.
- `vault/backups/` holds daily snapshots of **vault.db only** (03:40 UTC, newest 30). The content files are
  **not copied anywhere**: unlike Sync, devices do not keep a full copy of the Vault, so this disk is the only
  copy until an off-disk backup exists (owner decision D-2: e.g. `restic` of `/mnt/data/veyra/vault` to a USB
  disk, nightly after 03:40).
- Stash files disappear by themselves when their items expire (default 24 h); nothing to clean up by hand.
- Restore of `vault.db`: see "Vault and Stash" in `/opt/veyra/sync/README.md` (then `admin vault reconcile --fix`).

## Feed data

- Can be republished from the owner's PC, but old packages are what installed copies download: do not delete
  them without the owner.
- Disk use: about 200 MB per Windows release.
