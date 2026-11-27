# ADR-0013: Veyra Vault and Stash (storage on the owner's server)

- **Status:** Proposed (recommendation below; the owner accepts it by approving the v1 round)
- **Date:** 2026-11-27 (created)
- **Deciders:** developer (owner)
- **Related requirements:** VLT-001..VLT-051, STH-001..STH-011 (requirements Section 33); SYNC-020..SYNC-028, SRV-*
- **Related ADRs:** ADR-0003 (sync server stack), ADR-0010 (feature plugins and internal pages), ADR-0011 (profiles)
- **Contract:** [`docs/VAULT_SPEC.md`](../VAULT_SPEC.md)

## Context

The owner wants a **Vault** (all kinds of files, notes and links, folders, tags, search, properties, pinned
collections, recent items, later sharing) stored on the home server (mini PC, Ubuntu, 837 GB data disk), one per sync
account and shared by all its profiles, and a **Stash** (temporary hand-off of text, links, images and files between
the owner's own devices, deleted by the server after a configurable time, default 24 h) opened from the sidebar
footer. Quality bar: premium UI, and transfers that never corrupt or half-show a file, with resumable uploads and no
clobbering when two devices edit at once. Constraints: the server is reachable only inside the tailnet; Veyra Sync
already has accounts, Ed25519 device tokens, an E2E key hierarchy (ARK, epochs, rotation) and SSE; the server
container is memory-limited (256 MB) and read-only; the C: drive of the owner's PC is nearly full; the sidebar JS
budget is almost used up. Future: mobile clients.

## Options

### 1. Where it runs
- **A. Extend `veyra-sync`** (new routes, a second SQLite file, two new data folders). Reuses accounts, tokens, rate
  limits, TLS/tailnet posture, deployment, admin CLI and the event stream. Cost: the server grows (blob store, jobs).
- **B. Separate `veyra-vault` service.** Isolation of failures and resources, but duplicates authentication (or needs
  token introspection between services), another port, another deployment, and either a second account system or a
  coupling to the sync database anyway.
- **C. Generic storage (Nextcloud, MinIO, SFTP).** Not end-to-end encrypted with Veyra's keys, separate accounts,
  heavy, and no Stash semantics.

### 2. Encryption
- **A. End-to-end** (server stores ciphertext only), keys from the account's ARK.
- **B. Server-side encryption at rest.** Simpler search and thumbnails on the server, previews for share links, but a
  compromised mini PC (with ~20 other services, threat model R17) would read everything.
- **C. None** (tailnet only). Rejected: same as B without even disk protection.

### 3. Key hierarchy under E2E
- **A. Keys derived straight from the ARK** (`KDF(ARK, "vault/…/epoch")`). After a key rotation every file key would
  have to be re-wrapped (or every blob re-encrypted) before the old ARK is gone; the rotation becomes long and fragile.
- **B. A keyring** of random generation keys, sealed by an ARK-derived key, with per-content random file keys inside
  encrypted metadata. A rotation re-seals one small object and adds a generation; nothing else is rewritten.

### 4. Content format and deduplication
- **A. Fixed 4 MiB chunks, AEAD per chunk** bound to (content ID, index, count, size), random content IDs, no dedup.
- **B. Content-defined chunking with convergent (keyed) hashes** for deduplication. Saves space on repeated uploads but
  reveals equality of contents to the server (and confirmation attacks with a known file); more complex.
- **C. One AEAD stream per file (secretstream).** Cannot seek (video) or resume in the middle cleanly.

### 5. Metadata storage on the server
- **A. Tables in `sync.db`.** One file, but WAL churn and size of a file store would land in the sync database and its
  daily snapshots; a restore of one would roll back the other.
- **B. A separate `vault.db` next to the blobs.** Backed up and restored together with the files it describes.

### 6. Names and concurrency
- **A. Client-only names** (server can't check uniqueness): duplicates after concurrent creates, cleaned up by clients.
- **B. Keyed name tags** checked by the server's unique index: atomic "name taken" answers, at the cost of the server
  learning equality of two names inside one folder.

### 7. Getting files out
- **A. Chromium's download manager** fetching a custom-scheme URL (downloads list integration, but unproven for custom
  schemes in CEF 158 and less control over verification).
- **B. Veyra writes the file itself**: temp file, verify every chunk and the whole-file hash, rename.

## Decision

1A, 2A, 3B, 4A, 5B, 6B, 7B, plus: Stash lifetime as an account setting enforced by the server; client-side search in
a local SQLite FTS5 index (account-wide, `<User Data>/Veyra/vault/index.db`); live updates through the existing
`/v1/events` with `?topics=vault`; viewing through a `veyra://vault-file/` origin without bridge access, decrypting on
the fly with HTTP Range; all bytes entering through the browser process (drops by path, native clipboard, picker),
with a bridge slice path only as a fallback; sharing links in v1.5 (needs a reachable server). Details, exact
constructions, API, storage layout, phasing and the split into three parallel helpers: `docs/VAULT_SPEC.md`.

## Consequences

- **Positive**: one server and one account system; the mini PC never holds readable data; uploads resume and commit
  atomically; nothing half-written becomes visible; two devices cannot create duplicate names or overwrite each
  other's content (losers are kept as conflict copies); rotations stay cheap; files stream into a tab without
  plaintext on disk; the Stash cleans itself up even when every device is off.
- **Negative**: no server-side search, thumbnails or previews (clients do them); the server learns the tree shape,
  padded sizes, timing and which device wrote what (spec §14, threat model R21); no deduplication between separate
  uploads of the same file; the Vault's files are, unlike Sync, **not** held in full by any device, so the server disk
  is a single copy until an off-disk backup exists (R22, owner decision D-2); the veyra-sync binary gains a blob store
  and background jobs to operate (admin commands, scrub).
- **Follow-ups**: off-disk backup of `/mnt/data/veyra/vault` (restic to a second disk); sharing (v1.5) after deciding
  reachability (VPS or Tailscale sharing); mobile clients (v2) reuse the same API and vectors; revisit the name-tag
  trade-off and re-encryption after rotation if the threat model changes.
- **Revisit when**: the server moves to a VPS (public reachability changes the metadata exposure and needs HTTPS and
  stricter rate limits), or Vault size outgrows the single data disk.
