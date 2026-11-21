# ADR-0004: Updates, installer & signing

- **Status:** **Partially Accepted.**
  - **Accepted (2026-11-21):** update feed and packages hosted **on the mini PC over Tailscale** (UPD-005); **unsigned (Windows) / ad-hoc signed (macOS)** builds for now with **mandatory Ed25519** update signatures (Q-05, UPD-010, OSM-009).
  - **Proposed:** Windows updater choice (WinSparkle vs. custom), installer technology, rollback mechanism, channel layout. Decide in Phase 2.
- **Date:** 2026-11-21 (created)
- **Deciders:** developer (owner)
- **Related requirements:** UPD-001..UPD-011, PLT-006, OSW-009, OSM-009, SEC-008, SEC-043, SRV-017, BLD-007
- **Related ADRs:** ADR-0003 (same host)

## Context

Veyra must update automatically on both platforms (UPD-001), with manifests and packages verified by **Ed25519 independent of TLS** (UPD-002), atomically with rollback (UPD-004), within 7 days / 72 hours of Chromium security releases (SEC-043). Windows installs are **per-user under `%LOCALAPPDATA%` without admin** (PLT-006). The repository is a **private GitHub repo** (`github.com/TheWanderingEngineer/veyra`), so clients cannot fetch releases from it without credentials, and must not embed any (UPD-005). Paid code signing is deferred (Q-05).

## Options

### Feed hosting
| Option | Notes |
|---|---|
| **Mini PC over Tailscale (chosen)** | Static-file container in the sync-server compose stack; no credentials; reachable only on tailnet; checks fail quietly when off-tailnet |
| GitHub Releases | Private repo → needs credentials; rejected |
| Public object storage/CDN | Public exposure of builds, extra service; not needed |

### macOS updater
- **Sparkle 2** with EdDSA-signed appcasts (recommended, per UPD-003). Must verify Sparkle works with **ad-hoc signed** apps (Sparkle normally also checks code-signing identity continuity; ad-hoc identities change every build) — key Phase 2 risk.

### Windows updater
| Option | Pros | Cons |
|---|---|---|
| WinSparkle | Mature, appcast-compatible with Sparkle, EdDSA support | Delegates install to an installer executable; per-user flow and rollback need care |
| Custom updater (small C++ helper) | Full control of per-user atomic swap (versioned dirs + pointer), rollback, Ed25519 via libsodium | More code; security-critical |

### Windows installer
Candidates: Inno Setup (per-user mode), WiX/MSI per-user, or a custom self-extracting per-user installer. Must register URL associations/capabilities (OSW-009) and toast identity (OSW-006) without admin.

### Rollback (UPD-004)
Versioned install directories (`app-<version>/`) with a launcher/pointer switch, keeping N-1; crash-loop detection (SES-007) triggers revert.

## Decision

1. **Accepted:** the signed feed (appcast/manifest) and packages are served **from the mini PC over Tailscale** — a static-file container in the same Docker Compose stack as the sync server (UPD-005, SRV-017). The client embeds no GitHub credentials.
2. **Accepted:** builds are **unsigned on Windows** and **ad-hoc signed on macOS** (required for arm64 code). **Ed25519 signatures on manifests and packages are mandatory** and are the trust anchor. Revisit Authenticode (e.g., Azure Trusted Signing) and Apple Developer ID + notarization before Phase 7.
3. **Proposed (Phase 2):** macOS Sparkle 2; Windows WinSparkle **or** custom updater — leaning custom per-user updater with versioned directories if WinSparkle cannot do atomic per-user swap + rollback cleanly; installer technology TBD.

## Consequences

- The Ed25519 private key must be kept offline/off the build machine where practical; key handling procedure to be written with the release pipeline (UPD-009).
- UPD-002 ("additionally code-signed") and UPD-003 ("notarized builds") cannot be met while the Q-05 decision stands; UPD-010 is the controlling requirement for now.
- SmartScreen and Gatekeeper warnings on first install are accepted during development.
- Off-tailnet devices do not receive updates until they reconnect; for a 72-hour security SLA (SEC-043) the device must be on the tailnet at least once in that window.
- The updater must be verified with unsigned/ad-hoc builds on both OSes (UPD-010) — a Phase 2 exit check.
- The update feed URL is a runtime endpoint and is listed in `docs/NETWORK_ENDPOINTS.md`.
