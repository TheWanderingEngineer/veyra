# ADR-0008: Safe Browsing mode

- **Status:** Superseded by [ADR-0016](0016-local-safe-browsing-lists.md) (2026-12-13: local lists, no Google)
- **Date:** 2026-11-21 (created)
- **Deciders:** developer (owner)
- **Related requirements:** SB-001, SB-002, SB-003, DL-007, PRIV-002, PRIV-004, UI-041, SC-4
- **Related ADRs:** ADR-0002 (Chrome style brings Chromium's Safe Browsing code)

## Context

Safe Browsing protects against malware and phishing but contacts Google. Veyra policy (PRIV-004): **optional**. SB-001 requires the **privacy-preserving local-list mode** (hash-prefix lists downloaded; only hash prefixes sent to Google on a local match) with the **developer's own API key**, never Enhanced Protection (which sends URLs). SB-002: shown at first run; default on when a key is configured.

Unknowns: whether CEF Chrome style exposes Chromium's Safe Browsing database manager with a custom API key; whether the Safe Browsing API terms permit this personal use; and the download/memory cost of local lists.

## Options

| Option | Pros | Cons |
|---|---|---|
| **A. Chromium's built-in Safe Browsing (Standard, local lists) with own API key** (recommended) | Upstream implementation, interstitials, download checks | Depends on CEF exposure and key plumbing; Google contact |
| B. Safe Browsing Update API v4/v5 implemented by Veyra | Full control | Significant work, duplicate of upstream |
| C. No Safe Browsing; rely on Shields lists (malware domain lists) | No Google contact | Weaker phishing protection |
| D. Enhanced Protection | Best detection | Sends URLs — **rejected** by SB-001 |

## Decision

**Not yet decided.** Recommendation: **A**, opt-in at first run, off when no API key is configured. Option C (malware/phishing domain lists inside Shields) as a complementary or fallback layer.

## Consequences

- When enabled, Safe Browsing list updates and hash-prefix lookups are runtime endpoints listed in `docs/NETWORK_ENDPOINTS.md` and allowed in the privacy test only when configured (SC-4).
- The API key is a secret stored in the OS keystore (ARC-022).
- Phase 1 should note (ADR-0002 check #13) whether Chrome style contacts Safe Browsing by default, so it can be disabled until this ADR is decided.
