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
