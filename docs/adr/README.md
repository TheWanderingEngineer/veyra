# Architecture Decision Records (ADRs)

Major technical decisions for Veyra are recorded here (requirements 0.6 rule 8). `requirements.md` says **what** Veyra must do; ADRs record **how** we chose to do it and why. If an ADR changes scope, `requirements.md` is updated first (requirements 0.1).

## Index

| ADR | Title | Status | Decide by |
|---|---|---|---|
| [0001](0001-browser-ui-technology.md) | Browser-chrome UI technology | Proposed | End of Phase 1 |
| [0002](0002-cef-browser-style.md) | CEF browser style & feature availability | Proposed | End of Phase 1 |
| [0003](0003-sync-server-stack.md) | Sync server stack | **Accepted** (Phase 3 addendum 2026-11-26; decisions D1..D8 to confirm) | (decided 2026-11-21) |
| [0004](0004-updates-installer-signing.md) | Updates, installer & signing | Proposed (hosting + signing posture **Accepted**) | Phase 2 |
| [0005](0005-content-blocking-engine.md) | Content-blocking engine & interception path | Accepted (adblock-rust, 2026-11-22) | Phase 2 |
| [0006](0006-proprietary-codecs-custom-cef-build.md) | Proprietary codecs / custom CEF build | Accepted | Windows build done 2026-11-25 |
| [0007](0007-webui-framework.md) | UI framework for WebUI | Proposed (conditional on 0001) | Phase 1 |
| [0008](0008-safe-browsing-mode.md) | Safe Browsing mode | Superseded by 0016 | — |
| [0009](0009-cpp-dependency-management.md) | C++ dependency management | Proposed | Phase 1 |
| [0011](0011-profiles.md) | Multiple profiles | **Accepted** | (decided 2026-11-22) |
| [0012](0012-custom-window-frame.md) | Custom window frame (title area, caption buttons, Snap Layouts) | Proposed (implemented for Windows) | Phase 2 |
| [0013](0013-veyra-vault.md) | Veyra Vault and Stash (storage on the owner's server) | Proposed (design 2026-11-27, `docs/VAULT_SPEC.md`) | Before the Vault round |
| [0014](0014-agent-connector.md) | Veyra Agent Connector (local MCP server for Claude), threat model | Accepted (2026-12-11) | Agent connector round |
| [0015](0015-browser-vpn.md) | A VPN for Veyra only: WireGuard engine (veyra-vpn) + per-profile SOCKS5 proxy, kill switch, leak protection | Accepted (2026-12-12) | VPN round |
| [0016](0016-local-safe-browsing-lists.md) | Dangerous-site warnings from local phishing / malware lists (no Google Safe Browsing) | Proposed (implemented 2026-12-13) | Owner review |
| [0017](0017-certificate-data-via-own-feed.md) | Certificate safety data (CRLSet, CT log list) through Veyra's own feed; Chromium's component updater pointed at a refused loopback port | Proposed (implemented 2026-12-13, feed job not deployed) | PRIV-004 round |
| [0018](0018-clipboard-command-warning.md) | Clipboard command warning (ClickFix): the OS clipboard watched from the browser process, a copy blamed on the focused page, a local classifier; hidden commands removed, install commands warned | Proposed (implemented 2026-12-14) | SAFE-004 |

ADR numbers match the `ADR-NNN` IDs in requirements Section 30.1 (ADR-001 = `0001-…`).

## Process

1. **When to write one:** any decision that is hard to reverse, affects more than one module, adds a dependency/toolchain, touches a security invariant (Section 15.1), or is listed in requirements 30.1. Patches to Chromium/CEF always need an ADR (requirements Section 29). A second TLS stack needs an ADR (ARC-007).
2. **Create:** copy the template below to `NNNN-short-kebab-title.md` with the next free number. Status starts as **Proposed**.
3. **Validate:** if the decision depends on data (memory, startup, compatibility), the ADR lists a validation checklist with empty result fields. Fill results in place with date, platform, CEF version and the raw numbers or a link to the measurement artifact.
4. **Decide:** set Status to **Accepted** with the date once the developer agrees. Record the decision in requirements Section 1.5 (Decision Log) if it changes requirements.
5. **Change later:** never rewrite an Accepted decision. Write a new ADR, set the old one to **Superseded by ADR-NNNN**, and link both ways.
6. **Partial decisions** are allowed: state per part which is Accepted and which is still Proposed (see ADR-0004).
7. Every PR implementing an ADR references it and the requirement IDs (`Covers: ARC-005, ADR-0001`).

### Status values

| Status | Meaning |
|---|---|
| **Proposed** | Drafted with a recommendation; not yet decided or still awaiting validation data. |
| **Accepted** | Decided; implementation must follow it. |
| **Superseded** | Replaced by a later ADR (link it). Kept for history. |

## Template

```markdown
# ADR-NNNN: <Title>

- **Status:** Proposed | Accepted | Superseded by ADR-NNNN
- **Date:** YYYY-MM-DD (created) · YYYY-MM-DD (status last changed)
- **Deciders:** developer (owner)
- **Related requirements:** AREA-NNN, AREA-NNN
- **Related ADRs:** ADR-NNNN

## Context

What problem are we solving? Which constraints (requirements IDs, budgets, security invariants,
platform limits, CEF version) apply? What is unknown?

## Options

### Option A — <name>
Description. Pros. Cons. Cost/risk.

### Option B — <name>
...

## Decision

The chosen option, stated in one or two sentences. If Proposed: the current recommendation and
what would change it.

## Validation (optional)

| # | Check / measurement | Method | Target | Result | Date / platform / CEF |
|---|---|---|---|---|---|
| 1 | | | | | |

## Consequences

Positive, negative and neutral effects. Follow-up work, new requirements, risks to watch,
conditions under which this ADR should be revisited.
```
