# ADR-0004: Updates, installer & signing

- **Status:** **Accepted** (all decisions confirmed by the developer on 2026-11-22; macOS part planned).
  - **Accepted (2026-11-21):** update feed and packages hosted **on the mini PC over Tailscale** (UPD-005);
    **unsigned (Windows) / ad-hoc signed (macOS)** builds for now with **mandatory Ed25519** update signatures
    (Q-05, UPD-010, OSM-009).
  - **Accepted (2026-11-22), implemented:** custom per-user updater on Windows
    (launcher + versioned folders + pointer, crash-loop rollback), self-extracting per-user installer built from
    the launcher, Monocypher for Ed25519, zip/miniz packages, Stable/Dev channels, key handling (decisions 3-9 below).
  - **Accepted (2026-11-22), planned:** macOS with Sparkle 2 and the same key pair (decision 10), not built in Phase 2.
  - **Changed (2026-11-27), implemented:** macOS uses Veyra's own updater with the same feed, key and client
    instead of Sparkle (decision 10); owner to confirm.
- **Date:** 2026-11-21 (created), 2026-11-22 (Windows decisions, implementation)
- **Deciders:** developer (owner)
- **Related requirements:** UPD-001..UPD-011, PLT-006, OSW-006, OSW-009, OSM-009, SEC-008, SEC-043, ARC-007,
  PRIV-002, BLD-005, LIC-001
- **Related ADRs:** ADR-0003 (same host), ADR-0009 (dependencies), ADR-0010 (feature plug-ins), ADR-0011 (profiles)
- **Docs:** pipeline and key handling `docs/RELEASE.md`; bridge `docs/bridge/update.md`; endpoint R2 in
  `docs/NETWORK_ENDPOINTS.md`.

## Context

Veyra must update automatically on both platforms (UPD-001), with manifests and packages verified by **Ed25519
independent of TLS** (UPD-002), atomically with rollback (UPD-004), within 7 days / 72 hours of Chromium security
releases (SEC-043). Windows installs are **per-user under `%LOCALAPPDATA%` without admin** (PLT-006). The repository
is private on GitHub, so clients cannot fetch releases from it and must not embed credentials (UPD-005). Paid code
signing is deferred (Q-05). Zero idle outbound traffic is a hard project rule: with no update server configured,
nothing may be contacted.

Facts that shaped the design:

- `veyra.exe` is CEF's `bootstrap.exe` (sandbox, SEC-001). It loads `<exe name>.dll` from its own folder, so the
  browser's executable cannot be a small stable launcher: the launcher must be a separate program.
- Chromium keeps the executable and DLLs of a running version locked; a running version can never be replaced in
  place, but a new folder can be prepared next to it.
- The mini PC feed does not exist yet; everything was built and tested against a local feed on 127.0.0.1.

## Options

### Windows updater

| Option | Pros | Cons |
|---|---|---|
| WinSparkle | Mature, appcast-compatible with Sparkle, EdDSA support | Delegates install to an installer executable each time; no per-user atomic swap or crash-loop rollback; a second appcast dialect to maintain |
| **Custom updater (chosen)** | Full control of per-user atomic swap (versioned folders + pointer), rollback, Ed25519 through the same code as the release tool, downloads through Chromium's network stack (ARC-007) | More code; security-critical (kept small, CEF-free and unit tested) |

### Windows installer

| Option | Pros | Cons |
|---|---|---|
| Inno Setup (per-user mode) | Mature, scriptable | Separate toolchain on the build machine; its own uninstaller and state; would duplicate what the launcher already does |
| WiX / MSI per-user | Windows-native | Heavy, MSI per-user quirks; no benefit without signing |
| **Self-extracting launcher (chosen)** | One binary: the launcher with the signed update package appended. Installs exactly the layout the updater maintains, verifies the payload with the same Ed25519 code, no new toolchain | URL associations and the shortcut's AppUserModelID written by the installer itself (added 2026-11-22, decision 8) |

### Ed25519 implementation

