# ADR-0009: C++ dependency management

- **Status:** Proposed, **not followed yet**: no vcpkg. Dependencies so far are pinned by hash without it: CEF (SHA-256, cmake/FetchCEF.cmake), SQLite (SHA3-256), the Shields Rust crate (Cargo.lock + rust-toolchain.toml). Decide before the dependency list grows.
- **Date:** 2026-11-21 (created)
- **Deciders:** developer (owner)
- **Related requirements:** BLD-002, BLD-003, BLD-004, BLD-005, LIC-001, SEC-041, SEC-044, PLT-010, requirements 0.6 rule 4
- **Related ADRs:** ADR-0005 (Rust/cxx for adblock-rust), ADR-0007 (npm for WebUI)

## Context

Third-party C++ dependencies (planned: SQLite, libsodium, protobuf, nlohmann/json or simdjson, spdlog + fmt, GoogleTest/GoogleMock, miniaudio, libopus/opusfile; possibly Sparkle/WinSparkle) must be **pinned, hash-verified, license-checked**, with no unpinned downloads (BLD-005, requirements 0.6 rule 4). Builds use CMake ≥ 3.28 + Ninja with presets for `win-x64-*` and `mac-arm64-*` plus `asan` variants (BLD-002). Windows toolchain on the dev machine: **Visual Studio Build Tools 2026 (MSVC 14.51)** with bundled CMake + Ninja; macOS: Apple Clang (Xcode). Linux must remain possible later (PLT-010). An SBOM is required per release (SEC-041). CEF itself is not a vcpkg dependency: it is pinned separately in `cmake/cef_version.cmake` with SHA-256 (BLD-004).

## Options

| Option | Pros | Cons |
|---|---|---|
| **vcpkg manifest mode** with pinned `builtin-baseline` (recommended) | Large catalog, binary caching, triplets for x64-windows-static / arm64-osx, overlay ports for patches, SBOM-friendly | Extra tool; first builds slow without binary cache; vcpkg's toolchain file must coexist with CEF's CMake setup |
| CMake `FetchContent` with pinned URLs + SHA-256 | No extra tool, transparent | Each dep's CMake must behave as a subproject; rebuilds; protobuf/abseil heavy |
| Conan | Mature binary management | Python tooling, another lockfile format |
| Vendored sources (`third_party/`) | Fully offline | Large repo, manual updates, harder vulnerability tracking |

## Decision

**Not yet decided.** Recommendation (requirements 30.1): **vcpkg manifest mode** with a pinned baseline commit and committed `vcpkg.json` / `vcpkg-configuration.json`; `FetchContent` with SHA-256 permitted for header-only/single-file libraries not in vcpkg (e.g., miniaudio) with justification.

## Phase 1 validation

| # | Check | Pass criterion | Result | Date |
|---|---|---|---|---|
| 1 | vcpkg toolchain + CEF `cef_variables`/`cef_macros` CMake coexist in one configure | configures on both platforms | | |
| 2 | Static triplets match CEF runtime library choice on Windows (`/MT` vs `/MD` — CEF wrapper default) | no CRT mismatch at link | | |
| 3 | Clean build time of deps (no cache) / with binary cache | record | | |
| 4 | SBOM generation path (vcpkg SBOM or CycloneDX from manifest) | produces file | | |
| 5 | Works with MSVC 14.51 (VS 2026 Build Tools) — confirm CEF 158 supports this toolset (BLD-003 says MSVC 2022 or clang-cl) | builds | | |

## Consequences

- Dependency versions change only via reviewed commits to the manifest/baseline.
- Dependabot/OSV scanning targets the manifest (SEC-044).
- CI must cache vcpkg binaries to stay within GitHub Actions minutes (TST-002).
