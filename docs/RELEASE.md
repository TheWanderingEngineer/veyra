# Release pipeline and update signing

How a Veyra release is built, signed, packaged and published, and how the update signing key is handled.
Covers UPD-001..UPD-011 (Windows and, since 0.2.3, macOS), PLT-006, OSW-009. Design and decisions:
`docs/adr/0004-updates-installer-signing.md`. Client bridge: `docs/bridge/update.md`.

Status (2026-11-22): everything below works on Windows 11 against a local feed (`tests/update/update_e2e.ps1`).
**Signing key:** created 2026-11-22 (key id `3b9abefd4fc95b0c`); the private key is kept outside the repository by
the developer. The feed host on the mini PC runs since 2026-11-25 (`server/veyra-feed/README.md`: `http://100.74.232.97:8787/`, Tailscale only, files on `/mnt/data/veyra-feed`); release builds use it as their default update server. macOS updates itself since 0.2.3 (Veyra's own updater, not
Sparkle: see [macOS](#macos-updates-and-releases)). **Not done yet:** OS code signing and notarization (Q-05).

## Overview

**Day to day (Claude runs it when the owner says "ship", CLAUDE.md rule 2):** `tools/release/ship.ps1` does all of the steps below in one command, for Windows and the Mac
(build, checks, self-test, sign with the owner's key, publish to the mini PC, check that the feed serves it). Before
each release: bump the version in `CMakeLists.txt`, write `tools/release/notes/<version>.txt` and commit (the Mac
builds the committed sources). First release: 0.1.0, published to the mini PC on 2026-11-25.

```powershell
& "C:\Users\HDtog\Desktop\Veyra Browser\tools\release\ship.ps1"            # Windows + Mac
& "C:\Users\HDtog\Desktop\Veyra Browser\tools\release\ship.ps1" -SkipMac   # Windows only
& "C:\Users\HDtog\Desktop\Veyra Browser\tools\release\ship.ps1" -DryRun    # try it: throwaway key, nothing published
```

If the Mac cannot be reached (ssh), `ship.ps1` asks before the build whether to continue with Windows only; if the
Mac part fails later, it asks whether to publish Windows only.

```
tools/release/release.ps1                 one command for a release (wraps the steps below)
  1. tools/build.ps1 -Preset win-x64-release  build (UI bundle + browser + launcher + release tool) + unit tests
  2. checks                                    check_test_code.ps1 (no test code in the release veyra.dll),
                                               check_remote_debugging.ps1 (release build starts, no CDP port),
                                               win-x64-dev build + veyra.exe --veyra-self-test (fresh temp profile)
  3. tools/release/package.ps1                 version folder -> package zip -> signed manifest -> installer
  4. tools/release/publish.ps1                 copy dist/feed/ to the feed host (mini PC over Tailscale)
```

UPD-009 lists "OS-sign" and "notarize" between build and package: skipped while builds are unsigned (UPD-010).

## Version

`project(veyra VERSION MAJOR.MINOR.PATCH)` in the top-level `CMakeLists.txt` is the only place the version is
written (UPD-008). CMake generates `out/<preset>/generated/veyra_build_config.h`; the about page (`veyra://about`
= Settings → About), the update client, `veyra_release_tool version` and the package/installer names use it. Bump
it in its own commit before a release. Versions only ever increase: clients never install an older or equal
version, and a version that was rolled back on a machine is never installed there again, so a broken release is
fixed by a new PATCH version, never by re-publishing the same number.

## Signing key

One Ed25519 key pair signs manifests and packages for every channel.

Generate it once, on a trusted machine, **outside the repository**:

```powershell
# after a build (veyra_release_tool.exe is next to veyra.exe)
out\win-x64-release\app\Release\veyra_release_tool.exe keygen `
  --secret X:\veyra-keys\update-signing.key `
  --public resources\update\update_public_key.txt
```

- `update-signing.key` is the private key (`ed25519-secret:<hex>`). Keep it on an encrypted removable drive (or as
  a password-manager attachment) plus one offline backup. It never goes into the repository, the build folders,
  cloud sync folders or CI. `.gitignore` is not a protection: do not create it inside the checkout at all.
- `resources/update/update_public_key.txt` (`ed25519:<hex>`, replacing the `PLACEHOLDER` line) is committed; the
  build embeds it (`cmake/UpdateDeps.cmake` -> `VEYRA_UPDATE_PUBLIC_KEYS`). Builds made before that commit cannot
  verify anything signed by the new key: the first build with the real key must be installed with its installer.
- Placeholder behaviour (builds before 2026-11-22): no trusted key, every manifest/package/installer payload is
  rejected, Settings → Updates says "this build has no update signing key". The real key replaced it on 2026-11-22.
- Rotation: add the new key as a second `ed25519:` line, release a version signed with the **old** key, then sign
  with the new key and drop the old line in a later release.
- If the private key is lost: publish nothing more under it; install a build with a new public key by hand on each
  machine (there is no other recovery, by design).
- If it leaks: treat every install as compromised until a build with a new key is installed by hand.
- Test keys: `tests/update/update_e2e.ps1` generates a throw-away key per run. Only builds configured with
  `VEYRA_UPDATE_TEST_HOOKS=ON` (presets `win-x64-dev`, `win-x64-debug`, `mac-arm64-debug`) accept the extra key file
  (`--veyra-update-test-key`), the version override and the fast test schedule; `win-x64-release` and
  `mac-arm64-release` compile that code out. `package.ps1` warns when packaging a test-hook build: never publish one.

## Binary hardening (BLD-007)

Every Veyra binary is built with ASLR (`/DYNAMICBASE`, `/HIGHENTROPYVA`), DEP (`/NXCOMPAT`), Control Flow Guard
(`/guard:cf`, compile and link; the Shields crate with `-C control-flow-guard`), `/GS` and `/CETCOMPAT`
(`cmake/VeyraHardening.cmake`). `veyra.exe` is CEF's prebuilt bootstrap and carries the same flags. Before
publishing, run `tests/security/check_hardening.ps1 -BinDir out\win-x64-release\app\Release` (CI runs it too).

**macOS (documented, not built yet):** the release `.app` and its helper apps must be signed with the Hardened
Runtime (`codesign --options runtime --timestamp`, entitlements limited to what CEF needs:
`com.apple.security.cs.allow-jit` for V8 in the helpers, no `disable-library-validation` unless a plug-in needs it)
and notarized; Clang builds already use `-fstack-protector-strong` and PIE. Verify with
`codesign -dv --verbose=4 Veyra.app` (flags must include `runtime`).

## Building and packaging (Windows)

```powershell
powershell -File tools/release/release.ps1 -SecretKey X:\veyra-keys\update-signing.key -Channel stable `
  -NotesFile release-notes.txt [-Critical]
```

or step by step:

```powershell
powershell -File tools/build.ps1 -Preset win-x64-release
powershell -File tools/release/package.ps1 -SecretKey X:\veyra-keys\update-signing.key -Channel stable -NotesFile notes.txt
```

`package.ps1` output in `dist/`:

| File | What |
|---|---|
| `dist/feed/windows-x64/veyra-<v>-windows-x64.zip` | update package: zip (deflate) of one `app\<v>\` folder (browser, CEF, resources, `THIRD_PARTY_NOTICES.md`); reproducible (sorted entries, fixed time stamps) |
| `dist/feed/windows-x64/<channel>.json` | signed manifest for that channel |
| `dist/veyra-setup-<v>.exe` | per-user installer: launcher + package + signed trailer |

The version folder excludes build-only files (`*.pdb`, `*.lib`, `veyra_set_icon.exe`, the release tool); the
launcher (`veyra_launcher.exe` in the build folder) becomes `veyra.exe` in the install root. `package.ps1` checks
its own output with `veyra_release_tool verify` (with the embedded key, or `-PublicKey`).

### Release notes (UPD-007)

`-NotesFile` is plain text (≤ 8 KB including the header `package.ps1` adds: Veyra, CEF and Chromium versions).
Use `tools/release/release-notes-template.txt`: changes, security fixes (with CVE IDs from the Chromium release),
known gaps, status changes (Experimental → Implemented). The notes are inside the signed manifest and shown in
Settings → Updates.

### Critical releases (SEC-043)

`-Critical` marks the manifest: clients show a warning-coloured "Restart to install security update" prompt in the
sidebar besides the menu item. Use it for Chromium security releases fixing High/Critical issues (7-day SLA) and
for in-the-wild exploits (72 hours). CEF upgrade procedure (UPD-011): new CEF branch -> pin in
`cmake/cef_version.cmake` -> build -> full test suite (unit, self-test, profile test, Shields and privacy scripts,
update e2e) -> Dev channel for at least 2 days (unless emergency) -> Stable.

## Manifest and package format

See ADR-0004 decision 6 and `app/services/update/manifest.h`. In short:

```
veyra-signed-manifest-v1 <key id> <base64 Ed25519 signature over "veyra-manifest-v1\n" + JSON>
{ "format": 1, "product": "veyra", "platform": "windows-x64", "channel": "stable", "version": "0.2.0",
  "cef": "...", "chromium": "...", "published": "2026-11-22T10:00:00Z", "critical": false, "notes": "...",
  "package": { "file": "veyra-0.2.0-windows-x64.zip", "size": 200710282, "sha256": "...", "signature": "..." } }
```

`veyra_release_tool` (built with the browser) writes and verifies exactly what the client checks:

```
veyra_release_tool version | build-info
veyra_release_tool keygen --secret <file> --public <file> [--force]
veyra_release_tool package --dir <version folder> --out <zip>
veyra_release_tool manifest --secret <file> --package <zip> --version X.Y.Z --channel stable|dev
    --cef <v> --chromium <v> [--notes-file <txt>] [--published <ISO>] [--critical] --out <file>
veyra_release_tool verify --manifest <file> [--package <zip>] [--public <file>] [--channel stable|dev]
veyra_release_tool make-installer --launcher <exe> --package <zip> --secret <file> --version X.Y.Z --out <exe>
veyra_release_tool hash --file <file>
```

## Publishing (UPD-005)

The feed is static files on the mini PC, reachable only over Tailscale (no credentials, nothing exposed to the
internet), e.g. a small static-file container in the sync server's Docker Compose stack serving `/srv/veyra-feed`:

```
/srv/veyra-feed/windows-x64/stable.json
/srv/veyra-feed/windows-x64/dev.json
/srv/veyra-feed/windows-x64/veyra-<v>-windows-x64.zip
```

```powershell
powershell -File tools/release/publish.ps1 -FeedDir dist\feed -Target user@veyra-mini:/srv/veyra-feed
```

`publish.ps1` copies the package first and the manifest last (clients never see a manifest whose package is not
there yet). Keep the previous package on the server until clients have moved on. Clients are pointed at the feed
in Settings → Updates → Update server (e.g. `http://veyra-mini.<tailnet>.ts.net:8080/`), or by building with
`-DVEYRA_UPDATE_DEFAULT_FEED=<url>`. Plain HTTP inside the tailnet is acceptable (WireGuard encrypts it and the
Ed25519 signatures are the trust anchor); HTTPS with Tailscale certificates works as well.
**Tested 2026-11-25:** `publish.ps1` against the mini PC with a throwaway-key test release (served correctly, then removed). Real target: `root@192.168.100.98:/mnt/data/veyra-feed` (LAN) or `root@100.74.232.97:/mnt/data/veyra-feed` (Tailscale).

## Installing, updating, uninstalling (what users see)

- Install: run `veyra-setup-<v>.exe` (no admin; SmartScreen warns while builds are unsigned). Installs into
  `%LOCALAPPDATA%\Programs\Veyra`, adds Start menu → Veyra (AppUserModelID `Veyra.Browser`), an "Apps & features"
  entry and the per-user Default Apps registration (http/https, .htm/.html/.pdf/.svg/.webp/..., keys in
  `docs/bridge/defaultbrowser.md`), starts Veyra. Windows 11 lets only the user choose the default browser:
  Settings → Default browser → "Make default" opens Windows Settings → Default apps → Veyra → "Set default".
- Mac: `Veyra-<v>-macOS.dmg`, drag Veyra to Applications (see [macOS](#macos-updates-and-releases)); it updates itself
  from then on. Uninstall: move `/Applications/Veyra.app` to the Bin (browsing data stays in
  `~/Library/Application Support/Veyra`).
- Update: automatic once an update server is set. When a version is ready, the main menu shows "Restart to update"
  (dot on the menu button); Settings → Updates shows status, channel, release notes, "Check now".
- Rollback: if a new version fails to start 3 times in a row (no 30 s of uptime and no clean exit), the launcher
  goes back to the previous version and never installs the failed one again (`launcher.log` in the install root).
- Uninstall: "Apps & features" → Veyra, or `%LOCALAPPDATA%\Programs\Veyra\veyra.exe --uninstall`. Browsing data
  (`%LOCALAPPDATA%\Veyra\User Data`) is kept unless you answer yes to the second question
  (`--uninstall --quiet --delete-user-data` for scripts).

## macOS updates and releases

Built 2026-11-27 (UPD-003). Veyra's own updater, sharing the Windows code: same feed, same signed manifest
(`platform` `macos-arm64`), same package signature, same client schedule, channels, settings and "Restart to update".
Sparkle (ADR-0004's earlier plan) was not used: it would add a second appcast format and a framework, and it relies
on a stable code signature, which ad-hoc builds do not have. Details: `app/services/update/mac_install.h`.

Feed:

```
<feed>/macos-arm64/stable.json                       signed manifest (dev.json for the Dev channel)
<feed>/macos-arm64/veyra-<v>-macos-arm64.zip          package: one Veyra.app/ (links and execute bits kept)
```

On the Mac (per user data root; the owner's is `~/Library/Application Support/Veyra/Updates`):

| What | Who writes it |
|---|---|
| `app/<v>/Veyra.app` + `.veyra-complete` | the browser: a downloaded, verified, unpacked new version; the helper: the previous version (N-1) |
| `pending` | the browser: the staged version |
| `health/<v>` | the browser: this version ran 30 s or quit cleanly |
| `install.state` | the helper: current, previous, trial, trial_launches, skipped |
| `update/` | the browser: download staging |
| `updater.log` | the helper: what it did (local only) |

1. The installed `Veyra.app` checks the feed (20 s after start, then every 6 h), downloads, checks size, SHA-256
   and the package signature, unpacks into `app/<v>/` and writes `pending`. Settings → Updates and the menu show
   **Restart to update**.
2. **Restart to update** (or simply the next start of Veyra while an update waits: `main_mac.mm` hands off before
   CEF starts) starts `Veyra.app/Contents/MacOS/veyra-updater` and quits.
3. The helper waits until no process runs from the bundle, moves the new bundle next to the installed one
   (`/Applications/.Veyra.app.<v>.new`), clears quarantine attributes and **exchanges the two in one atomic rename**
   (`renamex_np(RENAME_SWAP)`; two renames with undo where that is unsupported). The old bundle goes to
   `app/<old>/` for a rollback. It re-registers `/Applications/Veyra.app` with LaunchServices (`lsregister -f -R
   -trusted`; only in /Applications or ~/Applications) and relaunches Veyra with the same arguments.
4. Probation: the new version must write `health/<v>`. A launch that ends without it is retried; after **3** such
   launches the helper exchanges the previous bundle back, marks the version skipped (never installed again) and
   starts the previous one. A version that starts but hangs without crashing is not rolled back (same gap as
   Windows).

Where updates are off (Settings → Updates says why, and no request is made): a copy outside /Applications or
~/Applications (build folders, `not-installed`), App Translocation or a mounted disk image (`translocated`: move
Veyra to Applications first), a folder the user cannot write (`not-writable`).

Code signature: from 0.2.4 on, release bundles are signed with Veyra's own **stable self-signed identity**
(`tools/release/mac_sign.sh`, called by `mac_release.sh`; certificate and rcodesign in `~/veyra-signing` on the Mac,
set up once by `tools/release/mac_signing_setup.sh`). Every piece gets the designated requirement
`identifier "<bundle id>" and certificate root = H"<cert SHA-1>"`, the same for every version, so the Keychain keeps
trusting updated versions (0.2.3 and earlier were ad-hoc signed: a new code hash every version, KNOWN_GAPS #16).
The first update from an ad-hoc build to a signed one may still ask for the keychain password once. Dev builds stay
ad-hoc. The updater does not depend on the signature. Not a Developer ID: no notarization (Gatekeeper still warns for
a downloaded `.dmg`); that is an owner decision ($99/year).

Release flow (`ship.ps1`, Mac part, in parallel with the Windows build): a git bundle of `HEAD` goes to the Mac;
`tools/release/mac_release.sh` updates the clone `~/veyra-release` (outputs `~/VeyraBuilds.noindex/veyra-release-out`),
builds the UI and `mac-arm64-release`, runs the unit tests, checks the build has no update test hooks and embeds the
public key, packages `Veyra.app` (with `THIRD_PARTY_NOTICES.md` in `Contents/Resources`) with `veyra_release_tool
package`, and makes `~/Desktop/Veyra-<v>-macOS.dmg` (older `Veyra-*-macOS.dmg` there are removed). Back on the PC the
package lands in `dist\feed\macos-arm64\`, the Mac's main binary is checked for test code
(`check_test_code.ps1 -TestHooks Off`), the manifest is signed on the PC with `--platform=macos-arm64` (the key
never goes to the Mac) and verified, and `publish.ps1` uploads both platforms (packages first, manifests last).
Nothing installs into the Mac's `/Applications` any more: the installed copy updates itself. The `.dmg` is for
first installs and other Macs.

First install on a Mac (once, by hand): open the `.dmg`, drag Veyra to Applications, open it from there (not from
the disk image). Copies installed before 0.2.3 have no updater: install 0.2.3 by hand once (HANDBOOK 5, step 6).

## Tests

```powershell
# unit tests (part of tools/build.ps1): update_* suites
out\win-x64-dev\tests\unit\veyra_unit_tests.exe --gtest_filter=Update*
# end-to-end, needs a dev/debug build (test hooks) and node.js; ~6 minutes, ~1.5 GB temporary disk
powershell -File tests/update/update_e2e.ps1 -ExePath <abs path>\out\win-x64-dev\app\Release\veyra.exe -WorkDir $env:TEMP\veyra-update-e2e
```

macOS (on the Mac, a `mac-arm64-dev` build; windows appear for a few minutes):

```sh
tests/update/update_e2e_mac.sh ~/veyra-<clone>/out/mac-arm64-dev/app/Release/Veyra.app [--keep]
```

It packages the one dev build as 0.90.0 … 0.90.4 (`veyra-version-override`), signs with a throwaway key, serves a
local feed on 127.0.0.1 and works in `~/VeyraBuilds.noindex/update-e2e-<pid>` with a fresh profile
(`--use-mock-keychain --veyra-test-file-keystore`, `--veyra-update-test-any-folder` so a folder outside Applications
counts as installed; test builds only): restart path, rollback after 3 failed starts, apply at the next start,
folder not writable, tampered package (2026-11-27: 36 of 36 checks pass on the build Mac).
`ship.ps1 -DryRun -SkipWindows -ToolDir <a Windows build>` tries the Mac release flow without the real key and
without publishing (2026-11-27: passed; 175 MB package, release binary free of test switches).

`update_e2e.ps1` packages the build as 90.1.0 and 90.2.0 (until 2026-11-27 it used 0.2.0 / 0.3.0, which stopped
working once Veyra itself reached 0.2.x: those checks failed against 0.2.1 and 0.2.2 builds).

The e2e test never touches the real install location, profile or uninstall entries: it uses a temp install root,
temp user data, a temp shortcut folder and the HKCU key `Software\VeyraTest\Uninstall\VeyraE2E` (removed at the end).
Its install passes `--veyra-install-root` without `--veyra-shell-root`, so it registers nothing with Default Apps.
`tests/defaultbrowser/defaultbrowser_e2e.ps1` checks the Default Apps registration and uninstall under the test key
`Software\VeyraTest\Shell\VeyraDB` and compares the real entries before and after.