| Option | Notes |
|---|---|
| **Monocypher 4.0.2 (chosen)** | Two C files (`monocypher.c`, `optional/monocypher-ed25519.c` for RFC 8032 Ed25519 with SHA-512), audited (2017), BSD-2-Clause OR CC0-1.0; builds everywhere; RFC 8032 vectors pass |
| libsodium | Larger, more build plumbing for one primitive |
| ed25519-dalek through the existing Rust crate | Would tie the launcher and release tool to the Rust toolchain and the Shields crate |
| Platform APIs (CNG / CryptoKit) | Windows CNG has no Ed25519; two implementations to keep equivalent |

### Package format

| Option | Notes |
|---|---|
| **zip with deflate via miniz 3.0.2 (chosen)** | One small MIT library creates (release tool), unpacks (browser) and installs (installer) packages; ~200 MB package for a ~435 MB folder; names validated against path escapes; unit tested |
| Windows `tar.exe` | Present on Windows 10+, but running an external tool from the browser and installer, and no control over validation |
| Custom uncompressed format | No dependency, but 2.5x larger downloads |

## Decision

1. **Accepted:** the signed feed and packages are served **from the mini PC over Tailscale**: a static-file
   container in the same Docker Compose stack as the sync server (UPD-005, SRV-017). No credentials.
2. **Accepted:** builds are **unsigned on Windows** and **ad-hoc signed on macOS**; **Ed25519 signatures on
   manifests and packages are mandatory** and are the trust anchor. Revisit Authenticode and Apple Developer ID
   before Phase 7.
3. **Windows updater: custom, per user** (accepted 2026-11-22). Components:
   - `veyra.exe` in the install root is the **launcher** (`app/launcher/`, no CEF): it applies a staged update,
     handles rollback and starts `app\<version>\veyra.exe` with the original arguments.
   - The browser's **update client** (`app/features/update/`, core in `app/services/update/`) checks, downloads,
     verifies, unpacks into a new version folder and marks it pending. It never touches the running version.
