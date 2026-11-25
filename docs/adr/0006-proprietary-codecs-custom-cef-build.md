# ADR-0006: Proprietary codecs / custom CEF build

- **Status:** Accepted (option B, 2026-11-24, moved forward from Phase 6 by the developer)
- **Date:** 2026-11-21 (created), 2026-11-25 (first build done)
- **Deciders:** developer (owner)
- **Related requirements:** MED-002, MED-003, MED-004, BLD-004, BLD-010, LIC-003, LIC-004, UPD-011, SEC-043, AMB-005
- **Related ADRs:** ADR-0004 (release pipeline), ADR-0009

## Context

Prebuilt CEF standard distributions (as pinned now: `158.0.3+g8c29be2+chromium-158.0.8127.18`, `windows64` / `macosarm64` from cef-builds.spotifycdn.com) **do not include H.264/AAC/MP3/MP4** decoding. MED-003 (P1) requires them, which needs a CEF/Chromium **source build** with `proprietary_codecs=true ffmpeg_branding=Chrome`. Source builds take hours, need large disk (100+ GB), and must be repeated for every CEF security update within the SEC-043 SLA (7 days / 72 h). H.264/AAC/HEVC are patent-encumbered (LIC-003); Veyra is not publicly distributed (Section 2.5).

The developer decided (Q-09): start with prebuilt CEF; codecs later (Phase 6).

## Options

| Option | Pros | Cons |
|---|---|---|
| A. Prebuilt CEF only (status quo) | Simple; fast security updates | No H.264/AAC: many sites' video, some calls, MP4 downloads fail or fall back |
| **B. Scripted CEF source build for release builds** (recommended, Phase 6) | Full codec support; same CEF branch | Build machine, hours per update, risk to the SEC-043 SLA |
| C. Platform decoders only (Media Foundation / VideoToolbox) via Chromium flags | Possibly no ffmpeg branding needed for HEVC/H.264 on some paths | Coverage incomplete; not supported in prebuilt CEF config; uncertain |
| D. Third-party prebuilt CEF with codecs | No build effort | Supply-chain trust; violates pinned-hash-from-trusted-source posture (BLD-004) |

## Decision

**B, decided early (2026-11-24)** because everyday sites (for example Reddit's H.264/AAC HLS video) failed. The same CEF version as the pin (`cmake/cef_version.cmake`) is built from source on the development PC; the prebuilt download stays the default, so a machine without the local build still builds Veyra (without proprietary codecs).

### How the build is made (Windows x64)

- Workspace `E:\cef` (about 150 GB used: sources about 38 GB, build output the rest). Needs Visual Studio 2026 (C++ desktop workload) and Windows SDK 10.0.28000.2270 or newer with Debugging Tools.
- `automate-git.py` (CEF's build script) for branch 8127 at commit `8c29be240971eebee960ac92114d3efccb5780ff`, flags `--x64-build --no-debug-build --with-pgo-profiles --no-distrib-docs --no-distrib-archive`, environment `DEPOT_TOOLS_WIN_TOOLCHAIN=0`, `vs2026_install=<VS path>`.
- `GN_DEFINES=is_official_build=true proprietary_codecs=true ffmpeg_branding=Chrome symbol_level=1`.
- First full build: about 24 hours of wall time on the 6-core development PC (it ran at low priority beside other work); output `chromium/src/cef/binary_distrib/cef_binary_<version>_windows64` (about 0.4 GB) plus a `_release_symbols` folder.
- Veyra uses it with `-DVEYRA_CEF_ROOT=<that folder>` (or environment variable `VEYRA_CEF_ROOT`, or `tools/build.ps1 -CefRoot`). `cmake/FetchCEF.cmake` checks that its `include/cef_version.h` has the pinned version, so headers and the API match.
- A CEF update means: update the pin, fetch the new branch, rebuild (incremental builds of the same branch take far less time).

## Consequences

- Until then, proprietary-codec media is a **known gap** (`docs/KNOWN_GAPS.md`); open codecs (MED-002) work from day one.
- The ambient player decodes local music via OS frameworks / bundled open decoders, so it is unaffected (AMB-005).
- Option B requires BLD-010 (scripted, documented source build) and a fallback: if a source build cannot meet the 72-hour SLA for an in-the-wild exploit, ship a prebuilt-CEF security build without codecs temporarily (to be confirmed when deciding).
- Widevine/DRM (MED-004) is a separate problem (VMP signing) not solved by this ADR.
- Licensing notes recorded under LIC-003.
