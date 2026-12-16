# Veyra operations handbook

How Veyra is built, tested, shipped and synced, on which machines, and how the work with the owner runs.
Written 2026-11-26 after version 0.2.1 so a new chat can pick up without the old conversation. Keep it
current: update it whenever a machine, path, server, workflow or plan changes. Hard rules for agents:
[`CLAUDE.md`](../CLAUDE.md). Plans: [`ROADMAP.md`](ROADMAP.md).

Contents: 1 The project in one page · 2 Machines and access · 3 Building · 4 Testing · 5 Releasing and
updates · 6 Veyra Sync · 7 Passwords · 8 macOS specifics · 9 How we work · 10 History · 11 Troubleshooting notes

---

## 1. The project in one page

- **What**: a calm, private Chromium browser for the owner (and later friends). Vertical tabs with groups,
  pinned favorites, sleeping tabs, Shields (Rust ad/tracker blocking, ADR-0005), private windows, profiles,
  command palette, new tab page with scenes, finishes (Matte/Glossy/…), ambient sounds (incl. YouTube
  sources), UI sound effects, built-in password manager, end-to-end encrypted sync to the owner's own server,
  signed auto-updates from the owner's own server.
- **Engine**: CEF 158 (Chrome runtime / "Chrome style" on Windows). Windows uses a **custom CEF build with
  proprietary codecs** (H.264/AAC/HEVC; ADR-0006), pinned by fingerprint. macOS uses the prebuilt CEF (no
  H.264) and Alloy-style tabs (KNOWN_GAPS #14).
- **Code map** (details `docs/ARCHITECTURE.md`):
  - `app/core/` window, tabs, frame, profiles hub, self-tests; `app/platform/{win,mac}` OS layers.
  - `app/features/<name>/` one feature each (bookmarks, history, sync, passwords, synctabs, update, shields,
    ambient, sounds, session, settings, …): `Feature` + bridge commands (`docs/bridge/*.md`, `ui/BRIDGE.md`),
    CEF-free logic in `core/` (unit tested).
  - `app/services/` shared services (crypto + OS keystore, db, prefs, profiles, branding, audio, update).
  - `app/vpn_engine/` the browser-only VPN engine `veyra-vpn` (Rust: BoringTun WireGuard + smoltcp, SOCKS5 on
    127.0.0.1 for its parent Veyra only; `docs/bridge/vpn_engine.md`). Standalone: `cargo test --release --features test-peer`
    in that folder (same pinned Rust as Shields; set `CARGO_TARGET_DIR` to a folder on E:);
    `veyra-vpn-testpeer serve|bench` is the local WireGuard server for e2e tests and the benchmark (test builds only).
  - `ui/` Svelte 5 internal pages (sidebar = `index`, settings, newtab, history, bookmarks, downloads, palette,
    profiles, sync-internals, error). Size budgets in `ui/vite.config.ts` (sidebar JS 96 KB, CSS 22 KB, both nearly full:
    new sidebar UI must be lazy chunks; settings 80 KB; other pages 70 KB; page CSS 25 KB). Look and feel: `docs/design/REDESIGN.md` (design v2: tokens, the bundled Inter typeface, motion, sound, scenes; screenshots with `tools/design/shots.ps1`).
  - `server/veyra-sync/` Go sync server; `server/veyra-feed/` nginx update feed; `proto/` sync protobufs.
  - `tests/` unit (`tests/unit`, gtest, run by ctest) and end-to-end scripts per area; `tools/` build/release.
- **Docs that matter**: `requirements.md` (scope, IDs), `docs/STATUS.md` (per-requirement status: honest,
  "Implemented" needs both platforms verified), `docs/KNOWN_GAPS.md`, `docs/THREAT_MODEL.md`,
  `docs/SYNC_PROTOCOL.md`, `docs/SYNC_ACCOUNTS_SPEC.md`, `docs/RELEASE.md`, `docs/MAC_BUILD.md`,
  `docs/NETWORK_ENDPOINTS.md`, ADRs in `docs/adr/`.

## 2. Machines and access

### 2.1 Windows PC (where Claude runs) — "TheLostPC"

| Thing | Where |
|---|---|
| Repo | `C:\Users\HDtog\Desktop\Veyra Browser` (github.com/TheWanderingEngineer/veyra, private; Claude cannot push) |
| Disks | **C: nearly full (~21 GB free)**; E: builds and CEF (~150 GB free); D: caches/test runs (~450 GB free) |
| Toolchain | VS Build Tools 18 (2026) `C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools`, CMake/Ninja from it, Node 20, Rust. **No Go, no Python** (Go work runs in Docker on the mini PC) |
| Custom CEF | sources `E:\cef` (branch 8127, commit 8c29be2); distribution `E:\cef\code\chromium\src\cef\binary_distrib\cef_binary_158.0.3+g8c29be2+chromium-158.0.8127.18_windows64`; pinned by `cmake/cef_local_build.cmake` (re-pin: `tools/pin_local_cef.ps1`) |
| Worktree builds | `tools/win/wt_build.ps1` (copy at `E:\veyra_wt\wt_build.ps1`) → `E:\veyra_wt\<name>\app\Release\veyra.exe` (win-x64-dev preset, test hooks on). The current main dev build: `E:\veyra_wt\main_dev` |
| Owner's Veyra | installed `%LOCALAPPDATA%\Programs\Veyra`; profile `%LOCALAPPDATA%\Veyra\User Data` (shared with the build-folder copy `out\win-x64-release`). **Never run or kill these** |
| Signing key | `D:\VeyraKeys\update-signing.key` — **never touch** |
| Helper tools | `E:\veyra_wt\tools\sqlite3.exe` (built from the SQLite amalgamation in `third_party/cef/deps`) for read-only DB inspection |
| Helper worktrees | `.claude\worktrees\agent-*` (one per helper; merged branches can be removed later) |

### 2.2 Mini PC (servers) — "thelostminipc"

| Thing | Value |
|---|---|
| OS | Ubuntu 24.04; root disk 98 GB (keep an eye on it); big disk **`/mnt/data` ("Main")** |
| Addresses | LAN `192.168.100.98`; Tailscale `100.74.232.97` (`thelostminipc.tail139b43.ts.net`) |
| Access | `ssh root@192.168.100.98` (key login from the PC; also via the Tailscale address) |
| Veyra services | Everything Veyra lives in **`/opt/veyra`** (stacks `sync/`, `feed/`; overview `/opt/veyra/README.md`) and **`/mnt/data/veyra`** (data: `sync/` = sync.db + backups/, `feed/` = update feed files, `vault/` (vault.db, content/, uploads/, backups/) + `stash/` (content/, uploads/) = Veyra Vault and Stash data, owned 65532:65532 mode 700, used by `veyra-sync` 0.3.0+ (live since 2026-11-28; rollback copy of the 0.2.1 stack in `/mnt/data/veyra/migration-20261128-vault/`); `/mnt/data/veyra/README.md`). **Update feed** `veyra-feed` (nginx, `http://100.74.232.97:8787/`); **certificate data job** `veyra-certdata` (same compose stack, node:22-alpine, read-only, user 65532; refreshes `/mnt/data/veyra/feed/certdata/` every 6 h from Google's update server, PRIV-004, `server/veyra-feed/README.md`; logs: `docker logs --tail 20 veyra-certdata`); **sync server** `veyra-sync` (`http://100.74.232.97:8788/`). Both bind only the Tailscale address and carry the label `com.veyra.project=veyra` (`docker ps --filter label=com.veyra.project=veyra`). Old paths `/opt/veyra-{sync,feed}` and `/mnt/data/veyra-{sync,feed}` are symlinks (publish.ps1 uses them); clear folders only by real path or with a trailing slash (`find` does not enter a symlinked folder). Repo: `server/README.md`; on-box READMEs in `server/minipc/` (`sh server/minipc/install-readmes.sh`). Safety copies of the move: `/mnt/data/veyra/migration-20261127/` (owner may delete) |
| Not ours | ~20 other Docker services + the `tailscale` container: never touch. Docker build cache ~6 GB: don't prune without the owner |
| Tools there | Docker (Go builds/tests run in Docker build stages), `sqlite3` on the host (use `-readonly` on live DBs) |

### 2.3 Mac — "Dont-pry"

| Thing | Value |
|---|---|
| Hardware | Apple M2, 8 GB RAM, macOS 26.5, Xcode 26.6 |
| Access | `ssh thelostengineer@100.111.185.32` (Tailscale, key login). SSH has no Screen Recording permission (screenshots via the test CDP port) and cannot query Spotlight for `/Applications` |
| Before building | `eval "$(/opt/homebrew/bin/brew shellenv)"; export PATH=/opt/homebrew/opt/rustup/bin:$HOME/.cargo/bin:$PATH` (Node: `/opt/homebrew/bin/node`) |
| Sources | `~/veyra` gets code from a **git bundle**: on the PC `git bundle create E:\veyra_wt\veyra.bundle main`, `scp` to `/tmp/veyra.bundle`, then on the Mac `git checkout --detach; git fetch -f origin main:<branch>; git checkout -f <branch>`. Helpers may use extra clones (`~/veyra-pw`, `~/veyra-lasttab`, old `~/veyra-frame`, `~/veyra-audio`) |
| Build outputs | `~/VeyraBuilds.noindex/<clone>-out`, symlinked as `~/<clone>/out` — the `.noindex` keeps build copies out of Spotlight/Launchpad (they used to show up as many "Veyra" and "Veyra Helper" apps). Keep this for new clones |
| Presets | `mac-arm64-dev` (test hooks), `mac-arm64-release`; `cmake --build --preset <p> -j8` (owner allows full CPU when the Mac is free) |
| Owner's Veyra | `/Applications/Veyra.app` (installed by Claude), profile `~/Library/Application Support/Veyra`. `.dmg` for others: `~/Desktop/Veyra-<version>-macOS.dmg` |
| Release clone | `~/veyra-release` (used by ship.ps1 over ssh), outputs `~/VeyraBuilds.noindex/veyra-release-out` |
| Temp app copies | Chromium copies Veyra.app (~470 MB) to `/var/folders/…/X/app.veyra.browser.code_sign_clone/` at every start and removes it on a normal quit; killed test runs left 94 copies (~42 GB, cleaned 2026-12-14). Mac **test builds** turn this off (`MacAppCodeSignClone` in `veyra_app.cc`), release builds keep it. Never delete the copy a running Veyra uses. Keep `~/veyra`, `~/veyra-release`, `~/veyra-signing` (other `~/veyra-*` helper clones and their `-out` folders can go) |
| Signing | `~/veyra-signing` (mode 700): Veyra's self-signed code signing certificate `key.pem`/`cert.pem` (SHA-1 0350…CC61, valid to 2036) and `tools/bin/rcodesign` (apple-codesign 0.29.0, built with `cargo install --locked`). Used by `tools/release/mac_sign.sh` for releases; no keychain involved, no dialog. Keep it: a new certificate costs the owner one more Keychain question after the next update |
| Updates | `~/Library/Application Support/Veyra/Updates` (staged/previous bundles, `install.state`, `updater.log`) |
| Test runs | always `--veyra-user-data-dir=/tmp/<new> --use-mock-keychain --veyra-test-file-keystore` (no login-keychain items, no prompts) |

### 2.4 Network

All three machines are on the owner's **Tailscale** tailnet. The update feed and sync server are reachable only
there (no LAN, no internet). Plan: move both to a rented VPS with HTTPS when friends use Veyra (ROADMAP).

## 3. Building

- **Owner-style release build (Windows)**: `tools/build.ps1 -Config Release -CefRoot <custom CEF dist>` →
  `out/win-x64-release` (don't do this while the owner's build-folder copy runs; normally only `ship.ps1` does it).
- **Dev/test builds (Windows)**: `powershell -NoProfile -ExecutionPolicy Bypass -File tools\win\wt_build.ps1 -Root <checkout or worktree> -Name <name> [-SkipUi] [-SkipTests]`
  (builds the UI, configures win-x64-dev on the custom CEF, builds, runs ctest). Junctions `ui\node_modules` from main.
- **Presets** (`CMakePresets.json`): `win-x64-{debug,dev,release}`, `mac-arm64-{debug,dev,release}`. Release presets
  bake `VEYRA_UPDATE_DEFAULT_FEED=http://100.74.232.97:8787/` (Windows) and
  `VEYRA_SYNC_DEFAULT_SERVER=http://100.74.232.97:8788/` (both).
- **Pinned dependencies** (hash-verified, cached in `third_party/cef/deps`): CEF (download or local pin), SQLite
  (`cmake/FetchSQLite.cmake`), libsodium 1.0.22 (`cmake/FetchSodium.cmake`), zstd 1.5.7 (`cmake/FetchZstd.cmake`),
  Public Suffix List (`resources/publicsuffix`, `cmake/PublicSuffixList.cmake`).
- **Branding**: Chromium's locale paks are rewritten "Chromium" → "Veyra" at build time (`tools/brand_paks.cc`).
- **Mac**: see `docs/MAC_BUILD.md`; clang treats warnings as errors (unused lambda captures, copies in range
  loops, unused functions fail the Mac build even when MSVC is fine).

## 4. Testing

- **Unit**: `ctest --test-dir <build dir>` (one gtest binary, ~1475 tests). `HistoryStore.SuggestIsFastOnLargeHistory` is a timing
  test that can fail on a busy machine; rerun (`SoundsPlayer.*` no longer use wall-clock limits, 0.3.9).
- **End-to-end** (need a dev build; open windows; temp profiles; see `tests/README.md`):
  - sync: `tests/sync/sync_e2e.ps1 -ExePath <exe> -Server http://100.74.232.97:8788/` (60 checks; creates and
    deletes a `veyratest-*` account), `sync_tabs_e2e.ps1` (tabs from other devices + send tab), `sharedgroups_e2e.ps1` (mirrored tab groups, SYNC-018: two instances, 54 checks), `sync_rotation_e2e.ps1`,
    `sync_keystore_e2e.ps1` / Mac `sync_keystore_e2e_mac.sh <server>` (refused keystore keeps the enrollment + "Try again"; lost keys remove the old enrollment
    after sign-in; test switch `--veyra-keystore-locked-test` + `<user data>/keystore-locked.test`).
    Wait ~70 s between sync scripts (server rate limit on anonymous requests). Throwaway servers:
    `docker run --rm -d --name veyra-sync-test-<x> -p 100.74.232.97:<port>:8788 veyra-sync:0.2.1 …` on the mini PC.
  - passwords: `tests/passwords/passwords_e2e.ps1 -ExePath <exe>` (73 checks), Mac `passwords_e2e_mac.sh`.
  - windows/tabs: `tests/window/lasttab_e2e.ps1` (+ `_mac.sh`), `tests/window/mac_input_e2e_mac.sh` (Mac real-input
    path via posted NSEvents), `tests/tabs/tabs_e2e.ps1`, `sidebarnav_e2e.ps1`, `tests/window/footer_e2e.ps1` (footer layout, offline pill, `-ShotsDir`), self-tests `--veyra-self-test`, …
  - vault: `tests/vault/vault_e2e.ps1 -ExePath <exe> -Server <throwaway 0.3.0>` (64 checks; two devices, uploads up to `-BigMB` MB byte-compared, rename and note conflicts, trash, Stash with a 5 s lifetime, the vault page and viewer, footer and popover; creates and deletes a `veyratest-*` account). Throwaway server: `git archive HEAD:server/veyra-sync` to `/tmp/<dir>/src` on the mini PC, `docker build --build-arg VERSION=0.3.0 -t veyra-sync-test-<x> .`, `docker run --rm -d --read-only --cap-drop ALL -p 100.74.232.97:<8790-8799>:8788 -e VEYRA_STASH_MIN_TTL=5 -e VEYRA_VAULT_RESERVE=1GiB -v /tmp/<dir>/{data,vault,stash}:/{data,vault,stash}` (folders 65532, mode 700); remove container, image, folders afterwards. Go tests: `go test ./... -race` in a golang container on the mini PC; vectors `server/veyra-sync/vaultcrypto/testdata/vectors.json` (`verify_libsodium.py` in a python container).
  - privacy/security: `tests/privacy/selftest_offline.ps1`, `tests/security/check_test_code.ps1` (test switches
    absent from release binaries), `scan_forbidden_switches.ps1`.
- **Run everything** (0.3.7): Windows `powershell -File tools\test\run_all_win.ps1 [-Only a,b] [-ExePath <dev exe>] [-LogDir <dir>] [-UserPrefix veyratest-<name>]` (logs `<suite>.log` UTF-8 + `summary.txt`, default `E:\veyra_wt\e2e30`; live-sync suites spaced 70 s; `agent_tools_srv` reported SKIPPED when no server answers on `:8791`; see `tests/README.md`), Mac `tools/test/run_all_mac.sh` (copy to the Mac, `ONLY="a b"`; logs in `/tmp/e2e37/`); both use the dev build of main (`E:\veyra_wt\main_dev`, Mac `~/veyra` built by `tools/test/mac_build_main.sh`). Expected: on the Mac, full screen, the Quick Wheel trackpad checks and (seen 2026-12-17) clipguard fail while the Mac's screen is locked (check: `ioreg -n Root -d1 -a | grep -A1 CGSSessionScreenIsLocked`); `agent_tools_srv` needs a throwaway sync server on `:8791` (see vault above); Background tabs and hidden pages (palette test second window, Quick Wheel overlay, agent_tools reader view / Pomodoro) can stall for a minute while other builds keep the PC at 100 % CPU: run the e2e suites when no build runs. NetLog checks allow `dns.quad9.net` (secure DNS default).
- **Lesson learned (2026-11-26)**: tests that drive pages over CDP bypass the OS input path. The Mac version
  passed everything yet real clicks/typing were dead. For input-related work, test through the OS event path
  (posted NSEvents on Mac) and ask the owner to check by hand.
- Before telling the owner "it works": build the merged `main`, run the relevant e2e scripts yourself, check
  the live server state if sync is involved.

## 5. Releasing and updates

**Flow** (details `docs/RELEASE.md`):

1. Changes merge into `main` during the day.
2. Bump `project(veyra VERSION x.y.z …)` in `CMakeLists.txt` and write `tools/release/notes/x.y.z.txt`
   (sections: Changes, Security fixes, Known gaps, Status changes).
3. Build + test the merged `main` on Windows (and the Mac if Mac code changed).
4. When the owner says **"ship"**, Claude checks the owner's Veyra is closed and runs `tools\release\ship.ps1` in its own process
   (`powershell -NoProfile -ExecutionPolicy Bypass -File tools\release\ship.ps1 > E:\veyra_wt\tmp\ship<v>.log 2>&1`, in the
   background; CLAUDE.md rule 2), then checks the feed and pushes
   (~30–40 min): `release.ps1` builds the win-x64-release preset on the custom CEF, runs checks and the
   self-test, packages, signs the manifest with the Ed25519 key (only ship.ps1 reads it; never by hand), `publish.ps1` copies to
   `root@192.168.100.98:/mnt/data/veyra-feed` (packages first, manifest last), then it checks the feed serves
   the new version. Installer: `dist\veyra-setup-<version>.exe` (the `dist` folder is wiped every ship).
   **At the same time over ssh the Mac part** (`tools/release/mac_release.sh`): builds mac-arm64-release in
   `~/veyra-release`, runs the unit tests, packages Veyra.app and refreshes `~/Desktop/Veyra-<v>-macOS.dmg`; the PC
   signs both manifests and publishes `windows-x64/` and `macos-arm64/`. **Commit before shipping** (the Mac builds
   HEAD; ship.ps1 stops on uncommitted tracked changes). `-SkipMac` = Windows only, `-DryRun` = throwaway key, nothing
   published. If the Mac is unreachable or fails, ship.ps1 asks whether to publish Windows only.
5. Installed copies check a few seconds (about 4 s) after every launch, then every 6 h (or Settings → Updates →
   Check now), download in the background and show **Restart to update**; from 0.2.9 also a quiet **Update** pill in
   the sidebar footer and **Update now** in Settings → Updates (one click restarts into the new version). Clients refuse unsigned or altered manifests/packages. Copies older than 0.2.0
   had no default feed: enter `http://100.74.232.97:8787/` in Settings → Updates once.
   Mac: the same, then the helper `veyra-updater` swaps `/Applications/Veyra.app` (atomic swap), keeps the old
   bundle and rolls back after 3 starts without a health mark (log `~/Library/Application Support/Veyra/Updates/updater.log`).
6. **Mac**: updates itself from **0.2.3** on (Veyra's own updater, ADR-0004; 0.2.3 was installed by hand on 2026-11-28). If a manual install is ever needed again:
   on the Mac (only if `pgrep -x Veyra` is empty) `ditto …/Veyra.app /Applications/Veyra.app.new && rm -rf /Applications/Veyra.app && mv /Applications/Veyra.app.new /Applications/Veyra.app`,
   then `lsregister -f -R -trusted /Applications/Veyra.app`. Releases from 0.2.4 on carry a stable self-signed
   signature (`tools/release/mac_sign.sh`), so the Keychain keeps trusting updates; the first update after 0.2.3 may
   ask for the keychain password once.

Versions: 0.1.0 (first install, 2026-11-25) · 0.1.1 (prepared, never shipped; folded into 0.2.0) · 0.2.0 (sync,
passwords, round-10 follow-ups) · 0.2.1 (two-step sign-ins, last tab closes window, Mac input fix; 2026-11-26) · 0.2.2 (crash fix, collapsed rail, synced tabs in the sidebar; 2026-11-26) · 0.2.3 (Veyra Vault + Stash, Mac auto-updates, background tabs, dark-theme canvas; shipped
2026-11-28 for Windows and Mac; server veyra-sync 0.3.0) · **0.2.4** (round 15: Mac GPU back, links open in a new tab
(setting), Mac right-click menus, keystore refusals keep the enrollment, stable Mac signature, stepped sidebar
animations) — shipped 2026-12-01 (Windows and Mac, separately: `ship.ps1 -SkipMac`, later `-SkipWindows`; run by
Claude at the owner's explicit request while the owner was away, a one-time exception to the signing-key rule) · **0.2.5** (design v2 "Quiet precision", ambient mute, tabs open below their page, updates checked 20 s after start, Mac video menu and find bar, save as asks) — shipped 2026-12-05 for Windows and Mac by Claude at the owner's explicit request (one-time exception to the signing-key and push rules). The Mac had stayed on 0.2.3: it checked 3 min after start and the owner only opens it for a few minutes; 0.2.3 still has the 3-min check, so it needs one longer run or Settings → Updates → Check now. Run ship.ps1 in its own process (`powershell -File … > log 2>&1`): redirecting it with `*>` inside a PowerShell session turns vite's stderr warnings into errors and stops the release. · **0.2.6** (14 live backgrounds from the update feed, new tab background sync, profile pictures, "Sync is paused" card, sidebar hairline) — shipped 2026-12-05 for Windows and Mac by Claude at the owner's explicit request (again a one-time exception to the signing-key and push rules). Live background files live in `/mnt/data/veyra-feed/backgrounds/` (published with `tools/release/publish_backgrounds.ps1`; ship.ps1 leaves that folder alone); sources and encodes in `E:\veyra_wt\backgrounds`. · **0.2.7** (14 new still-camera live backgrounds, 25 in all; Street under Mt. Fuji, Snowfall in the pines and Mountain fog removed because their camera moved) — shipped 2026-12-05 for Windows and Mac by Claude at the owner's explicit request (one-time exception to the signing-key and push rules). The owner wants every live background with a still camera: check new clips for camera motion (blurred SSIM against the first frame at several times, plus a contact sheet). Dev builds have no update server, so real-feed tests pass `--veyra-update-feed=http://100.74.232.97:8787/`. · **0.2.8** (built-in translation Arabic↔English: Bergamot on the device, models from `/mnt/data/veyra-feed/translation/` via `tools/release/publish_translation_models.ps1`, optional AI key in the keystore; mirrored tab groups SYNC-018; tab hover cards, multi-select, duplicate notice, focus mode; reading list + reader view; Shields v2 with Veyra's own scriptlets and the element picker; 5 non-AI still-camera backgrounds, 30 in all) — shipped 2026-12-07 for Windows and Mac by Claude at the owner's explicit request ("I allow it this time"; one-time exception to the signing-key and push rules). Built by 5 helpers in parallel worktrees, merged `--no-ff`, then the merged main tested on both machines. The owner wants new backgrounds made by people, not AI: Pixabay search cards mark AI uploads with `[aria-label="AI"]`. · **0.2.9** (color palettes and gradients THM-014; translation word card shows the word's own meaning TRN-006; Shields pop-up guard SEC-023, filter lists by address SHLD-002, "Hidden · Undo" SHLD-007; undo tab changes TAB-016, ghost tabs TAB-017, shorter titles TAB-018, Mac hover pictures via ScreenCaptureKit own-process capture; universal clipboard SYNC-019 on PlainRecord field 20; usage meters MEM-008; reading list widget NTP-004; extension menu EXT-011 (Windows); smart downloads DL-008/009; intent search UI-023; update check on every launch UPD-001; sidebar peek pushes the page aside VT-002) — shipped 2026-12-08 for Windows and Mac by Claude with the owner's permission given for this release ("when finish I allow you to build ship it all"; one-time exception to the signing-key and push rules, like 0.2.8). 5 helpers in parallel worktrees, merged `--no-ff`, merged main tested on both machines. The Mac screen was locked during all tests: Mac hover pictures, Mac Cmd+Z and the Mac's own-copy clipboard rule are not yet checked. · **0.3.0** (workspace tabs from the sidebar right-click menu: Kanban WRK-002, Canvas WRK-003, Mind map WRK-004, Dashboard WRK-005 with browser-side fetch, Pomodoro WRK-006 on workspace.db WRK-001; tabs restored by default SES-001/STR-001; crash notice + "Save report" zip REL-011; ambient mixes sync AMB-011 on PlainRecord field 21; pinned tabs sync SYNC-050; Mac privacy usage texts (the Google sign-in passkey offer touched Bluetooth and macOS ended Veyra); rename fix; page full screen keeps window full screen; internal pages may reload themselves; Mac builds copy ui/ on every build) — shipped 2026-12-09 for Windows and Mac by Claude with the owner's permission for this release ("I allow you also to do build and ship this time"; one-time exception to the signing-key rule; not pushed). 6 helpers in parallel worktrees (the Dashboard helper started after the first finished), merged `--no-ff`, merged main tested on both machines (all suites pass; a few known-flaky ones needed one rerun). · **0.3.1** (profiles with "newtab" stored move to "restore" once, session schema v9: the Settings page had saved the old default with any startup edit, so the owner's PC kept opening a new tab page) — shipped 2026-12-09 for Windows and Mac by Claude at the owner's request ("Yes, ship and push"), pushed. · **0.3.2** (Quick Wheel hold-right-click radial menu, invisible auto-hide sidebar, close goes to the last used tab, last tab keeps the window, never-sleep tabs, tabs only removed by the user with crash-loop asleep restore (session schema v10/v11), Recent / Recently deleted workspace documents, Kanban/Mind map/Canvas/Dashboard/Pomodoro round 2, Mac reddit crash fixed by blocking FedCM on the Mac, AppKit "reopen windows?" alert off) — shipped 2026-12-11 for Windows and Mac by Claude while the owner slept, at the owner's request ("When finish start the build, push and ship, I allow you this time"); 5 helpers plus 2 follow-ups, all suites pass on both machines (Mac full screen blocked by the locked test screen; a pre-round build fails it the same way), pushed. · **0.3.3** (Mac trackpad: rest two fingers for the hold time to open the Quick Wheel, slide to choose, lift to run; read from scroll-event phases, no added scroll latency) — shipped 2026-12-11 by Claude at the owner's request ("Push and ship"); its 2 trackpad scroll checks fail only while the test Mac's screen is locked (the helper's build passed them unlocked and fails them locked too), pushed. · **0.3.4** (Agent Connector: Claude Code and the Claude app can use Veyra through a local MCP server, 118 tools for pages, tabs and every Veyra feature, approval cards, Claude's own window, Settings > Claude & agents; ADR-0014) — shipped 2026-12-11 by Claude at the owner's request ("Ship it when done, push too"), pushed. · **0.3.5** (live background library: 63 still-camera clips in 8 mood collections, search, hover previews, only the clip in use stays downloaded; built-in VPN: WireGuard configs from any provider, per-profile SOCKS proxy to the Rust engine veyra-vpn, kill switch, DNS and WebRTC through the tunnel, Settings > VPN, ADR-0015; privacy PRIV-021..023; security round S1-S5, S12 (per-page event routing: a page gets only its own features' events, internal_pages.cc PageEventDeliveryFor; new pages that listen for events need a rule there); perf: idle connector thread, brand paks tool not packaged) — shipped 2026-12-12 by Claude at the owner's request ("Ship it when done, push too"), pushed. 7 helpers; merged main tested on both machines (Mac screen locked: full screen, trackpad, and the flaky Mac shields_v2 first-start and tabsplus drag checks pass on some runs only). Build fix: cargo gets RUSTC/RUSTDOC next to cargo (Homebrew rustup on the Mac has no ~/.cargo/bin). · **0.3.6** (owner decisions on the 0.3.5 audits: fingerprint protection PRIV-018, Standard by default, per-site, per-launch noise on canvas/WebGL/audio readouts plus capped hardwareConcurrency/deviceMemory, native CEF functions installed at OnLoadStart in every frame, session key in the Shields renderer policy; Clear browsing data also removes Chromium's hidden visited-site lists at the next start (PRIV-022, marker Veyra/clear-host-lists.pending); "Reading Vault and Stash content" Ask by default for Claude (AGT-031, S6); risky downloads held only with a real signal, multiple-downloads prompt, antivirus removals shown (DL-010, S7: Chromium's own dangerous-download hold does not run under CEF)) — shipped 2026-12-13 by Claude at the owner's request ("Ship push latest"), pushed. 4 helpers; merged main tested on both machines (Mac screen locked: full screen, trackpad; flaky Mac shields_v2 first start and a one-off FedCM check). · **0.3.7** (security round: secure DNS on by default with Quad9 SEC-022 (`app/features/privacy/secure_dns_startup.cc`, a user choice or policy is kept); local phishing / malware lists SAFE-001/003 (malware-filter lists, matched on the device, `veyra://dangerous/`, ADR-0016); optional HTTPS-Only SEC-020 (`veyra://insecure-site/`); "Cookies" also clears site storage HIS-003 (live via CDP + `Default/Veyra/clear-site-data.pending` at the next start); CRLSet + CT log list from the own feed PRIV-004 (ADR-0017; Chromium's component updater points at refused `127.0.0.1:9`; the mini PC `veyra-certdata` container refreshes `/mnt/data/veyra/feed/certdata/` every 6 h); pop-up guard honours Site settings Allow. UI: Quick Wheel beam to the chosen item; submenus open on hover UI-052 (`ui/src/lib/submenu.ts`, `Flyout.svelte`); new tab: 6 more layouts NTP-008, 11 clock faces NTP-009, favorite live backgrounds NTP-010 (synced pref `newtab.liveFavorites`). Fixes: Mac crash in Claude's get_page_info (a CEF child value used after its parent died: copy values out of CDP replies), sound effects off by default (once also for existing profiles, `sounds.defaultOffApplied`)) — shipped 2026-12-14 for Windows and Mac by Claude at the owner's request ("Ship now, I allow you"), pushed; from then on CLAUDE.md rule 2: "ship" means Claude ships and pushes. 7 helpers; merged main tested on both machines (all Windows suites pass; Mac all but full screen and the wheel trackpad checks, which fail only because the test Mac's screen was locked). Owner deferred the cloud Mac for H.264 (YouTube live on the Mac). · **0.3.8** (clipboard command warning SAFE-004, ADR-0018, `app/features/clipguard/`: after the owner hit a fake Cloudflare "ClickFix" page on `neverssl.co`, a page's copy is rated on the computer (`core/command_check.h`); hidden commands are removed from the clipboard with a red tab notice (Leave this site / Put it back) and the page leaves and may not re-enter full screen; install commands get an amber notice; copies in Veyra's own UI are told apart by the last focused browser (`VeyraWindow::OnGotFocus`); the clipboard watch (`clip_platform`) now has several listeners; the universal clipboard never shares dangerous text; Settings → Privacy and security → Clipboard commands) — shipped 2026-12-14 by Claude at the owner's request ("when done ship it"), pushed. 1 helper; merged main tested on both machines (clipguard 50/50 Win + Mac; the Mac full screen suite failed only while the test Mac's screen was locked). · **0.3.9** (Shields first start: tabs wait at most 2 s for the engine on a fresh profile (`Feature::ReadyForTabCreation`, `VeyraWindow::StartNextTabCreation`); tab drag press race (`ui/src/lib/tabDrag.ts` `dropPending`); Mac Chrome-style tabs as their own child windows, opt-in with `--veyra-chrome-tabs` (ADR-0002 macOS, `app/core/tab_browser.cc`, `app/platform/mac/tab_host_mac.mm`), Alloy stays the Mac default; private-window disk check reads each file's own stamp (the `newtab.db-wal` false alarm); test debts: self-test, palette, Quick Wheel, https_only, SoundsPlayer, `run_all_win.ps1` options) — shipped 2026-12-15 for Windows and Mac by Claude at the owner's word ("Ship it"), pushed. 3 helpers; merged main tested on both machines (all suites pass except the Windows window suite's minimize check, which depends on the PC's state; Mac Chrome-style tabs not hand-checked and their full-screen fix not seen, because the Mac was locked). · **0.3.10** (Mac updater: the Claude app's `Veyra --mcp-stdio` relays no longer count as Veyra running, and a hand-off that cannot install opens Veyra again; `veyra_updater_mac.cc` `IsStdioRelay`, `update_e2e_mac.sh` F/G) — shipped 2026-12-15 for Windows and Mac by Claude at the owner's word ("Yes, both"), pushed. The owner's Mac had stayed on 0.3.6 since 2026-12-13 and clicks on Veyra opened nothing: two relays started by the Claude app blocked every update. With the owner's OK Claude stopped the two relays; the next click installed the staged 0.3.8. Copies before 0.3.10 still need the Claude app quit once to update. update_e2e_mac: A-F pass on the Mac; G (opens Veyra again) passed in the 0.4.0 run (2026-12-17). · **0.4.0** (split view WS-001 and link preview (Shift+click, `veyra://preview/`), session v13; Spaces WS-002 (session v12, PlainRecord field 22, sidebar dots, Ctrl+Alt+arrows) and tab cleanup TAB-013; commands from the address bar OMN-011 and custom shortcuts KEY-002 (`shortcuts.win/mac`, the Mac menu follows them); seven themes THM-007, system accent THM-004, density UI-008, motion, Quick Wheel and submenu links; screenshot tool PG-007 (Mod+Shift+X); import from Chrome/Edge/Brave IMP-001..003 (no passwords read); welcome screen ONB-001; Mac menu bar UI-051/OSM-001, swipe between pages OSM-002, Touch ID grace OSM-004; task manager MEM-007 (Shift+Esc); page full screen keeps the keys with the page) — shipped 2026-12-17 for Windows and Mac by Claude while the owner slept, at the owner's word ("when finish you can build ship and push"), pushed. 6 helpers (Opus, high) in worktrees; splitview and commands merged main into their branches themselves before the lead merged them. Merged main tested on both machines: every Windows suite passes (62; agent_tools_srv skipped, no throwaway server); on the Mac every suite passes except full screen and the 2 wheel trackpad checks (screen locked) and clipguard (22 fails: the guard sees no copy while the test Mac is locked; a 0.3.9-era build fails the same way). The owner's YouTube report (first click on a video does nothing) was not reproduced with CDP or posted Win32/NSEvent clicks; the full-screen focus fix may or may not be it.

Giving Veyra to someone: Windows `veyra-setup-<v>.exe` (SmartScreen: More info → Run anyway; no code-signing
certificate); Mac `.dmg` (not notarized: right-click → Open, or `xattr -dr com.apple.quarantine /Applications/Veyra.app`).
Sync and updates need the owner's tailnet until the VPS move.

## 6. Veyra Sync

**What it is**: end-to-end encrypted sync of profiles, bookmarks, history (+ delete rules), settings, open tabs,
send-tab messages and passwords between the owner's devices, through the owner's own server. The server stores only
ciphertext + routing metadata (usernames, device names, record counts/sizes and times are visible to it).

- **Contract**: `docs/SYNC_PROTOCOL.md` (v1, incl. accounts §3.7/§7.x) + `docs/SYNC_ACCOUNTS_SPEC.md`; Go reference
  client and test vectors (`server/veyra-sync/synccrypto/testdata/vectors.json`) are the arbiter.
- **Crypto**: libsodium. Random 256-bit Account Root Key (ARK) per account; per-collection keys via HKDF-SHA256;
  records sealed with XChaCha20-Poly1305 bound to (collection, record ID, version, epoch); keyed-hash record IDs;
  padding + zstd. A separate **vault key** for passwords. Devices authenticate with Ed25519 (1-hour bearer tokens).
- **Account**: username + password. The password never leaves the device: Argon2id (256 MiB) derives a key that
  wraps the ARK (login slot) and an Ed25519 login key whose public half the server stores. A generated
  **recovery key** (shown once as a recovery kit) also wraps the ARK (reset a forgotten password). Pairing with a
  code + 6-digit comparison is an alternative way to add a device. Removing a device can rotate keys (new ARK,
  epoch+1, new recovery kit) so it is locked out of future data.
- **Profiles**: one account per install holding several profiles; per-profile collections are named
  `<type>_<sync id>` (e.g. `bookmarks_k7q29xmd`); account-wide: `profiles`, `send_tab`.
- **Client** (`app/features/sync`): `core/` (protocol crypto, protobuf codec, HLC, SSE, `sync.db` with outbox, engine,
  account flows, rotation) + `cef_env` (CefURLRequest, no cookies/cache) + `sync_service` (process-wide) +
  Settings → Sync UI + `veyra://sync-internals`. Adapters per data type in `app/features/sync/collections`
  (merge rules §13/§13.1, deterministic simulation tests). Local state: `<User Data>\Veyra\sync.db`; keys in the
  OS keystore (DPAPI files `<User Data>\Keystore`, Keychain on Mac).
- **Server** (`server/veyra-sync`, deployed 0.2.1): Go + SQLite WAL, protobuf/protojson over `/v1`, SSE events,
  registration `open` (tailnet only), lockouts (10 failed sign-ins / 15 min per username), daily verified backups
  (03:30 UTC, 30 kept, same disk). Admin: `docker exec veyra-sync veyra-sync admin accounts|devices|stats|backup|…`
  (full list in `server/veyra-sync/README.md`). Deploy = build the image in `/opt/veyra/sync`, backup first,
  `docker compose up -d`, check `/healthz` and a round trip.
- **Owner's real account**: exists (2 devices: PC + Mac). Never delete or modify it; test accounts are
  `veyratest-*` and must be deleted after tests (`admin accounts` should list only the owner's).
- **UI**: Settings → Sync (create account / sign in / devices / change password / recovery / per-profile and
  per-type switches); menu or palette → Tabs from other devices; tab/page/link menu → Send to device.

## 6a. Veyra Vault and Stash

- **What**: one end-to-end encrypted Vault per sync account (files, folders, notes, links; tags, trash 30 days, versions) and a Stash for quick sharing between devices (items expire, default 24 h). Contract: `docs/VAULT_SPEC.md`, ADR-0013, bridge `docs/bridge/vault.md`.
- **Server** (`server/veyra-sync` 0.3.0): same server, accounts and tokens as Sync; `vault.db` + encrypted 4 MiB chunks under `/mnt/data/veyra/vault` and `/stash`; daily vault.db snapshot 03:40 UTC (content files are NOT backed up: owner decision D-2, off-disk backup); admin `docker exec veyra-sync veyra-sync admin vault stats|usage|quota|gc|scrub|backup|verify|reconcile`; reference client `veyra-sync-client vault-smoke`. Deploy steps: `server/veyra-sync/README.md` "Vault and Stash" (backup first, `chown 65532:65532` + `chmod 700` the two folders once).
- **Client** (`app/features/vault`): core (crypto, chunk layout, name rules, index.db + FTS5, transfers, engine with outbox/CAS/keep-both, change feed + SSE `topics=vault`), `vault_service` (one per install), `vault_feature` / `stash_feature` bridge, `veyra://vault-file/` viewer (decrypts on demand, Range, allow-listed types, no bridge), Windows clipboard (Mac stub). Local data `<User Data>/Veyra/vault/` (`index.db`, `cache/`, `spool/`), keystore item `vault.local`.
- **UI**: `veyra://vault/` (`ui/src/pages/vault`, its own Vite build, 70 KB budget nearly full), Stash button + popover in the sidebar footer (`ui/src/components/stash`, lazy), Settings → Vault & Stash. Dev mock: `?vault=<preset>`.
- **Known limits v1**: Chrome-style tabs get no native drop events (the vault page uploads drops in slices); sharing links are v1.5; Mac clipboard images (TIFF) not pasted.

## 6b. Connecting Claude (Agent Connector)

Veyra can be driven by Claude through MCP (`docs/bridge/agent.md`, ADR-0014, AGT-*). Off by default.

1. Veyra → Settings → **Claude & agents** → turn on "Let Claude use Veyra".
2. Claude Code: press **Copy command** and run it once in a terminal (it is
   `claude mcp add --scope user --transport http veyra http://127.0.0.1:47615/mcp --header "Authorization: Bearer <key>"`).
   Check with `/mcp` in Claude Code: veyra should show connected. Claude desktop app: **Copy configuration** into
   its MCP config (it runs `Veyra --mcp-stdio`, no key needed).
3. By default Claude works in its own window (title "Claude ·", glow, pill with **Stop**) behind yours; sensitive
   steps show a card in the sidebar. Stop (pill or Settings) ends everything and turns the connector off.

New key (Settings) signs every client out: copy the command again. Tests never use a Claude account: they use the
official MCP SDKs (`tests/agent`).

## 7. Passwords

`app/features/passwords`: per-profile vault `passwords.db` (password/notes/history sealed under the vault key
from the OS keystore), renderer watch captures sign-ins (trusted events only, shadow roots, two-step
identifier-first flows), save/update prompts, fill only after the user picks an account in the sidebar key
button's chooser (origin checked in the browser: exact or same-site by the Public Suffix List, never https→http,
never cross-site frames), generator, Settings → Passwords (reveal/copy/export behind Windows Hello / Windows
password or macOS LocalAuthentication), CSV import/export, import guide. Chromium's own password manager and form
autocomplete/address autofill are switched off (`app/core/profile_hub.cc`). Syncs through `PasswordSyncSource`
(`password_sync_source.h`).

## 8. macOS specifics

- Window = CEF Views (Chrome style) frameless window with a native frame (traffic lights); tabs = Alloy child
  views in a container next to the Views content view (`app/platform/mac/tab_host_mac.mm`). Mouse presses into
  pages need the `shouldIgnoreMouseEvent:` override there, keyboard focus is handed between sidebar and page
  explicitly (`--veyra-mac-input-test` guards this; it replaces a private Chromium method — recheck after CEF updates).
- Closing the last window quits (setting "Keep Veyra running when its last window closes", off by default).
- Missing on Mac: Chrome-style tabs (permission prompts, print preview; the find bar is Veyra's own since round 16),
  H.264 codecs (needs a custom CEF build on a bigger Mac), default-browser setting, notarization (releases have a
  stable self-signed signature from 0.2.4; dev rebuilds stay ad-hoc).

## 9. How we work

- **Owner**: builds Veyra for their own use; wants short, simple, direct explanations and the exact
  command to paste. Often on Remote Control from a phone: end with the question + choices in text.
- **Batches**: small fixes/features accumulate on `main`; one version + one `ship.ps1` sends them all.
- **Helpers**: ≤ 5 Opus subagents (effort high), worktree isolation, non-overlapping scopes; shared contracts
  written first (headers/specs) when parallel work must fit together (e.g. round 11: `crypto.h`,
  `collection_adapter.h`, `password_sync_source.h`); each brief repeats the hard rules; review, merge
  `--no-ff`, resolve doc conflicts keeping both sides' facts; build + test merged `main` before reporting.
- **Honesty**: say what was not verified (human-only checks, live sites, Mac real-run Keychain). Correct mistakes
  openly (e.g. a wrong "bookmark bug" diagnosis on 2026-11-26 was retracted after checking the data).

## 10. History (short)

- **Phase 1** (foundation) and **Phase 2 rounds 1–9**: browser shell, tabs/groups/sidebar, Shields, profiles,
  private windows, palette, new tab page, settings, downloads/history/bookmarks, sleeping tabs, extensions,
  update system design (ADR-0004), privacy/network audits.
- **Custom CEF with codecs** built on E: (ADR-0006), branding paks, pinning.
- **Round 10** (2026-11-25): premium controls, finishes, ambient YouTube sources, recently-closed removal,
  back/forward history menus, menus close on any click, better groups, security/privacy audit
  (`docs/audits/2026-11-25-security-privacy.md`), UI sound effects, sticky New tab, group title options, mini PC
  update feed + `ship.ps1`, 0.1.0 installed, macOS port started over SSH, true fullscreen, tab rename.
- **Round 11** (2026-11-26): Veyra Sync server (Go) with accounts, sync client engine, collection adapters,
  built-in password manager, macOS build of all of it; 0.2.0 shipped.
- **Round 12** (2026-11-26): tabs from other devices + send tab, key rotation, compression, sync-internals,
  metered connections, password gaps (PSL, shadow DOM, Windows Hello, import guide), Mac input fix, two-step
  sign-ins, last tab closes the window, flaky simulation fix; 0.2.1 shipped; Mac `.dmg`.
- **Round 13** (2026-11-26 evening): other devices' tabs in the sidebar (SYNC-011), collapsed rail polish (menus open
  over the page at full width, Expand sidebar button; VT-002), crash on closing a tab while a page dropdown was open
  fixed (found from the owner's Crashpad dumps with `cdb` + the custom CEF's symbols; KNOWN_GAPS #15); 0.2.2 shipped.
- **Round 14** (2026-11-27): mini PC reorganized under `/opt/veyra` + `/mnt/data/veyra` with READMEs (downtime about 1 s per service); Mac auto-updates (UPD-003, ship.ps1 builds the Mac too); background tabs no longer flash (TAB-001); dark-theme canvas for pages without a background (extension popups); **Veyra Vault + Stash v1** (spec → server 0.3.0 → client → UI, five helpers).
- **Round 15** (2026-11-29, after the owner's 0.2.3 report): the Mac had **no GPU** since the Windows-only
  `--disable-features=SkiaGraphite` (Chromium 158 on macOS has no Ganesh path): software compositing, no WebGL
  (new tab scenes dark), YouTube 69–76% frames dropped; now Windows-only, YouTube 1080p60/1440p60/4K60 0–0.1% dropped
  on the M2. Mac tabs (Alloy) get Veyra's own context menu (`app/core/alloy_menu.*`). The Mac showed itself under
  "On other devices": the hand-installed 0.2.3's new ad-hoc signature made the Keychain refuse the sync keys, which
  Veyra treated as lost (signed out → new enrollment): refusals now never sign out/wipe/regenerate (sync, passwords,
  vault), the old enrollment is removed after re-sign-in, old copies of this device are hidden; Mac releases get a
  stable self-signed signature (`tools/release/mac_sign.sh`). Link-click setting TAB-015 (new tab by default).
  Windows video already matched Chrome; sidebar spinners/level bars stepped (PERF-006). Four helpers.

## 11. Troubleshooting notes

- **"Update server not configured"** on an old install: enter `http://100.74.232.97:8787/` once.
- **Mac update didn't apply**: read `~/Library/Application Support/Veyra/Updates/updater.log`; Settings → Updates says why updates are off (outside Applications / translocated / folder not writable).
- **Mac app list shows duplicates**: build outputs must live under `~/VeyraBuilds.noindex`; unregister stale paths with
  `lsregister -u`, re-register `/Applications/Veyra.app` with `lsregister -f -R -trusted`.
- **Inspecting the owner's state** (when the owner reports a sync problem): server collections
  `sqlite3 -readonly /mnt/data/veyra/sync/sync.db 'select name, seq, records from collections;'`; PC local DBs
  with `E:\veyra_wt\tools\sqlite3.exe -readonly`; Mac DBs: copy to `/tmp` first (read-only open fails without
  the `-shm`). Print counts, not usernames or passwords.
- **git worktree removal** with a `ui\node_modules` junction: delete only the junction
  (`[System.IO.Directory]::Delete(path, $false)`), never recursively.
- **Reading the owner's crash dumps**: copy `%LOCALAPPDATA%\Veyra\User Data\Crashpad\reports\*.dmp` to a scratch
  folder, then `cdb.exe -z <dump> -y <custom CEF dist>_release_symbols -c ".ecxr; kn 30; q"` (cdb:
  `C:\Program Files (x86)\Windows Kits\10\Debuggers\x64`). Release `veyra.dll` has no PDB; libcef frames resolve.
- **Vault answers 503 `vault_unavailable`**: the server log says `vault unavailable`: usually `/mnt/data/veyra/vault` or `/stash` not owned by 65532:65532 or not mounted.
- **Python isn't installed** (`python` opens the Store stub): use Node or PowerShell for scripts.