4. **Install layout** (PLT-006, accepted 2026-11-22):
   ```
   %LOCALAPPDATA%\Programs\Veyra\       install root (FOLDERID_UserProgramFiles\Veyra, like other per-user apps)
     veyra.exe                          launcher / uninstaller (Start-menu target)
     install.state                      current, previous, trial, trial_launches, skipped (launcher writes)
     pending                            version staged by the browser (browser writes)
     app\0.1.0\  app\0.2.0\             complete version folders (marker .veyra-complete written last)
     health\<version>                   browser: "this version ran fine"
     update\                            browser download staging
     launcher.log                       launcher events (local only)
   %LOCALAPPDATA%\Veyra\User Data       user data, unchanged (never touched by updates)
   ```
   One writer per file, so the launcher and the browser never race. The browser holds a named mutex
   (`Local\Veyra.Install.<hash of root>`) while running; the launcher neither applies an update nor counts a trial
   launch while it exists. The browser detects an installed copy only from this layout (its folder is named after
   its version, inside `app\`, next to `install.state`), so **build folders such as `out\win-x64-dev` never update
   and make no update requests**.
5. **Atomic apply and rollback** (UPD-004, accepted 2026-11-22: N = 30 s, K = 3):
   - Staging: the package is unpacked into `app\<v>.partial\`, the completion marker is written, the folder is
     renamed to `app\<v>\` and only then `pending` is written (atomic rename). An interrupted staging leaves nothing
     the launcher would use.
   - Apply on restart: the launcher moves `current` to `previous`, makes the pending version `current` and
     `trial`, and writes `install.state` atomically (temp file + rename). The previous version (N-1) stays on disk.
   - Health: the browser writes `health\<version>` after **30 s** of uptime or on a clean exit. The launcher counts
     launches of a trial version; after **3** launches without a health mark it switches back to `previous`, adds
     the version to `skipped` (never staged or applied again) and deletes its folder. Folders other than current
     and previous are removed by the launcher when no browser runs.
   - "Restart to update": the browser starts `veyra.exe --veyra-relaunch-after=<pid>` (forwarding
     `--veyra-user-data-dir`), then closes every window through the normal Exit path (session saved); the launcher
     waits for the process to exit, applies and starts the new version.
6. **Feed, manifest, schedule** (UPD-001, UPD-005, UPD-006, UPD-007):
   - The feed URL is a setting (Settings → Updates; `<user data root>/Veyra/update.state`), optionally a
     build-time default (`-DVEYRA_UPDATE_DEFAULT_FEED=`, empty by default), and `--veyra-update-feed=<url>` (tests,
     read-only in settings). **No URL = updates off, no request at all**; the UI says "Update server not
     configured".
   - Requests: `<feed>/windows-x64/<channel>.json`, then the package named in it from the same folder (plain file
     names only, so the client never contacts a host the user did not configure). `CefURLRequest` on the global
     context (ARC-007), no cookies or stored credentials, no HTTP cache, redirects refused.
   - Signed manifest = one header line `veyra-signed-manifest-v1 <key id> <base64 signature>` + manifest JSON;
     the signature covers `"veyra-manifest-v1\n" + JSON bytes`, so **nothing is parsed before the signature
     verifies**. JSON fields: format, product, platform, channel, version, cef, chromium, published, critical,
     notes, package {file, size, sha256, signature}.
   - Package signature = Ed25519 over `"veyra-package-v1\n" + platform + version + size + sha256`, so a package can
     be verified on its own (installer payload) while hashed in a stream.
   - Schedule: first check 3 minutes after start, then every 6 h; failures are quiet (status only) and retried
     after 15 min, 30 min, 1 h, ... up to 6 h. Only newer versions are installed (no downgrades, so a replayed old
     manifest is harmless); `skipped` versions are ignored.
   - Channels: **Stable** and **Dev** (Dev gets builds first). Switching Dev → Stable does not downgrade: the copy
     stays on its version until Stable passes it.
   - Critical updates (`critical: true`) get a warning-coloured prompt in the sidebar besides the menu item.
7. **Ed25519 keys** (accepted 2026-11-22): one signing key pair for all channels, generated offline with
   `veyra_release_tool keygen`. The **private key never enters the repository or the build machine's checkout**
   (keep it on an encrypted removable drive or a password manager attachment, plus one offline backup). The public
   key is committed in `resources/update/update_public_key.txt` and embedded at build time (up to two keys during a
   rotation). The real key (id `3b9abefd4fc95b0c`) was created on 2026-11-22; before that the file held a
   `PLACEHOLDER`, and such builds trust no key and reject every
   update (fail closed); the UI says so. The test key used by `tests/update/update_e2e.ps1` is generated at test
   time and accepted only by builds with `VEYRA_UPDATE_TEST_HOOKS=ON` (dev/debug presets), never by
   `win-x64-release`.
8. **Installer** (OSW-009, PLT-006, accepted 2026-11-22): `veyra-setup-<version>.exe` = launcher + package +
   256-byte trailer; it verifies SHA-256 and the package signature before writing anything, unpacks the version
   folder, installs itself as the launcher, writes `install.state`, a per-user Start-menu shortcut and an HKCU
   "Apps & features" entry (`Software\Microsoft\Windows\CurrentVersion\Uninstall\Veyra`). No admin rights (manifest
   `asInvoker`, so Windows' installer detection never elevates it). `veyra.exe --uninstall` removes the install root,
   the shortcut and the entry, and **keeps the user data unless asked** (`--delete-user-data` or the second
   question in the dialog). Since 2026-11-22 the installer also registers Veyra with Default Apps per user
   (`Clients\StartMenuInternet\Veyra` with capabilities for http/https and .htm/.html/.pdf/.shtml/.svg/.webp/.xht/
   .xhtml, `RegisteredApplications`, the `VeyraHTML` ProgID with `"<exe>" --single-argument %1`, "Open with"
   values) and gives the shortcut the AppUserModelID `Veyra.Browser` (OSW-004, OSW-006 identity); the uninstaller
   removes exactly those entries, and only when they point at the install being removed. A test install
   (`--veyra-install-root`) registers nothing unless `--veyra-shell-root=<Software\...>` names a test key. Exact
   keys: `docs/bridge/defaultbrowser.md`.
9. **Version**: `project(veyra VERSION x.y.z)` in `CMakeLists.txt` is the single source (generated
   `veyra_build_config.h`); the about page, the update client, packages and the installer use it (UPD-008).
10. **macOS, as built (2026-11-27, replaces the Sparkle plan below):** Veyra's own updater sharing the Windows
    code: the same feed host (`<feed>/macos-arm64/<channel>.json`), the same signed manifest and package signature,
    the same client (schedule, channels, settings, "Restart to update"). The package is a zip of one `Veyra.app/`
    that keeps symbolic links and execute bits (unpacking refuses links leaving the package). The browser stages
    the new bundle in `<user data root>/Updates/app/<v>/`; a small CEF-free helper inside the bundle
    (`Contents/MacOS/veyra-updater`) waits for Veyra to exit, exchanges the bundles with one atomic
    `renamex_np(RENAME_SWAP)`, keeps N-1, re-registers with LaunchServices, relaunches and rolls back after 3
    launches without a health report (the launcher's rule, done by the helper). Only bundles in /Applications or
    ~/Applications update; translocated, disk-image and non-writable copies report why updates are off. Reasons
    against Sparkle: a second feed format and framework, and its update validation expects a stable code
    signature, which ad-hoc builds do not have; Veyra's own path needs neither. Details:
    `app/services/update/mac_install.h`, `docs/RELEASE.md`.
    **Earlier plan (not built):** Sparkle 2 with an EdDSA-signed appcast served from the same feed host
    (`<feed>/macos-arm64/appcast-<channel>.xml`), the same Ed25519 key pair (Sparkle's `SUPublicEDKey` takes the same
    32-byte public key in base64), `.dmg` for first install and Sparkle's archive for updates, built by a
    `tools/release/package-mac.sh` sibling of `package.ps1` (Sparkle's `sign_update` or `veyra_release_tool` for the
    signatures). Verify Sparkle with ad-hoc signed builds first (identity continuity checks differ without a
    Developer ID; UPD-010); rollback relies on Sparkle's own atomic bundle replacement (no crash-loop rollback until
    a launcher-equivalent exists, a known gap). The browser's update client reports "not available on this platform
    yet" on macOS (`app/platform/mac/update_platform_mac.mm`).

## Consequences

- The private key must stay offline; losing it means shipping a new public key by hand to every install (no
  automatic rotation without the old key). Rotation: release a version embedding old + new key signed with the old
  key, then sign with the new key.
- UPD-002's "additionally code-signed" and UPD-003's notarization stay open while Q-05 holds (UPD-010 controls).
- SmartScreen warns about the unsigned installer on first install (accepted during development).
- Off-tailnet devices update when they reconnect; for the 72-hour SLA (SEC-043) a device must be on the tailnet once
  in that window.
- The feed is static files: publishing = copying `dist/feed/` to the mini PC (`docs/RELEASE.md`).
- A freeze attack (serving an old, validly signed manifest) can delay updates but never downgrade; the settings page
  shows the last successful check, and the manifest's `published` date is shown with the release.
- The updater works with unsigned builds (verified on Windows 11 by `tests/update/update_e2e.ps1`); macOS ad-hoc
  verification is still a Phase 2 exit item.

## Validation

| # | Check | Method | Result |
|---|---|---|---|
| 1 | Ed25519 (RFC 8032 vectors), SHA-256 (FIPS vectors), base64/hex, key files | `tests/unit/update_crypto_test.cc` | pass |
| 2 | Manifest: unsigned, tampered, foreign key, wrong channel/platform, every field, strict JSON, feed URLs | `tests/unit/update_manifest_test.cc` | pass |
| 3 | Packages: zip slip, garbage, reproducible packages, installer trailer, package signature binding | `tests/unit/update_package_test.cc` | pass |
| 4 | Launch state machine: apply, never while running, crash loop -> rollback + skip, repair | `tests/unit/update_install_state_test.cc` | pass |
| 5 | Schedule: first check delay, 6 h, backoff, clock skew, off reasons, offers | `tests/unit/update_policy_test.cc` | pass |
| 6 | Install -> no feed (no requests) -> rejected manifests/package -> crash loop rollback -> update -> uninstall | `tests/update/update_e2e.ps1` (Windows 11, CEF 158, local feed) | pass, 57 checks (2026-11-22) |
| 7 | Feed on the mini PC over Tailscale | manual, once the box is set up | not done |
