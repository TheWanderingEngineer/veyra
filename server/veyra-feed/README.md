# Veyra update feed (mini PC)

Static files served by nginx in Docker on the developer's mini PC (UPD-005, `docs/RELEASE.md`). Set up 2026-11-25.

- Host: Ubuntu 24.04 mini PC, LAN `192.168.100.98`, Tailscale `100.74.232.97` (Tailscale runs there as the
  `tailscale` container with host networking).
- Stack: `/opt/veyra/feed/` = the two files in this folder (`docker compose up -d` there). Until 2026-11-27
  `/opt/veyra-feed`, which is now a symlink to it (`server/README.md`: layout of the box).
- Files: `/mnt/data/veyra/feed/` (the large "Main" disk; the old path `/mnt/data/veyra-feed` is a symlink to it
  and is what `publish.ps1`/`ship.ps1` use), one folder per platform:
  `windows-x64/{stable,dev}.json` + `veyra-<v>-windows-x64.zip`, later `macos-arm64/`.
- Reachable only on the Tailscale address, port 8787: `http://100.74.232.97:8787/`. Not on the LAN, not on the
  internet. Every device that updates from it needs Tailscale (same account).
- Release builds (`win-x64-release` preset) use that URL as their default update server
  (`VEYRA_UPDATE_DEFAULT_FEED`); Settings → Updates → Update server can change it.
- Publishing from the Veyra PC (SSH key login as root, set up 2026-11-25):

  ```powershell
  ./tools/release/publish.ps1 -FeedDir dist\feed -Target root@192.168.100.98:/mnt/data/veyra-feed
  ```

  (or `root@100.74.232.97:...` once the PC is on Tailscale). Packages are copied first and manifests last.
  Trust comes from the Ed25519 signatures, not the transport: clients refuse unsigned or altered manifests and
  packages.
- Tested 2026-11-25: a throwaway-key test release published with `publish.ps1` was served correctly (manifest and
  package), then removed; LAN access returns nothing.

## Certificate data job (`certdata/`, PRIV-004)

Veyra never lets Chromium contact Google's component updater, so Chromium's two certificate safety components come
from this feed instead (ADR-0017 in the Veyra repo): the **CRLSet** (revoked certificates) and **PKI Metadata**
(Certificate Transparency log list, key pins, Chrome Root Store updates). Without fresh data Chromium stops
enforcing Certificate Transparency about 10 weeks after its build date and knows only the revocations built in.

- `certdata/fetch-certdata.mjs` downloads the current CRX file of each component from Google's update server
  (`clients2.google.com/service/update2/crx`, redirected to `dl.google.com`), checks it as Veyra does (CRX3
  signature of the component's pinned Google key, signed component ID, manifest version, never older than the
  published one) and publishes `/mnt/data/veyra/feed/certdata/<id>_<version>.crx3` + `index.json` (written last).
  A failed download or check keeps the previous files. Browsers fetch `http://100.74.232.97:8787/certdata/index.json`
  and the files it names; they check Google's signature themselves, so this box cannot forge or alter the data
  (it could only withhold updates).
- It runs in the feed stack as the `certdata` service (`veyra-certdata` container, `node:22-alpine`, read-only, no
  capabilities, user 65532): once at start, then every 6 hours. No host systemd units (the mini PC rules: only the
  veyra stacks and their folders). Google sees the mini PC's address and the
  Chromium version (`--prodversion`, default `158.0.8127.18`: update it with the CEF version), not the browsers'.
- Tests (offline, Google's genuine files from `tests/fixtures/certdata`): `node --test server/veyra-feed/certdata/`.

Install (once, as root on the mini PC):

```sh
mkdir -p /opt/veyra/feed/certdata && cp fetch-certdata.mjs /opt/veyra/feed/certdata/   # and the new docker-compose.yml
install -d -o 65532 -g 65532 -m 755 /mnt/data/veyra/feed/certdata
cd /opt/veyra/feed && docker compose up -d certdata && docker logs --tail 20 veyra-certdata
curl -s http://100.74.232.97:8787/certdata/index.json
```

Check later: `docker logs --tail 20 veyra-certdata`.
Undo: `docker compose stop certdata && docker compose rm -f certdata`, remove `/mnt/data/veyra/feed/certdata`
(browsers then keep the data they have and check again every 6 hours). `publish.ps1` copies only the platform
folders, so releases leave `certdata/` alone. nginx needs no change (`*.json` is served with `no-cache`).
