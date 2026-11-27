# Veyra servers

Veyra (the browser) talks to a few small servers of its own. They run in Docker on the owner's mini PC
(Ubuntu 24.04, `ssh root@192.168.100.98`, Tailscale `100.74.232.97`), reachable only on the owner's tailnet.

| Folder | What it is |
|---|---|
| [`veyra-sync/`](veyra-sync/README.md) | **Sync server**: Go + SQLite, end-to-end encrypted sync, accounts, devices, daily backups. Port 8788 |
| [`veyra-feed/`](veyra-feed/README.md) | **Update feed**: nginx serving the signed update manifests and packages. Port 8787 |
| [`minipc/`](minipc/) | Files installed on the mini PC: the two on-box READMEs (`/opt/veyra/README.md`, `/mnt/data/veyra/README.md`), the Vault/Stash folder notes, and `install-readmes.sh` |

Veyra Vault and Veyra Stash (veyra-sync 0.3.0, `docs/VAULT_SPEC.md`) are part of the sync server; their data lives
under `/mnt/data/veyra/vault` and `/mnt/data/veyra/stash` (see "Vault and Stash" in [`veyra-sync/README.md`](veyra-sync/README.md)).

## Layout on the mini PC (since 2026-11-27)

```
/opt/veyra/                 README.md   what Veyra is, what runs here, how to operate it
  sync/                     veyra-sync compose stack + sources (image built here)
  feed/                     veyra-feed compose stack (docker-compose.yml, nginx.conf)
/opt/veyra-sync  -> /opt/veyra/sync          (symlink, old path)
/opt/veyra-feed  -> /opt/veyra/feed          (symlink, old path)

/mnt/data/veyra/            README.md   what each data folder holds, backups
  sync/                     sync.db (+ -wal, -shm), backups/, later tls/   (65532:65532, 700)
  feed/                     windows-x64/, macos-arm64/, ping.json          (root, 755)
  vault/                    Veyra Vault: vault.db, content/, uploads/, backups/   (65532:65532, 700)
  stash/                    Veyra Stash: content/, uploads/                       (65532:65532, 700)
  migration-20261127/       safety copies from the reorganization (root, 700)
/mnt/data/veyra-sync -> /mnt/data/veyra/sync (symlink, old path)
/mnt/data/veyra-feed -> /mnt/data/veyra/feed (symlink, old path)
```

- The compose files use the real paths (not the symlinks) and fix the compose project names
  (`name: veyra-sync`, `name: veyra-feed`), so moving the folders did not rename the projects.
- Both containers carry labels `com.veyra.project=veyra`, `com.veyra.service=sync|feed`,
  `com.veyra.docs=/opt/veyra/README.md`, `com.veyra.data=<data folder>`:
  `docker ps --filter label=com.veyra.project=veyra`.
- The old paths stay as symlinks because `tools/release/publish.ps1` / `ship.ps1` (`/mnt/data/veyra-feed`) and
  older docs use them. Copying files through them works. One catch: `find <symlink> -mindepth 1 -delete`
  does not descend into a symlinked folder (it deletes nothing), so commands that clear a folder must use the
  real path or a trailing slash (`/opt/veyra/sync/`).
- Everything else on the mini PC (about 20 Docker services, the `tailscale` container) belongs to other
  projects: never touch it.

## Updating the on-box READMEs

Edit the files in `server/minipc/`, then from the repository root (Git Bash):

```sh
sh server/minipc/install-readmes.sh
```

or the same by hand (PowerShell):

```powershell
scp server\minipc\opt-veyra-README.md  root@192.168.100.98:/opt/veyra/README.md
scp server\minipc\data-veyra-README.md root@192.168.100.98:/mnt/data/veyra/README.md
scp server\minipc\vault-README.txt     root@192.168.100.98:/mnt/data/veyra/vault/README.txt
scp server\minipc\stash-README.txt     root@192.168.100.98:/mnt/data/veyra/stash/README.txt
```

## Updating the stacks

- Feed: copy `veyra-feed/docker-compose.yml` and `nginx.conf` to `/opt/veyra/feed/`, then
  `cd /opt/veyra/feed && docker compose up -d`.
- Sync: see "Update" in [`veyra-sync/README.md`](veyra-sync/README.md) (backup first; build the image in
  `/opt/veyra/sync`; `docker compose up -d`; check `/healthz`).
