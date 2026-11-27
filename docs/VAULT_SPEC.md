# Veyra Vault and Stash, protocol and design v1

Status: **design (contract), 2026-11-27, nothing implemented yet.** This document is the contract between the
three implementation helpers of the next round: (A) the Go server (`server/veyra-sync`), (B) the C++ client
(`app/features/vault/`), (C) the Svelte UI (`ui/`). It builds on Veyra Sync and reuses its accounts, device
tokens, notation and crypto primitives: read [`SYNC_PROTOCOL.md`](SYNC_PROTOCOL.md) §1 (notation), §3
(cryptography), §8 (authentication), §9 (wire format), §11 (error body) first. Once written, the Go reference
crypto and its test vectors (`server/veyra-sync/vaultcrypto/testdata/vectors.json`, §4.9) are the arbiter
when this text and code disagree, as for Sync. Decision record: [ADR-0013](adr/0013-veyra-vault.md).
Requirements: Section 33 of `requirements.md` (VLT-*, STH-*). Bridge: [`docs/bridge/vault.md`](bridge/vault.md).
Messages: `proto/veyra/vault/v1/api.proto` (wire) and `meta.proto` (plaintext inside envelopes).

Contents: 1 Overview · 2 Decisions · 3 Identifiers and names · 4 Cryptography · 5 Data model · 6 HTTP API ·
7 Flows and conflict rules · 8 Change feed and events · 9 Stash · 10 Server storage and operations ·
11 Client architecture · 12 UI design · 13 Errors · 14 What the server sees · 15 Testing · 16 Phasing ·
17 Open points and owner decisions · 18 Work split.

---

## 1. Overview

- **Vault**: the account's private file store on the owner's mini PC. One Vault per sync account, shared by
  every profile and device of that account (VLT-001). It holds files of any type (images, videos, documents,
  archives, …), **notes** (text) and **links**, in **folders**. Rename, move, copy, tag, trash, restore,
  delete forever, file versions, properties, pinned collections, recent items, client-side search.
- **Stash**: a small, temporary, account-wide inbox for moving things between the owner's own devices: text,
  links, images, files. Items disappear on the server after the account's **Stash lifetime** (default 24 h;
  1 h / 24 h / 7 days / custom 10 min…30 days). Opened from a **Stash button in the sidebar footer** as a
  compact popover; "Move to Vault" keeps an item without uploading it again (STH-*).
- **End-to-end encrypted** like Sync: the server stores ciphertext and the routing metadata listed in §14.
  It never sees file contents, names, tags, notes, link URLs or thumbnails.
- **No corruption by construction**: content is immutable once committed; uploads go in 4 MiB chunks, each
  checked by SHA-256 on arrival and authenticated by AEAD; a commit verifies the whole manifest and makes the
  file visible in one database transaction; every server write is `fdatasync` + rename; every metadata write
  is a compare-and-swap on the node's version; names are unique per folder (atomically, §3.3); downloads
  verify every chunk and the whole-file hash before the file appears under its name.

```
 Device A                                   veyra-sync (mini PC, tailnet)                      Device B
 keyring (from ARK) ──┐                     /v1/vault/*  /v1/stash/*   (same accounts, tokens)
 file ─▶ 4 MiB chunks ─▶ XChaCha20-Poly1305 ─▶ PUT chunk (SHA-256) ─▶ /mnt/data/veyra/vault/uploads/<id>.part
 meta (name, tags, FK) ─▶ envelope ──────▶ commit + node (one tx) ─▶ content/<aa>/<bb>/<id>, vault.db
                                            SSE "vault seq=812" ─────────────────────────────▶ changes?since
                                                                       GET chunk ◀── decrypt, verify, show
```

Terms: **node** = one entry of the Vault tree (folder, file, note, link). **Content** = one immutable
encrypted blob (a file's bytes, a thumbnail, a long note) with its own random **file key (FK)**; nodes and
stash items reference contents by ID. **Meta** = the encrypted plaintext description of a node or stash item
(name, kind, tags, FK, …). **Keyring** = the account's Vault keys, wrapped by the ARK. **Area** = `vault` or
`stash`, the store a content lives in. Not to be confused with the **passwords vault key** of Sync (PWD-004,
SYNC_PROTOCOL §3.4 `vault_wrap`): it is unrelated to Veyra Vault and stays as it is.

## 2. Decisions (summary; reasons in ADR-0013)

| # | Decision | Why (one line) |
|---|---|---|
| D1 | **Extend `veyra-sync`** with `/v1/vault/*` and `/v1/stash/*`; no new service | Same accounts, Ed25519 device tokens, rate limits, TLS/tailnet posture, deploy and admin; one container to watch |
| D2 | Metadata in a **separate SQLite `vault.db`** in the Vault data folder (not in `sync.db`) | Vault WAL churn and size stay out of `sync.db`; backed up and restored together with the blobs it describes |
| D3 | Blobs on disk under **`/mnt/data/veyra/vault/`** and **`/mnt/data/veyra/stash/`** (folders already created by the reorganization, 2026-11-27), mounted as `/vault` and `/stash` | Clearly separated and labeled; big disk (837 GB, ext4) |
| D4 | **E2E** with an ARK-wrapped **keyring** of random generation keys, not keys derived straight from the ARK | A key rotation re-wraps one small object instead of re-encrypting or re-wrapping every file; old data stays readable |
| D5 | Per-content random **FK**, content in **fixed 4 MiB chunks**, XChaCha20-Poly1305 per chunk with (content ID, index, count, size) in the AAD, last chunk padded | Streams, resumes, seeks (video Range), detects reordering/truncation, hides exact sizes |
| D6 | **No deduplication** across uploads (random content IDs and FKs) | Convergent encryption leaks equality and allows confirmation attacks; copies inside the Vault still share content (refcount) |
| D7 | **Server-enforced unique names per folder** through keyed **name tags** | Two devices creating or renaming to the same name can never produce duplicates; costs only "these two names in one folder are equal" (§14) |
| D8 | Writes are **intent-based with CAS** (node version); content edits that lose a race are **kept both** | Field changes rebase cleanly; content is never overwritten silently |
| D9 | **Trash** 30 days, **file versions** 30 days / 20 per file, server-side | Undo for deletes and overwrites without client bookkeeping |
| D10 | **Client-side search** (SQLite FTS5) over a local, account-wide index `<User Data>/Veyra/vault/index.db` | Server is blind; FTS5 is instant on 100k items |
| D11 | Change feed + **SSE on the existing `/v1/events`** with `?topics=vault` (own stream of the vault client) | Same mechanism as Sync, sync engine untouched |
| D12 | Files open in a tab through **`veyra://vault-file/…`** (own origin, no bridge), decrypted on the fly with HTTP Range | Video seeking and image/PDF viewing without temp plaintext files; a malicious file cannot reach the bridge |
| D13 | **Downloads are written by Veyra itself** (temp file, verified, atomic rename) into the profile's download folder | Exact control over integrity; no dependency on Chromium downloading a custom scheme |
| D14 | **All bytes enter through the browser process** (OS drops by path, native clipboard read, file picker); a slice path through the bridge only as fallback | No large data over `cefQuery`; uploads resume from the source file |
| D15 | Stash lifetime is an **account setting stored on the server**, applied to all items as `created + ttl` | One clear rule ("items live 24 hours"); the server deletes on time even when every device is off |
| D16 | **Sharing links in v1.5**, not v1 | Needs a reachable server (VPS or tailnet ACLs) and a browser-side viewer; keeps v1 buildable in one round |

## 3. Identifiers and names

Notation as in SYNC_PROTOCOL §1: `||`, `u8/u32/u64` big-endian, `lp(x) = u32(len(x)) || x`, `b64u`, `b64`.

| Thing | Format | Made by |
|---|---|---|
| `node_id`, `content_id`, `item_id` (stash) | 16 random bytes, b64u (22 chars, `[A-Za-z0-9_-]{22}`) | the **client** (so creates are idempotent and work offline) |
| Root folder | `parent_id = ""` | — |
| `op_id` | 16 random bytes (raw `bytes` on the wire) | client, per write |
| Version | u64, 1 at create, +1 per write | server (client-predictable: `expected + 1`) |
| Seq | u64 per account and area (`vault`, `stash`), strictly increasing | server |
| Generation (`gen`) | u32 ≥ 1, the keyring generation that sealed a meta | client |
| Content file name on disk | lowercase hex of the 16 raw ID bytes (32 chars) | server (hex, not b64u: safe on case-insensitive backup disks) |

### 3.1 Names (client rule; the server never sees names)

A name (file, folder, note title, link title) is valid when, after Unicode NFC (`NormalizeNfc`, the sync
client's helper; Go `norm.NFC`): 1…255 UTF-8 bytes; no control characters (U+0000…U+001F, U+007F); none of
`/ \ : * ? " < > |`; not `.` or `..`; no leading or trailing space; not ending in `.`; not a Windows reserved
name (`CON PRN AUX NUL COM1…COM9 LPT1…LPT9`, case-insensitive, with or without an extension). Invalid input
in the UI is refused with the reason; names coming from the OS (drops) are repaired (forbidden characters →
`_`, trimmed, cut at 255 bytes on a character boundary, reserved names get a `_` suffix).

### 3.2 Folding (for name tags)

`fold(name) = ASCII-lowercase(NFC(name))` (only `A`–`Z` → `a`–`z`; other characters unchanged). So `Report.PDF`
and `report.pdf` collide (as on Windows and macOS), `Ä.txt` and `ä.txt` do not (accepted; vectors pin it).

### 3.3 Name tags (unique names per folder, D7)

`name_tag = b64u(BLAKE2b-128(key = tag_key, msg = "veyra-vault/v1/name-tag" || lp(parent_id) ||
lp(fold(name))))` (22 chars). `tag_key` is the keyring's stable tag key (§4.2). The server keeps a unique index
on (account, `parent_id`, `name_tag`) over **live** nodes (not purged, not themselves trashed) and answers
`name_taken` (with the existing node's ID) when a create, rename, move or restore would break it. Nodes inside
a trashed folder keep their tags (their parent is a different folder, so they never collide).

**"Keep both" names**: `stem (2).ext`, `stem (3).ext`, … (first free, up to 99; the extension is the part
after the last `.` when that part is 1–10 characters and the name does not start with it). Conflict copies:
`stem (conflict from <device name> <YYYY-MM-DD HH-MM>).ext` (device name cut to 40 characters, local time of
the writing device, `:` never used).

## 4. Cryptography

Primitives exactly as SYNC_PROTOCOL §3 (libsodium; Go `x/crypto`): `KDF(ikm, info) = HKDF-SHA256(salt =
empty, ikm, info, 32 bytes)`; XChaCha20-Poly1305 IETF (24-byte nonce, 16-byte tag); BLAKE2b; SHA-256
(`crypto_hash_sha256`, Go `crypto/sha256`); random bytes from `randombytes_buf` / `crypto/rand`. Labels are
ASCII without terminator. **No new primitive is introduced.**

### 4.1 Key hierarchy

```
ARK (epoch e, from Sync)
 └─ KDF(ARK_e, "veyra-vault/v1/keyring") = keyring wrap key            (§4.2)
     └─ keyring { gen 1..n: VK_g (32 random bytes), tag_key (32 random), current_gen }
         ├─ meta key   M_g = KDF(VK_g, "veyra-vault/v1/meta")          node metas (§4.3)
         ├─ stash key  S_g = KDF(VK_g, "veyra-vault/v1/stash")         stash item metas (§4.4)
         ├─ prefs key  P_g = KDF(VK_g, "veyra-vault/v1/prefs")         pinned collections etc. (§4.5)
         └─ tag_key (stable, not per generation)                       name tags (§3.3)
 FK (32 random bytes per content, stored only inside metas)            content chunks (§4.6)
```

| Key | Derivation / origin |
|---|---|
| Keyring wrap key | `KDF(ARK_e, "veyra-vault/v1/keyring")` |
| Generation key `VK_g` | 32 random bytes, created by a client (first use, and after each ARK rotation) |
| Meta key `M_g` | `KDF(VK_g, "veyra-vault/v1/meta")` |
| Stash key `S_g` | `KDF(VK_g, "veyra-vault/v1/stash")` |
| Prefs key `P_g` | `KDF(VK_g, "veyra-vault/v1/prefs")` |
| Tag key | 32 random bytes in the keyring, created once, never rotated in v1 |
| File key FK | 32 random bytes per content (file, thumbnail, long note) |
| Local wrap key (client only) | 32 random bytes in the OS keystore item `vault.local`; seals FKs of unfinished uploads in `index.db` (§11.3); never leaves the device |

### 4.2 Keyring envelope (`GET/PUT /v1/vault/keyring`)

```
envelope = u8 format(=1) || u32 ark_epoch || nonce(24) || XChaCha20-Poly1305(key = KDF(ARK_{ark_epoch}, "veyra-vault/v1/keyring"),
           plaintext = VaultKeyring protobuf (meta.proto; no compression byte, no padding), AAD)
AAD      = "veyra-vault/v1/keyring" || u8(format) || u32(ark_epoch) || lp(account_id) || u64(version)
```

`version` is the keyring version the write will have (`expected_version + 1`). `VaultKeyring` = `{gens:
[{gen, key, created_ms, ark_epoch}], current_gen, tag_key, created_ms}`; `current_gen` is the highest `gen`.

- **Creation**: the first client that needs the Vault and gets 404 from `GET /v1/vault/keyring` creates `{gen
  1, tag_key}` and sends `PUT {expected_version: 0}`. A 409 means another device won: fetch and use that one.
- **Use**: clients seal new metas with `current_gen`; they open any gen listed. A meta whose gen is not in the
  keyring: refetch the keyring once; still unknown → integrity error (logged, item skipped, §11.6).
- **ARK rotation (SYNC_PROTOCOL §3.6)**: a device holding the new ARK (epoch e+1) that finds the keyring
  sealed under epoch e opens it with the previous ARK (the sync engine keeps it, `prev_ark_`), **adds a new
  generation** `VK_{n+1}` (current), keeps every older generation, re-seals the keyring under ARK_{e+1} and
  `PUT`s it (CAS; on 409 refetch: if already at e+1, done). Nothing else is re-encrypted: contents keep their
  FKs; metas stay under their old gen until their next write. The **rotating device does this itself**
  inside its rotation, before the collection resets (hook in §11.2), because only it is sure to hold both
  ARKs; every other device repeats the check when it adopts a new ARK (idempotent). A keyring found under an
  epoch older than the previous ARK cannot be opened (this needs two rotations with no device rewrapping in
  between, which the hook prevents); the client then reports "Vault keys missing" and stops writing.
- **What rotation protects**: a removed device cannot read the new generation, so new files, new names and
  edits made after the rotation are closed to it. Files that existed when it was removed stay readable to it
  **if it ever gets their ciphertext again**, which needs the server's help (its tokens are revoked). Same
  property as Sync (old records). Re-encrypting old content (new FKs) is out of scope (v2 idea, §16).

### 4.3 Node meta envelope

```
meta  = u8 format(=1) || u32 gen || nonce(24) || XChaCha20-Poly1305(key = M_gen, padded(inner), AAD)
inner = u8(compression) || VaultNodeMeta protobuf          compression 0 = none, 1 = zstd (as SYNC_PROTOCOL §3.2)
AAD   = "veyra-vault/v1/node" || u8(format) || u32(gen) || lp(account_id) || lp(node_id) || lp(parent_id)
        || u64(version) || u8(folder ? 1 : 0)
padded: the Sync bucket rule (SYNC_PROTOCOL §3.2: max(64, next power of two ≥ len+1) up to 64 KiB) via sodium_pad
```

- `version` = the node version after this write; `parent_id` = the parent after this write. So **every write
  re-seals the meta** (a move is a meta write too), and the server cannot move, re-version or flip a node
  between folder and file without detection.
- Compression: zstd only when the protobuf is ≥ 512 bytes and the result is smaller (same rule as Sync;
  decompress at most 1 MiB). Envelope ≤ **64 KiB of padded plaintext** (whole envelope ≤ 65,581 bytes = 65,536 + 45; `meta_too_large`).
- After opening, the client checks: `meta.kind == FOLDER` iff the server's `folder` flag; for files
  `meta.content.content_id == node.content_id` and `meta.thumb.content_id == node.thumb_id` (or both empty);
  `meta.name` valid (§3.1). Mismatch = integrity error (item skipped, logged, the server is not trusted).
- `VaultNodeMeta` (meta.proto): `kind` (FOLDER / FILE / NOTE / LINK), `name`, `mime`, `size` (plaintext
  bytes), `content` (ContentRef), `thumb` (ContentRef + width/height), `note` (text inline ≤ 48 KiB; longer
  notes go to a content with mime `text/plain;charset=utf-8`), `link` (url ≤ 8 KiB, title, description),
  `tags` (≤ 32, each 1–64 characters after NFC and trim, compared by fold), `created_ms` (when it entered the
  Vault, writer's clock), `modified_ms` (last user change, writer's clock), `file_mtime_ms` (the source file's
  own modification time), `source` (`upload`, `drop`, `paste`, `stash`, `copy`, `note`, `link`), `origin_url`
  (optional: page the item was dragged from), `added_by` and `changed_by` (`{device_id, device_name}`, the
  name as it was at write time; the server's device IDs are authoritative for "who", the names are for
  removed devices), `content_hash` (BLAKE2b-256 of the plaintext; files and long notes).
- `ContentRef` = `{content_id, file_key (32), plain_size, chunk_size (v1: 4194304), cipher_size,
  manifest_hash (32), content_hash (32), mime}`.

### 4.4 Stash item meta envelope

As §4.3 with key `S_gen` and

```
AAD = "veyra-vault/v1/stash" || u8(format) || u32(gen) || lp(account_id) || lp(item_id) || u64(version)
```

`StashItemMeta` (meta.proto): `kind` (TEXT / LINK / IMAGE / FILE), `text` (TEXT: ≤ 60 KiB so the envelope
stays ≤ 64 KiB; longer text becomes a FILE `Pasted text <time>.txt`), `url` + `title` (LINK), `name`, `mime`, `size`,
`content`, `thumb` (ContentRef + width/height), `created_ms`, `added_by`, `source` (`paste`, `drop`, `pick`,
`type`), `origin_url`, `content_hash`.

### 4.5 Prefs envelope (`GET/PUT /v1/vault/prefs`)

Account-wide Vault preferences that must follow the user across devices: pinned folders and tags (order),
the last "Move to Vault" folder. `VaultPrefs` (meta.proto) sealed like §4.3 with `P_gen` and
`AAD = "veyra-vault/v1/prefs" || u8(format) || u32(gen) || lp(account_id) || u64(version)`, ≤ 64 KiB,
CAS on `version`. Per-device view settings (grid/list, sort) are **not** here: they stay in the profile's
prefs (`vault.view`, §11).

### 4.6 Content: chunk geometry and chunk format

```
CS        = 4194304 (4 MiB) plaintext bytes per chunk (ContentRef.chunk_size; v1 writes only this value)
n         = max(1, ceil(plain_size / CS))                         chunk_count
chunk i<n-1 plaintext = bytes [i*CS, (i+1)*CS)                     exactly CS bytes, not padded
last chunk plaintext  = r = plain_size - (n-1)*CS bytes (0 ≤ r ≤ CS), padded with sodium_pad to P:
            L = r + 1;  P = max(256, smallest power of two ≥ L)   if L ≤ 65536
                        P = L rounded up to a multiple of 65536    otherwise          (P ≤ CS + 65536)
chunk_ct  = u8 format(=1) || nonce(24, random) || XChaCha20-Poly1305(key = FK, chunk_plain, AAD)   (+41 bytes)
AAD       = "veyra-vault/v1/chunk" || u8(format) || lp(content_id) || u32(index) || u32(chunk_count) || u64(plain_size)
stride    = CS + 41 = 4194345          ciphertext offset of chunk i = i * stride
cipher_size = (n-1)*stride + P + 41
```

- `content_id` in the AAD is the b64u string as on the wire. Binding index, count and size means the server
  cannot reorder, drop, duplicate or truncate chunks, nor swap chunks between contents, without the AEAD
  failing. Nonces are random per chunk (a resumed upload re-encrypts its missing chunks with fresh nonces; no
  nonce is ever reused under one FK).
- Readers compute `n`, the last chunk's `r` and `P` from `plain_size` in the meta, request exactly the
  chunk's ciphertext, open it, and `sodium_unpad` the last chunk with block size `P` (then check its length
  is `r`). An empty file is one chunk of 256 padded bytes (297 ciphertext bytes).
- Exact sizes are hidden below 64 KiB granularity (and to a power of two below 64 KiB). Max file: 16384
  chunks = 64 GiB (`max_file_bytes`, server-configurable lower).
- Thumbnails (WebP ≤ 64 KiB, longest side ≤ 320 px) and long notes are contents like any other (one chunk).

### 4.7 Hashes

| Hash | Over | Who checks |
|---|---|---|
| `chunk_sha256` = SHA-256(chunk_ct) | one chunk's ciphertext | server on every chunk PUT (header `Veyra-Chunk-Sha256`), client on every chunk GET (same header), server scrub |
| `manifest_hash` = SHA-256(`"veyra-vault/v1/manifest"` \|\| u32(chunk_count) \|\| u64(cipher_size) \|\| chunk_sha256_0 \|\| … \|\| chunk_sha256_{n-1}) | the whole stored blob | server at commit (must equal its own), client after download (ContentRef.manifest_hash) |
| `content_hash` = BLAKE2b-256(plaintext) (unkeyed) | the plaintext file | client after a full download or before showing "verified"; also the local "already in your Vault" hint |

SHA-256 and the manifest are transport and storage checks (the server can verify them without keys); the AEAD
is the authenticity check; `content_hash` catches client bugs (wrong order of decrypted chunks, wrong
padding) and makes a finished download verifiably identical to the uploaded file.

### 4.8 What is never encrypted

`node_id`, `parent_id`, `folder`, `version`, `seq`, `name_tag`, `content_id`/`thumb_id` references, sizes,
trash state and times, device IDs of writers (§14). They are what the server needs to keep the tree
consistent, enforce names, quotas and retention, and garbage-collect.

### 4.9 Test vectors (A writes, B checks)

`server/veyra-sync/vaultcrypto/testdata/vectors.json`, generated by the Go reference
(`server/veyra-sync/vaultcrypto`, `go test ./vaultcrypto -run TestVectors -update`), cross-checked with
libsodium (`vaultcrypto/testdata/verify_libsodium.py`, like Sync), read by
`tests/unit/vault_crypto_test.cc`. Each group has a `_doc_*` entry. Required groups:

1. KDF outputs for every label of §4.1 (fixed ARK, fixed `VK_g`).
2. Keyring envelope: fixed nonce, epochs 1 and 2, versions 1 and 7; open + reseal round trip; a wrong
   account ID / version / epoch in the AAD must fail.
3. Node meta envelope: a FOLDER, a FILE with content + thumb, a NOTE ≥ 512 bytes (zstd **off** in vectors;
   compression 0, as Sync), a LINK; parent `""` and non-empty; flipping the folder byte must fail.
4. Stash and prefs envelopes.
5. Chunk geometry and ciphertext for `plain_size` ∈ {0, 1, 255, 256, 65535, 65536, 65537, CS−1, CS, CS+1,
   2·CS+5}: `n`, `r`, `P`, `cipher_size`, and the sealed first and last chunk (fixed nonces; large plaintexts
   are defined as the byte pattern `i mod 251`, not stored); manifest hash; `content_hash`.
6. Name tags: ASCII, mixed case (`Report.PDF` = `report.pdf`), NFC vs NFD input of `é` (equal), `Ä` vs `ä`
   (different), parent `""` vs a node ID; and `fold`.
7. "Keep both" names: `a.txt` → `a (2).txt`, `.bashrc` → `.bashrc (2)`, `archive.tar.gz` →
   `archive.tar (2).gz`, `noext` → `noext (2)`.

## 5. Data model

### 5.1 Node (server view; `Node` in api.proto)

| Field | Meaning |
|---|---|
| `node_id`, `parent_id` | IDs (§3); `parent_id` must be `""` or a live folder of the same account |
| `folder` | true for folders (no content) |
| `version`, `seq` | CAS version; account vault seq at the last write |
| `name_tag` | §3.3 |
| `meta`, `meta_gen` | envelope (§4.3) and its gen (a copy of the header, for stats) |
| `content_id`, `thumb_id` | current content and thumbnail ("" = none); must be committed contents of the account in area `vault` |
| `stored_bytes` | `cipher_size` of content + thumb (for display; quota counts each content once per account) |
| `trashed_at_ms` | 0 = not trashed; else the node is a **trash root** (its subtree is in the trash with it) |
| `purge_at_ms` | `trashed_at_ms + trash retention` (0 if not trashed) |
| `created_at_ms`, `modified_at_ms` | server times |
| `created_by`, `modified_by` | device IDs (authenticated by the token) |
| `versions` | number of kept previous versions (§5.3) |
| `deleted` | tombstone of a purged node (only `node_id`, `seq`, `deleted` are set) |

**Invariants the server enforces** (in the batch transaction): parent exists, is a folder, is not purged, is
not in the trash (a trash root or below one) → else `parent_not_found` / `parent_not_folder` /
`parent_trashed`; no cycles (the new parent is not the node or a descendant; walk up ≤ 64 levels) → `cycle`;
depth ≤ 64 → `too_deep`; unique live `name_tag` per parent → `name_taken`; a folder has no content →
`bad_request`; contents referenced exist, are committed, belong to the account and are in area `vault` →
`content_not_found` / `content_wrong_area`; nodes below a trash root accept no writes (`in_trash`; restore
or purge the root instead); ≤ 1,000,000 nodes per account → `too_many_nodes`.

### 5.2 Content

| Field | Meaning |
|---|---|
| `content_id`, `area` | ID; `vault` or `stash` |
| `state` | `uploading` → `committed` → (`dead` when nothing references it) → deleted; `damaged` if a scrub found it wrong |
| `cipher_size`, `chunk_count` | declared at upload creation, fixed |
| `chunk_hashes` | n × 32 bytes (SHA-256 per chunk), kept for scrub and for `Veyra-Chunk-Sha256` on reads |
| `manifest_hash` | §4.7 |

A content is **referenced** by a node (`content_id` or `thumb_id`, live or in trash), a kept version
(§5.3), or a live stash item. Copies share a content. Quota counts each referenced content once per account.

### 5.3 Versions

When a write changes a node's `content_id`, the server keeps the previous state (`version`, `parent_id`,
`folder`, `meta`, `content_id`, `thumb_id`, `replaced_at_ms`, `replaced_by`) as a **version**, for 30 days
and at most 20 per node (oldest dropped first). `GET /v1/vault/nodes/{id}/versions` lists them; the client
opens their metas with the stored `parent_id`/`version` (AAD). Restoring = a normal update whose
`content_id` (and meta) is the old one. Purging a node purges its versions.

### 5.4 Trash

Trashing sets `trashed_at_ms` on the chosen nodes only (trash roots); their subtrees go with them. The trash
view lists trash roots; a trashed folder opens read-only. **Restore** clears `trashed_at_ms` and re-checks
the root's name and parent (`name_taken` → the client restores as "name (2)"; `parent_trashed` /
`parent_not_found` → the client restores into the Vault root). **Purge** (delete forever) removes the root
and its whole subtree in one transaction: tombstones for every removed node, their contents and versions lose
those references. The server purges trash roots older than 30 days by itself (§10.5).

### 5.5 Stash item (`StashItem`)

`item_id`, `version` (1 at create; +1 when a thumbnail is attached), `seq` (account stash seq), `meta`,
`meta_gen`, `content_id`, `thumb_id` (area `stash`), `stored_bytes`, `created_at_ms`, `expires_at_ms` (=
`created_at_ms` + the account's current Stash lifetime, computed at read time), `created_by` (device ID),
`deleted` (tombstone after delete, expiry or move to Vault).

## 6. HTTP API

### 6.1 General

- Same server, transport, versioning and authentication as Sync (SYNC_PROTOCOL §8, §9): every route below
  needs `Authorization: Bearer <access_token>` and `Veyra-Sync-Protocol: 1`. Protobuf messages from
  `proto/veyra/vault/v1/api.proto` with `application/x-protobuf` (protojson `application/json` accepted for
  `curl`), **except chunk bodies**, which are raw `application/octet-stream`.
- Errors: the Sync `Error {code, message, retry_after_seconds}` body (`veyra.sync.v1.Error`), codes in §13.
  Clients treat unknown codes by their HTTP status.
- `GET /v1/info` gains `features: ["vault"]` (new field 6 of `ServerInfo`) when the Vault is enabled; a
  client seeing no `vault` there shows "Your server doesn't have Vault yet" (state `unavailable`).
- Every list/feed answer carries `now_ms` (server clock) so clients show "Deletes in 52m" without trusting
  their own clock.
- Limits (defaults; reported by `GET /v1/vault/info`):

| Limit | Value |
|---|---|
| Chunk plaintext / max chunk PUT body | 4 MiB / 4,259,881 bytes (CS + 65536 + 41) |
| File size | 64 GiB (`VEYRA_VAULT_MAX_FILE`) |
| Meta / prefs / keyring envelope | 65,581 bytes (64 KiB padded + 45) |
| Ops per batch / request body (protobuf) | 200 / 8 MiB (shared with Sync) |
| Nodes per account, tree depth | 1,000,000, 64 |
| Open uploads per account; idle expiry | 64; 48 h after the last chunk or create |
| Concurrent chunk PUT/GET per device | 6 (more: 429 `rate_limited`) |
| Small-content batch read | 100 contents, each single-chunk ≤ 256 KiB, ≤ 8 MiB per answer |
| Changes page | default 500, max 1000 |
| Stash: item size, live items, account total | 2 GiB, 1000, 20 GiB |
| Stash lifetime | min 10 min (`VEYRA_STASH_MIN_TTL`), max 30 days, default 24 h |
| Account vault quota | 0 = none (`VEYRA_VAULT_ACCOUNT_QUOTA`, per account `admin vault quota`) |
| Disk reserve (free space never used) | max(50 GiB, 5 % of the disk) (`VEYRA_VAULT_RESERVE`) |
| Trash / versions / tombstones | 30 days / 30 days + 20 per node / vault 120 days, stash 31 days |
| Authenticated request rate | Sync's 50/s per device, burst 200 (chunk requests count) |
| Read timeout on chunk routes | 10 min (the server's general timeouts stay for other routes) |

### 6.2 Routes

| Method and path | Request → Response | Notes |
|---|---|---|
| `GET /v1/vault/info` | → `VaultInfo` | limits, usage, seqs, keyring version, `now_ms`; 503 `vault_unavailable` if disabled |
| `GET /v1/vault/keyring` | → `Keyring` | 404 `not_found` before the first PUT |
| `PUT /v1/vault/keyring` | `PutKeyringRequest` → `Keyring` | CAS (`expected_version`, 0 = create); 409 `version_conflict` (GET again and retry) |
| `GET /v1/vault/prefs` / `PUT /v1/vault/prefs` | → `Prefs` / `PutPrefsRequest` → `Prefs` | as the keyring; 404 before the first PUT |
| `POST /v1/vault/uploads` | `CreateUploadRequest` → `UploadStatus` | idempotent per `content_id` (resume); quota/disk checked and reserved here |
| `GET /v1/vault/uploads/{content_id}` | → `UploadStatus` | which chunks arrived |
| `PUT /v1/vault/uploads/{content_id}/chunks/{index}` | raw chunk → `ChunkAck` | header `Veyra-Chunk-Sha256` (b64u of 32 bytes); exact `Content-Length` |
| `POST /v1/vault/uploads/{content_id}/commit` | `CommitUploadRequest` → `CommitUploadResponse` | verifies; optional node op or stash item in the same transaction |
| `DELETE /v1/vault/uploads/{content_id}` | → `UploadStatus` | abort (state `aborted`); 409 `upload_committed` if already committed |
| `GET /v1/vault/contents/{content_id}` | → `Content` | `?hashes=1` adds `chunk_hashes` |
| `GET /v1/vault/contents/{content_id}/chunks/{index}` | → raw chunk | headers `Veyra-Chunk-Sha256`, `Content-Length`, `ETag: "<content_id>.<index>"`, `Cache-Control: no-store`; works for both areas |
| `POST /v1/vault/contents/small` | `SmallContentsRequest` → `SmallContentsResponse` | thumbnails / small notes in one round trip |
| `GET /v1/vault/changes?since=S&limit=N[&purged=P]` | → `VaultChanges` | exactly Sync's paging rules (SYNC_PROTOCOL §6, §12.4), incl. 410 `resync_required` and `purged` continuation |
| `GET /v1/vault/nodes/{node_id}` | → `Node` | current state (404 for unknown; tombstone for purged) |
| `GET /v1/vault/nodes/{node_id}/versions` | → `VersionsResponse` | newest first |
| `POST /v1/vault/nodes/batch` | `NodeBatchRequest` → `NodeBatchResponse` | the only node write route (create, update, purge); one transaction, per-op results |
| `DELETE /v1/vault/trash` | → `EmptyTrashResponse` | purges every trash root of the account |
| `GET /v1/stash/settings` / `PUT /v1/stash/settings` | → `StashSettings` / `PutStashSettingsRequest` → `StashSettings` | Stash lifetime (§9) |
| `GET /v1/stash/changes?since=S&limit=N[&purged=P]` | → `StashChanges` | same paging rules; includes `ttl_seconds` |
| `POST /v1/stash/items` | `CreateStashItemRequest` → `StashItem` | idempotent per `item_id` + `op_id` |
| `PATCH /v1/stash/items/{item_id}` | `UpdateStashItemRequest` → `StashItem` | thumbnail only (meta + `thumb_id`), CAS |
| `DELETE /v1/stash/items/{item_id}` | → `StashItem` (tombstone) | idempotent |
| `DELETE /v1/stash/items` | → `ClearStashResponse` | deletes every live item |
| `POST /v1/stash/items/{item_id}/to-vault` | `StashToVaultRequest` → `NodeOpResult` | creates the node and removes the item in one transaction, no re-upload |
| `GET /v1/events?topics=vault` | → SSE | §8.2 |

(Keyring/prefs 409: the body is a plain `Error {code: "version_conflict"}`; the client GETs the current
object and retries.)

### 6.3 Uploads

1. `CreateUploadRequest {content_id, area, cipher_size, chunk_count}`. Checks: IDs well formed; `1 ≤
   chunk_count ≤ max_chunks`; last chunk length `cipher_size − (chunk_count−1)·stride` between 297 and
   4,259,881; `cipher_size ≤ max_file_bytes + overhead` (stash: ≤ 2 GiB + overhead); open uploads < 64;
   quota and disk: `cipher_size ≤ available_bytes` (§10.4) else 507 `quota_exceeded` /
   `insufficient_storage`; above the max file / stash item size → 413 `request_too_large`. The server preallocates `<area>/uploads/<hex>.part` (`fallocate`, so a full disk
   fails here, not halfway). Repeating the same request returns the current `UploadStatus` (resume); a
   different size/count/area for the same `content_id` → 409 `upload_mismatch`; an already committed content
   → status `COMMITTED`.
2. `PUT …/chunks/{index}` with the chunk ciphertext. The server checks `index < chunk_count` and
   `Content-Length` = the expected length of that index (`stride`, or the last length) else 400
   `bad_chunk_length`; streams the body to the `.part` at `index·stride` while hashing (never buffers a whole
   chunk in memory); a hash different from `Veyra-Chunk-Sha256` → 422 `chunk_hash_mismatch` (nothing
   recorded; client resends); then `fdatasync`, then records `(index, sha256)`. An index already received
   with the same hash → 200 at once; with a different hash → 409 `chunk_mismatch` (the client must start
   over with a **new** `content_id`). Concurrent PUTs of different indexes are fine; of the same index, the
   second waits for the first and then answers like a repeat. ENOSPC → 507 `insufficient_storage`.
3. `POST …/commit {manifest_hash, node?: NodeOp, stash_item?: CreateStashItemRequest}`. The server checks
   every chunk is present (else 409 `chunks_missing` with the status) and the manifest (else 422
   `manifest_mismatch`), `fsync`s the `.part`, and in **one transaction** marks the content committed and,
   if given, applies the node op (create, or update with `expected_version`) or creates the stash item
   (whose `content_id` must be this content). Then it renames the `.part` to
   `<area>/content/<aa>/<bb>/<hex>` and `fsync`s the directory (§10.2 explains the crash order). If the
   attached op fails (name taken, version conflict, parent gone), the content **stays committed** and the
   response carries the op's result: the client fixes the op and sends it through `nodes/batch` (or
   `stash/items`) referencing the committed content, without uploading again. A committed content that
   nothing references after 24 h is garbage (§10.5).
4. Abort: `DELETE /v1/vault/uploads/{id}`. Idle uploads expire after 48 h (files removed).

`UploadStatus.received` is a bitmap (`bytes`, bit `i` = byte `i/8`, bit `i%8`, LSB first) so 16384 chunks
fit in 2 KiB.

### 6.4 Node writes: `POST /v1/vault/nodes/batch`

`NodeBatchRequest {ops: NodeOp[]}`, ≤ 200 ops, applied **in order in one transaction**; each op gets a
`NodeOpResult`; a failed op does not abort the others (as Sync's batch). Several ops on one node chain
(`expected_version` of the second = first + 1).

| Op | Fields | Server effect |
|---|---|---|
| `create` | `node_id, parent_id, folder, name_tag, meta, content_id, thumb_id` | new node, version 1. Same `node_id` again with the same `op_id` → the original result (`replayed`); with another `op_id` → `node_exists` with `current` |
| `update` | `node_id, expected_version`, and the **complete new state** of the mutable fields: `parent_id, name_tag, meta, content_id, thumb_id, trashed` | applies the differences: move (cycle/depth/parent checks), rename (name tag), content change (old state kept as a version), trash (sets `trashed_at_ms`), restore (clears it; name and parent re-checked), meta. Version + 1, seq + 1. Version mismatch → `version_conflict` with `current` |
| `purge` | `node_id, expected_version` | the node must be a trash root (else `not_trashed`); removes its subtree (tombstones) |

Every op carries `op_id`. The server keeps the last applied `op_id` per node: a repeated op with that
`op_id` answers `APPLIED, replayed = true` with the current node (so a retry after a lost answer is safe).
Results: `APPLIED {node}`, `CONFLICT {code, current}` (`version_conflict`, `name_taken` + `existing_node_id`,
`node_exists`), `REJECTED {code}` (`parent_*`, `cycle`, `too_deep`, `in_trash`, `not_trashed`,
`content_*`, `meta_too_large`, `too_many_nodes`, `quota_exceeded`, `bad_request`, `not_found`).

### 6.5 Downloads

`GET /v1/vault/contents/{id}/chunks/{i}` returns exactly chunk `i`'s ciphertext. The client checks the
`Veyra-Chunk-Sha256` header, then the AEAD. Contents of either area are readable by the owning account while
they are committed (a deleted stash item's content is 404 as soon as it is gone). No byte ranges inside a
chunk in v1 (the share viewer of v1.5 may add `Range` on the whole content). `ETag` lets a client cache
chunks safely (contents are immutable).

`POST /v1/vault/contents/small {content_ids ≤ 100}` → `{items: [{content_id, chunk (the single chunk's
ciphertext), chunk_sha256}], missing: [ids]}` for committed single-chunk contents ≤ 256 KiB (others go to
`missing`): thumbnails for a whole grid in one request.

## 7. Flows and conflict rules (client)

### 7.1 Upload a file into the Vault

1. Source: a path (OS drop, picker, clipboard file list) or a spool file (clipboard image, page drag
   contents, bridge slices; spool holds **ciphertext only**, §11.3). Stat it (size, mtime). Pick
   `content_id`, FK; compute geometry (§4.6). Persist the transfer (`index.db`: source, size, mtime, IDs, each acknowledged chunk's SHA-256 (32 bytes per index: the manifest of a resumed upload uses them, the server does not return them),
   FK sealed with the local wrap key) **before** the first request.
2. `CreateUpload`; read the source chunk by chunk (≤ 4 chunks in flight per file, ≤ 6 per device, ≤ 3 files
   at once), seal, PUT. Hash the plaintext as it streams (`content_hash`); a resumed upload re-reads the
   already-sent chunks only to finish the hash (local disk read, nothing sent).
3. Before commit, re-stat the source: size or mtime changed → abort this upload, start again with a new
   `content_id` ("The file changed while uploading; starting over"). Missing → transfer failed
   `source_missing`.
4. Build the meta (name repaired per §3.1, name tag for the target folder) and commit with a `create` op.
   `name_taken` → retry the create with "stem (2).ext" (…up to 99), via `nodes/batch`, content already
   committed. `parent_trashed`/`parent_not_found` → create in the Vault root with a notice.
5. The new node appears on every device at once (the commit is the first time it exists). Until then the
   uploading device shows a **local placeholder** (state `uploading` with progress), never seen elsewhere.
6. Thumbnail: if the UI supplies one (`vault.setThumbnail`), the client uploads it as its own content
   (single chunk) and sends an `update` (thumb + meta) with `expected_version`; a conflict → refetch and
   retry once, then give up (thumbnails are optional and regenerated later).

**Folders from the OS** (drop of a directory): create the folder nodes first (one batch per level, names
repaired, `name_taken` on the top folder → "name (2)"), then upload the files into them. Symlinks and special
files are skipped (counted in the notice). Hidden/system files are uploaded (no silent filtering) except
`desktop.ini`, `Thumbs.db`, `.DS_Store`.

### 7.2 Download / open

- **Open in a tab** (images, video, audio, PDF, plain text; §11.5): the scheme handler decrypts chunk by chunk
  on demand, serving HTTP Range; nothing plaintext is written to disk.
- **Download** (§11.6): write to `<download dir>/<name>.vaultpart` (hidden temp next to the target),
  decrypt every chunk (header SHA, AEAD), compare `manifest_hash` and `content_hash`, `fsync`, then rename
  to a free name (`name.ext`, `name (1).ext`, …) and set the Mark-of-the-Web on Windows (`ZoneId=3`, no URL).
  Any failure deletes the temp file: a partial or wrong file never appears under its real name.

### 7.3 Local operations and the outbox

Every user action is an **intent** stored in the outbox of `index.db` before the UI shows it as done
(optimistic view, item marked `pending` until applied). Intents per node apply in order; intents on
different nodes are batched (≤ 200). Offline, intents wait; the view keeps showing them.

| Intent | Sent as | On `version_conflict` (another device wrote first) |
|---|---|---|
| rename (name) | update | rebase: take `current`, set my name, new name tag, reseal, retry (my rename wins; their other changes stay) |
| move (parent) | update | rebase, retry; target folder gone or trashed → dropped, notice "Couldn't move X: the folder was deleted" |
| set tags (add/remove sets) | update | rebase (apply my add/remove sets to current tags), retry |
| trash / restore / purge | update / purge | rebase and retry if still meaningful (already trashed → done) |
| edit note text | update | if `current` note text ≠ my base text: **keep both**: my text becomes a new note "Title (conflict from <device> <time>)" in the same folder; theirs stays; notice with both |
| replace file content (new version) | commit + update | if `current.content_id` ≠ my base content: **keep both**: my content becomes a new file "name (conflict from …).ext" (content already committed, no re-upload); notice |
| set thumbnail | update | refetch once; drop if the content changed |

- `name_taken` on rename/move by the **user** (interactive): reply to the UI with `name_taken` so it can
  say "A file named X already exists" and let the user choose; on move of many items and on uploads/copies:
  "keep both" names automatically, one notice for the batch.
- Node **trashed by another device** meanwhile (`in_trash`, or `current.trashed`): field intents are dropped
  (notice); content and note edits are **kept both** as new items in the original folder (or the root if it
  is gone). Node **purged** meanwhile (tombstone, `not_found`): same, recreated as a new node.
- Five conflicts in a row on one intent: back off and retry at the next sync (as Sync).
- Copy: a `create` per node referencing the same `content_id` (and thumb); the FK goes into the new meta.
  No upload. Folder copies copy the subtree (≤ 10,000 nodes per copy in v1; more: refused with a message).

### 7.4 Rollback and integrity checks

The client remembers the highest vault and stash seq and the highest version seen per node (as SYNC-028): a
lower head without a `purged_seq` explanation, or a lower node version, shows "Server presented older data"
in the Vault status (and in `veyra://sync-internals`, Vault block). AEAD/metadata mismatches are integrity
errors: the item is hidden from the view, listed in diagnostics, and never "repaired" automatically.

## 8. Change feed and events

### 8.1 Feeds

`GET /v1/vault/changes` and `GET /v1/stash/changes` follow SYNC_PROTOCOL §6 and §12.4 exactly (one "collection"
each): records with `seq > since` in seq order, `more` + `next_since`, `head_seq`, `purged_seq`; 410
`resync_required` when `0 < since < purged_seq` (unless the `purged` continuation of a full read matches);
the last page's `next_since` is the head. Tombstones: purged nodes 120 days, stash items 31 days (> max
lifetime). The vault feed carries every node write (moves, renames, trash, thumbnails) and tombstones; the
stash feed every create, thumbnail update and delete/expiry/move.

Client algorithm: at start, on events, after reconnects and on "Sync now": read changes until `more` is false,
open each meta, update `index.db` (FTS) in one transaction per page, then store the cursor. 410 → full read
with mark-and-sweep of the local index (nodes the full read did not return are removed locally; pending local
intents on them follow §7.3 "purged").

### 8.2 Events (`GET /v1/events?topics=vault`)

The existing endpoint with a `topics` query (comma-separated; v1 knows `vault`). Without `topics` it behaves
exactly as today (Sync clients unchanged). With `topics=vault` the stream sends only:

```
event: hello
data: {"vault":812,"stash":40,"keyring":3,"prefs":5}

event: vault            (vault seq moved)
data: {"seq":813}

event: stash            (stash seq moved: item added, thumbnail, deleted, expired, moved; or the lifetime changed)
data: {"seq":41,"ttl_seconds":86400}

event: keyring          (keyring replaced)
data: {"version":4}

event: prefs
data: {"version":6}

event: revoked          (this device was revoked; the stream ends)
: ping                  (every 25 s, as Sync)
```

Events carry no names or IDs of items. Counts toward Sync's 4 streams per device (the Vault client uses one,
the sync engine one). Reconnect and polling fallback exactly as SYNC_PROTOCOL §10 (poll `GET /v1/vault/info`
every 60 s while the stream is down: it carries both seqs).

## 9. Stash

- **Lifetime** (`ttl_seconds`): account setting on the server, default 86400; `PUT /v1/stash/settings
  {ttl_seconds}` accepts 600…2,592,000 (else 400 `bad_request`). Every live item expires at `created_at_ms +
  ttl_seconds` with the **current** setting, so changing it reschedules every item: shorter can delete items
  at once (the UI shows "3 items older than 1 hour will be deleted now" and asks), longer keeps items longer.
  The settings PUT bumps the stash seq and sends the `stash` event with the new `ttl_seconds`.
- **Expiry**: a server timer every 60 s deletes items with `expires_at_ms ≤ now` in one transaction per
  account (tombstones, seq + 1, event) and **deletes their contents' files right away** (no grace period:
  the owner expects them gone). Clients never delete on their own clock; they hide items whose
  `expires_at_ms ≤ now_ms` (server-clock corrected) until the server confirms.
- **Create**: text and links live in the meta only (`content_id` empty). Images and files upload as
  contents in area `stash` and are attached in the commit (`stash_item`), so an item appears only complete.
  The popover shows the local placeholder with progress meanwhile.
- **Move to Vault** (`POST /v1/stash/items/{id}/to-vault {node: create op}`): in one transaction the
  server checks the item is live, the op's `content_id`/`thumb_id` equal the item's (or are empty for
  text/link items), creates the node (all §5.1 checks), tombstones the item, moves the content(s) to area
  `vault` (quota moves with it) and queues the file relocation (§10.3). The client builds the node meta from
  the item meta with the **same FK** (text → NOTE titled by its first line, ≤ 60 characters; link → LINK;
  image/file → FILE), name repaired, destination = the last "Move to Vault" folder (prefs, default root);
  `name_taken` → "keep both" name. Nothing is uploaded again.
- **Thumbnail**: `PATCH /v1/stash/items/{id} {expected_version, meta, thumb_id}` (thumb content uploaded
  first, area `stash`).
- **Limits**: item ≤ 2 GiB, ≤ 1000 live items, ≤ 20 GiB per account (`stash_full`, 507). Text items ≤ 60
  KiB inline; longer pasted text becomes a `.txt` file item.

## 10. Server storage and operations

### 10.1 Folders on the mini PC (already created by the 2026-11-27 reorganization, empty, `root:root 755`)

```
/mnt/data/veyra/vault/                 mounted in veyra-sync as /vault      (owner 65532:65532, mode 700)
  README.txt                           what this is, in plain words (kept; text updated by A at deploy)
  vault.db  vault.db-wal  vault.db-shm Vault + Stash metadata (encrypted names/tree/tags; never edit)
  content/<aa>/<bb>/<32 hex>           committed Vault contents: encrypted, immutable, one file per content
  uploads/<32 hex>.part                unfinished uploads (deleted after 48 h idle); <hex>.reloc during a move from Stash
  backups/vault-YYYYMMDD-HHMMSS.db     daily verified snapshots of vault.db (30 kept)
/mnt/data/veyra/stash/                 mounted as /stash                     (65532:65532, 700)
  README.txt
  content/<aa>/<bb>/<32 hex>           committed Stash contents (deleted when the item expires)
  uploads/<32 hex>.part
```

`<aa>/<bb>` = the first two and next two hex characters. Both folders are on the big disk (`/mnt/data`,
ext4). They are two Docker bind mounts, so a rename between them fails (EXDEV): moving Stash → Vault copies
(§10.3). Deploy step (A, with the owner's go-ahead): `chown -R 65532:65532 /mnt/data/veyra/vault
/mnt/data/veyra/stash && chmod 700 …`, and update the two rows of `/mnt/data/veyra/README.md` (source:
`server/minipc/data-veyra-README.md`, from the reorganization branch) from "Reserved" to the layout above.

Compose (`server/veyra-sync/docker-compose.yml`, after the reorganization merge): add

```yaml
    volumes:
      - /mnt/data/veyra/sync:/data          # (existing line, path per the reorganization)
      - /mnt/data/veyra/vault:/vault
      - /mnt/data/veyra/stash:/stash
    environment:
      VEYRA_VAULT: "on"                     # on | off
      VEYRA_VAULT_DIR: /vault
      VEYRA_STASH_DIR: /stash
      VEYRA_VAULT_RESERVE: "50GiB"          # free space on /mnt/data the Vault never uses (other projects live there)
      VEYRA_VAULT_ACCOUNT_QUOTA: "0"        # 0 = no per-account limit
      VEYRA_VAULT_BACKUP_AT: "03:40"        # UTC
```

`mem_limit: 256m`, `read_only: true` and the rest stay; the server streams chunks (no 4 MiB buffers per
request beyond small fixed copy buffers) and caps concurrent chunk writes server-wide at 32.

### 10.2 Durable writes and crash order

- Chunk: `pwrite` into `.part` → `fdatasync` → record `(index, sha)` in `vault.db`. A crash before the record
  just means the chunk is sent again.
- Commit: `fsync(.part)` → DB transaction (content `committed`, path = final, attached op) → `rename(.part,
  final)` → `fsync(dir)`. At **startup** the server reconciles: a committed content whose final file is
  missing but whose `.part` exists is renamed now; reads in between serve from the `.part`. A committed
  content with neither file is marked `damaged` (reported by `admin vault stats` and to clients as
  `damaged`).
- `vault.db`: WAL, `synchronous=FULL`, one writer (the store's mutex, as `sync.db`), schema version table,
  migrations at start, refuse a newer schema (SRV-015 style).
- Never overwrite a content file: contents are immutable; a new version is a new content.

### 10.3 Relocation (Stash → Vault)

After `to-vault`, the content row has `area = vault` but its file is still under `/stash`. A background job
copies it to `/vault/uploads/<hex>.reloc` (streaming, verifying chunk hashes as it reads), `fsync`, renames
into `/vault/content/…`, `fsync(dir)`, updates the row's path in a transaction, then unlinks the stash file.
Idempotent after a crash (a finished final file with the right size and hashes is adopted; stray `.reloc`
files are deleted). Reads use whatever path the row holds, so the item is readable throughout.

### 10.4 Quota, usage and full disks

- `used` per account = Σ `cipher_size` of distinct contents referenced (§5.2) + open uploads' declared sizes
  (reserved at create). Reported as `vault_bytes`, `trash_bytes`, `versions_bytes`, `stash_bytes`,
  `uploads_bytes`.
- `available_bytes = min(quota − used (if quota > 0), disk_free − reserve)` (≥ 0). `capacity_bytes = used +
  available_bytes`. The UI shows "**24 GB of 586 GB**" (used of capacity) with a hint on hover: "586 GB is
  what is free for the Vault on the server's disk after keeping 50 GB for other things". (Owner's mock said
  "/ 850 GB": that is the whole disk; showing usable space is the honest number. §17 D-1.)
- Every upload create, commit and node write that adds a reference checks `available_bytes`; ENOSPC
  anywhere → 507 `insufficient_storage` and the content stays uncommitted (no partial state). Deleting
  frees space only when the trash is emptied / purged (and after the dead-content grace, §10.5).

### 10.5 Background jobs (one goroutine, timers; all also run by `admin vault gc`)

| Job | When | Does |
|---|---|---|
| Stash expiry | every 60 s | §9 |
| Trash purge | every 10 min | trash roots older than 30 days → purge (§5.4) |
| Version expiry | every 10 min | versions older than 30 days, or beyond 20 per node |
| Upload expiry | every 10 min | uploads idle 48 h → delete `.part`, rows |
| Dead content | every 10 min | committed contents with no reference → `dead` (time noted); vault `dead` older than **7 days** → file deleted (grace lets a vault.db snapshot restore still find its files); stash dead → deleted at once; unreferenced committed contents younger than 24 h are left alone (a commit whose attach failed) |
| Relocation | every 1 min | §10.3 |
| Tombstone compaction | every 6 h | vault tombstones > 120 days, stash > 31 days; raises `purged_seq` |
| Account cleanup | at start + hourly | accounts in `vault.db` that no longer exist in `sync.db` (or marked deleting) → all rows and files removed |
| Backup | daily 03:40 UTC | `VACUUM INTO /vault/backups/vault-….db`, `PRAGMA integrity_check`, keep 30 |
| Scrub | Sunday 04:00 UTC, throttled to 50 MB/s | re-read every committed content, compare size + chunk hashes; mismatches → `damaged` (logged, counted) |

Account deletion (`DELETE /v1/account`, `admin delete-account`): after the `sync.db` transaction the server
marks the account deleting in `vault.db` and the cleanup job removes everything (rows at once, files in the
background). Open Vault event streams end with `revoked` like Sync's.

### 10.6 Admin (inside the container)

```
veyra-sync admin vault stats                      # accounts, nodes, contents per area/state, bytes, uploads, dead bytes pending, damaged, disk free/reserve
veyra-sync admin vault usage <username|account>   # that account's usage breakdown
veyra-sync admin vault quota <username|account> <size|0>
veyra-sync admin vault gc [--now]                 # run every job once; --now also deletes dead vault contents without the 7-day grace
veyra-sync admin vault scrub [--account X] [--sample N]
veyra-sync admin vault backup | backups | verify [file]
veyra-sync admin vault reconcile                  # the startup reconciliation, on demand (report only unless --fix)
```

Restore of `vault.db` = as Sync's restore (stop, keep the old file, copy the snapshot, chown/chmod, start),
then `admin vault reconcile --fix`: nodes whose content files were deleted after the snapshot (older than the
7-day grace) show as `damaged`.

### 10.7 Backups of the content (big)

The daily backup covers `vault.db` only. Contents can be hundreds of GB: they are **not** copied anywhere
today. Unlike Sync, devices do **not** keep a full copy of the Vault (only what they cached or downloaded),
so a dead disk loses Vault files. Contents are immutable, which makes an incremental off-disk copy cheap
(`restic` or `rsync` of `/mnt/data/veyra/vault` to a USB disk or another machine, nightly, after the 03:40
snapshot). Owner decision D-2 (§17); the UI's Settings shows "Server backup: database only" honestly.

### 10.8 Logs

Route pattern, status, duration, bytes, as Sync (SRV-006). Never IDs, names, tags, tokens, sizes per item or
client addresses. Background jobs log counts only ("stash expiry: 3 items, 12 MB").

## 11. Client architecture (C++, `app/features/vault/`)

### 11.1 Modules

```
app/features/vault/
  core/                    CEF-free, unit tested (tests/unit/vault_*_test.cc)
    vault_types.h          IDs, enums, limits, plaintext/wire structs, status/transfer/view structs
    vault_crypto.h/.cc     §4 (keyring, envelopes, chunks, hashes, name tags); uses sync/core/protocol_crypto
    chunk_layout.h/.cc     §4.6 geometry, plaintext Range → chunk mapping
    name_rules.h/.cc       §3.1 validation/repair, fold, keep-both names, category from mime/extension
    vault_pb.h/.cc         protobuf codec of api.proto/meta.proto (on sync/core/pb.h)
    vault_api.h/.cc        HTTP calls of §6 over sync::Transport + AccountLink tokens
    account_link.h         what the Vault needs from Sync (implemented in sync_link.cc)
    file_io.h              file reading/writing/stat interfaces (implemented in cef_file_io.cc / tests)
    vault_store.h/.cc      index.db: nodes + FTS5, stash, outbox, transfers, cursors, kv
    transfers.h/.cc        upload/download state machines, resume, verification
    vault_engine.h/.cc     feed, intents/outbox, conflicts, stash, usage, events stream
  vault_service.h/.cc      process-wide (like SyncService): one engine per install, listeners per profile
  vault_feature.cc         Feature "vault": vault.* bridge commands, events, commands registry entries
  stash_feature.cc         Feature "stash": stash.* bridge commands, events, global shortcut
  vault_scheme.h/.cc       veyra://vault-file/ resource handler (Range, decrypt, CSP)
  drop_tracker.h/.cc       CefDragHandler data of the sidebar and the vault page (paths, contents, links)
  sync_link.cc             AccountLink over sync::Engine (+ the rotation hook)
  cef_file_io.cc           FileIo for the browser (UTF-8 paths, utf8_path.h)
  clipboard.h + app/platform/win/clipboard_win.cc, app/platform/mac/clipboard_mac.mm   read/write OS clipboard
```

The headers in `core/` written with this spec are **contracts for B's own structure**: B may refine them
(add members, split files) as long as the HTTP behaviour (§6), crypto (§4, vectors) and the bridge
(`docs/bridge/vault.md`) stay as specified.

### 11.2 Account and keys (AccountLink)

Signed in to Sync = Vault available (VLT-001). `AccountLink` gives: server URL and ID, account ID, device ID
and name, current epoch and ARK, the previous ARK (rotation), bearer tokens (shared with the sync engine's
`ApiClient`, one token per device), the device list (names for "added by"), metered state, and observers for
sign-in/out, revocation and ARK changes. B adds the needed public accessors to `sync::Engine` and a
**rotation hook**: in `engine_rotation.cc`, after the new keys are adopted (`keys_put`) and before the
collection resets, the engine calls `RotationHook::OnArkRotated(prev_ark, prev_epoch, new_ark, new_epoch,
done)`; the Vault re-seals the keyring (§4.2); `done(false)` (network) leaves the rotation pending exactly like
an unfinished reset (retried at the next key check; no password needed). Sign-out / device removed / account
deleted → the Vault engine stops, wipes `index.db`, cache and spool (local data only; the server keeps the
Vault).

### 11.3 Local storage (account-wide, `<user data root>/Veyra/vault/`)

| Path | What |
|---|---|
| `index.db` | SQLite (WAL, `DbWorker`): `nodes` (decrypted fields for the UI: name, fold, ext, kind, category, mime, size, tags, dates, devices, parent, version, max version, seq, trash, content/thumb IDs, the **meta envelope as received**), `nodes_fts` (FTS5: name, tags, note text, link URL + title; `unicode61 remove_diacritics 2`, prefix 2/3), `stash`, `outbox` (intents, §7.3), `transfers` (§7.1; FK sealed with `vault.local`), `kv` (cursors, keyring envelope, prefs envelope, seen heads) |
| `cache/` | **ciphertext** chunks as received (`<content hex>/<index>`), LRU, default limit **512 MiB** (setting: 256 MiB / 512 MiB / 2 GiB / 8 GiB; C: is nearly full on the owner's PC), never plaintext |
| `spool/` | ciphertext chunks of uploads whose source is not a file (clipboard image, page drag, bridge slices), deleted after commit or abort |

Keys never go into `index.db` in the clear: the keyring is unsealed from its envelope with the ARK at start
and kept in memory; FKs are read from meta envelopes when needed (and for unfinished uploads from the
sealed transfer row). Decrypted names, tags and note text **are** in `index.db` (for search), like bookmarks
and history in their databases (accepted, §14). Private windows never touch any of it.

### 11.4 Threads

Engine, store calls and bridge on the UI thread (like Sync); sealing/opening chunks (≈ 4 ms per 4 MiB) and
file reads/writes on background threads (`Env::RunInBackground` or a small dedicated pool, ≤ 4 threads);
`index.db` writes on its `DbWorker`; the scheme handler on the IO thread, asking the engine through
`PostToUi` and getting decrypted chunks back by callback. Memory: ≤ 8 chunks in flight per device (≤ 32 MiB),
a decrypted-chunk LRU of 32 MiB for the scheme handler.

### 11.5 `veyra://vault-file/` (viewer scheme handler)

- URLs: `veyra://vault-file/n/<node_id>/<version>/<name>` (a node's content at that version),
  `veyra://vault-file/v/<node_id>/<version>/<name>` (a kept older version, §5.3),
  `veyra://vault-file/s/<item_id>/<name>` (a stash item), `veyra://vault-file/t/<node_id>/<version>` and
  `…/ts/<item_id>` (thumbnails, `image/webp`). `<name>` is cosmetic (percent-encoded, for the tab title and
  "Save as"). Built only by the browser and handed to the UI in item views.
- Its own origin with **no bridge** (`IsBridgeUrl` false). Served on every normal profile's request context
  (not the private one). Navigation only by Veyra itself (`vault.open`, existing rule that web content cannot
  navigate to `veyra://`); subresource loads only from `veyra://vault`, `veyra://ui` and `veyra://vault-file`
  itself (initiator check on top of `IsForeignInternalSubresource`).
- Response headers: `Content-Type` from an allow-list (images `png jpeg gif webp avif bmp x-icon`, `svg+xml`
  (inert under the CSP), video `mp4 webm ogg quicktime`, audio `mpeg mp4 ogg wav webm flac aac`,
  `application/pdf`, `text/plain;charset=utf-8` for text, code, Markdown, CSV, JSON, **HTML** and XML);
  anything else is not opened in a tab (the UI offers Download). `Content-Security-Policy: default-src
  'none'; img-src veyra://vault-file data:; media-src veyra://vault-file; style-src 'unsafe-inline';
  sandbox` (PDF: without `sandbox`, if Chromium's viewer needs it — B checks; if PDFs cannot be shown from a
  custom scheme, PDF becomes "Download" in v1), `X-Content-Type-Options: nosniff`, `Cache-Control:
  no-store`, `Accept-Ranges: bytes`, `Access-Control-Allow-Origin: veyra://vault` or `veyra://ui` (echo of an
  allowed initiator, so the UI can draw thumbnails into a canvas), `Cross-Origin-Resource-Policy:
  same-site`.
- Range: parse `bytes=a-b` / `a-` / `-n` (single range; multi-range → 200 full), map to chunks
  (`chunk_layout.h`), fetch from cache or server, open, slice; 206 with `Content-Range`, 416 when out of
  range. Prefetch the next chunk for media. An AEAD or hash failure ends the response with an error (the
  player shows an error; nothing wrong is ever served).

### 11.6 Getting bytes in and out (D13, D14)

- **OS drops** (files, folders) onto the vault page or the stash popover: `drop_tracker` records
  `CefDragData` at `OnDragEnter` of that browser (file paths; for drags from web pages also file contents +
  name, link URL + title, text). The page's `drop` handler calls `vault.drop` / `stash.drop` with what it
  saw (count, names, sizes); the browser matches it with the recorded drag (same browser, ≤ 2 min, same
  count) and uploads from the paths (or spools the contents). If there is no match (e.g. Chrome-style tabs do
  not deliver `OnDragEnter`), it answers `{accepted: false}` and the page falls back to the slice path
  (`vault.uploadBegin/Chunk/End`, ≤ 1 MiB base64 slices, ≤ 2 GiB). B checks early which case Chrome-style tabs
  are in and notes it in the bridge doc.
- **Paste** (Ctrl/Cmd+V outside text fields, and the Paste buttons): the page calls `vault.paste` /
  `stash.paste`; the browser reads the OS clipboard: file list (`CF_HDROP` / `NSPasteboard` file URLs) →
  files; image (PNG, else DIB/TIFF converted to PNG via `CefImage`) → "Pasted image <date time>.png"; text →
  a single http(s) URL becomes a link, anything else text (Stash) or a note (Vault).
- **Picker**: `CefBrowserHost::RunFileDialog` (open multiple; open folder).
- **Copy** (`stash.copy`, `vault.copyToClipboard`): text/URL → clipboard text; image ≤ 32 MiB → PNG (+ DIB on
  Windows); other files: not in v1 (the UI shows Download).
- **Download**: native direct write (§7.2) into the profile's `downloads.directory` (else the OS Downloads
  folder); "Save as…" uses the save dialog; progress in the Vault transfers tray; "Show in folder" after.
  (Downloads do not appear in `veyra://downloads` in v1.)
- **Metered networks**: transfers of files > 50 MiB wait on a metered connection unless Settings → Vault &
  Stash → "Large transfers on metered connections" is "Allow"; with Sync's "Nothing" mode everything waits.

### 11.7 Thumbnails (client-generated, encrypted)

The UI makes them and hands them over (`vault.setThumbnail`, `stash.setThumbnail`: WebP ≤ 64 KiB, longest
side ≤ 320 px): from the dropped `File` right away (`createImageBitmap`, `OffscreenCanvas.convertToBlob
('image/webp', 0.8)`; videos in the vault page: a `<video>` frame at 1 s), or later for items without one
(`<img crossorigin>` from `veyra://vault-file`, drawn into a canvas). The browser uploads it as a content and
attaches it (§7.1 step 6). Images ≤ 8 MiB without a thumbnail may be shown directly (scaled by CSS).

### 11.8 Commands registry and shortcuts

`vault.open` ("Open Vault", palette) opens or focuses `veyra://vault/`; `stash.open` ("Open Stash",
**Ctrl/Cmd+Shift+S**) opens the stash popover in the window's sidebar (event `stash.show {windowId}`); both
hidden in private windows. In the vault page the page handles its own keys (§12.6); B makes sure Ctrl/Cmd+K,
F2, Delete and Ctrl/Cmd+A reach the page (not swallowed by Chrome's accelerators).

### 11.9 Internal page `veyra://vault/`

Host `vault` added to `kInternalPageHosts` (`app/core/internal_pages.h`), `ui/vault.html`. Its CSP (header in
`app/core/ui_scheme.cc`, meta in `ui/vite.config.ts`, both must match) is the strict one plus `img-src 'self'
data: veyra://vault-file; media-src veyra://vault-file`. The sidebar's CSP gains `img-src … veyra://vault-file`
(stash thumbnails). In a private window the page shows "Vault isn't available in private windows" (commands
answer 403).

## 12. UI design

Veyra's look: calm surfaces, hairline borders, one accent, generous spacing, the Fold mark. Everything below
uses the tokens in `ui/src/styles/tokens.css` (`--bg`, `--surface`, `--surface-hover`, `--border`,
`--text-primary/secondary`, `--accent`, `--tab-active` for selection, `--warning`, `--skeleton`, `--radius-*`,
`--space-*`, `--motion-*`, `--mono-*` for letter tiles), follows light/dark, the accent and the selected
**finish** (`initPageTheme()`; opt-in finish tokens `--sheen`, `--edge-highlight`, `--glass`,
`--shadow-raised` on cards and popovers). No new colors except through tokens; no emoji in the UI.

### 12.1 The page (`veyra://vault/`, `ui/src/pages/vault/`)

```
┌───────────────┬──────────────────────────────────────────────────────────────┬──────────────────┐
│ ◣◤ Vault      │  Home                    [ Search the Vault…        Ctrl K ] │  Stash        ⋯  │
│               │                                     [▦|☰] [Sort ▾] [+ New ▾] │  Deletes after   │
│ ⌂ Home        │  All  Files  Images  Videos  Documents  Links  Notes  #tags  │  24 hours        │
│ ▤ All files   │                                                              │ ┌──────────────┐ │
│ ⇅ Stash    3  │  Pinned                                                      │ │ ▣ photo.jpg  │ │
│ ◫ Collections │  ┌────────┐ ┌────────┐ ┌────────┐ ┌────────┐                 │ │ PC · 14:02   │ │
│ ◷ Recent      │  │▦▦      │ │▦▦      │ │ #work  │ │        │                 │ │ Deletes in 52m│ │
│ ⌫ Trash       │  │Projects│ │Photos  │ │ 38     │ │ + Pin  │                 │ └──────────────┘ │
│               │  │214 · 3G│ │1.2k    │ │        │ │        │                 │  …               │
│               │  └────────┘ └────────┘ └────────┘ └────────┘                 │                  │
│               │  Recent                                         View all →   │ ┌ ─ ─ ─ ─ ─ ─ ┐  │
│               │  ┌──────┐ ┌──────┐ ┌──────┐ ┌──────┐ ┌──────┐ ┌──────┐       │   Drop to stash  │
│ ▁▁▁▁▁▁▁▁▁▁▁   │  │thumb │ │thumb │ │ ¶    │ │ 🔗   │ │thumb │ │ PDF  │       │ └ ─ ─ ─ ─ ─ ─ ┘  │
│ 24 GB of 586  │  │name  │ │name  │ │note  │ │link  │ │      │ │      │       │                  │
│ ● Connected   │  │2.4MB·│ │      │ │      │ │      │ │      │ │      │       │                  │
│ ⚙ Settings    │  └──────┘ └──────┘ └──────┘ └──────┘ └──────┘ └──────┘       │                  │
└───────────────┴──────────────────────────────────────────────────────────────┴──────────────────┘
```

- **Left navigation** (220 px; icons only below 900 px wide; a top bar below 600 px): the Vault mark (Fold
  mark + "Vault" wordmark in `--wordmark`), **Home**, **All files** (folder browser), **Stash** (count),
  **Collections**, **Recent**, **Trash**. "Shared" appears with sharing (v1.5), not before. At the bottom:
  the storage meter (thin bar in `--accent`, `--warning` above 90 %, text "24 GB of 586 GB"), the
  **connection line** ("● Connected · thelostminipc", "● Syncing 3 items…", "○ Offline — changes wait",
  "● Server storage full"), and **Settings** (opens `veyra://settings/#vault`).
- **Top bar**: title or breadcrumb (`All files › Projects › 2026`, each crumb a drop target), the **search
  field** (placeholder "Search the Vault", hint `Ctrl K` / `⌘K`), view toggle (grid / list), sort (Name,
  Date modified, Date added, Size, Kind; folders first), **New** menu (Folder, Note, Link, Upload files…,
  Upload folder…).
- **Filter chips**: All · Files · Images · Videos · Documents · Links · Notes; active tag filters appear as
  removable chips; typing `#` in search suggests tags. Search syntax: words (prefix match), `#tag`,
  `type:image|video|audio|document|archive|note|link|folder`, `ext:pdf`, quotes for phrases. Results show
  their folder path. Scope: the whole Vault by default; "In this folder" toggle when searching from a folder;
  "Include Stash" toggle.
- **Home**: Pinned (folders and tags the user pinned: cards with a 2×2 thumbnail mosaic or a large icon,
  name, item count and size; the last card "Pin a folder or tag" explains how), Recent (12 newest added or
  changed, all devices), Tags (top 20 as chips), and the **Stash column** on the right (≥ 1200 px wide; a
  section on Home below that).
- **Grid cards** (160–200 px, square thumbnail area with `object-fit: cover`, kind icon or a letter tile
  `--mono-*` when there is no thumbnail, name (2 lines, middle-ellipsis keeps the extension), meta line
  "2.4 MB · 3 h ago · PC", up to 3 tag pills (+N)); **list rows** (32 px, `--row-h`): icon, name, tags,
  modified, size, kind, added by. Selection = `--tab-active` with an accent outline; hover `--surface-hover`.
  Uploading items show a progress ring over the thumbnail and "Uploading 42 %"; pending ones a small clock;
  failed ones a `--warning` badge "Upload failed · Retry"; damaged ones "Damaged on server".
- **Details pane** (right, 320 px, toggled by `i` or Properties, Alt+Enter): preview (image, video poster,
  note text, link card), name (click to rename), kind and size, **Added** (date, time, device), **Modified**
  (date, time, device), **Original file date**, **Location** (path, click to open), **Tags** (editor),
  **Versions** ("3 earlier versions": time, device, size; Download, Restore), and "Stored on server" (size
  with padding, verified state).
- **Context menu** (right-click, context-menu key, Shift+F10; one for a selection): Open, Open in new tab,
  Download, Save as…, Rename (F2), Move to…, Copy to…, Tags…, Pin to Home / Unpin (folders), Copy text / Copy
  link / Copy image (notes / links / images), Properties (Alt+Enter), Move to Trash (Del). In Trash: Restore,
  Delete forever. On empty space: New folder, New note, New link, Upload files…, Paste, Select all.
  Implemented on the shared menu code (`ui/src/components/menu`, `dismiss.ts`).
- **Dialogs** (lazy chunks): Move/Copy to (folder tree with search and "New folder"), Tags (chips with
  suggestions; applies add/remove to the whole selection), New link (URL + optional title), Delete forever
  (confirm, counts), Empty trash (confirm).
- **Note editor**: opens in the details pane (or full width with Enter): title field + plain-text body
  (monospace toggle), autosaves 1 s after typing stops, shows "Saved" / "Saving…" / "Offline — saved on this
  device"; a conflict shows the notice "Edited on Mac at the same time — both versions kept" with "Show".
- **Quick look** (Space): an overlay with the image / video / audio / text / PDF (if viewable) at full size,
  arrows for next/previous, Esc closes, "Open in tab" and "Download".
- **Drop zone**: dragging anything over the page shows a full-page overlay ("Drop to upload to Projects" /
  over the Stash column: "Drop to stash"); an empty folder shows a large drop card ("Drop anything here —
  files, folders, images, links, text · or choose files"). Dropping on a folder card or a breadcrumb uploads
  into it (or moves Vault items into it when dragging within the page).
- **Transfers tray** (bottom right, while anything runs): "Uploading 3 of 7 · 1.2 GB left · 34 MB/s",
  expandable list (name, bar, speed, cancel / retry, "Show in folder" for finished downloads); collapses to a
  pill; finished items leave after 10 s.
- **Toasts** (existing `toast.ts`): "Moved to Trash · Undo" (Undo = restore), "Copied", "Saved to Downloads ·
  Show in folder", conflict notices, "Couldn't upload 2 files · Details".

### 12.2 States

| State | What the page shows |
|---|---|
| Signed out of Sync | Hero card with the Fold mark: "Your Vault lives on your own server. Sign in to Veyra Sync to use it." · button "Open Sync settings" |
| Server without Vault | "Your server doesn't have the Vault yet. Update veyra-sync to 0.3.0 or newer." |
| Loading (first sync) | Skeleton cards (`--skeleton`), "Getting your Vault ready…" with item count as it fills |
| Empty Vault | Large drop card + "New folder", "New note" buttons |
| Offline | Banner "Offline — showing what's on this device. Changes and uploads wait until the server is back." Browsing, search, notes and queued actions work; opening files works for cached chunks, else "Needs the server" |
| Syncing / uploading | Connection line, item badges, transfers tray |
| Conflict | Toast + both items marked "conflict copy" until opened |
| Quota / disk full | Banner (`--warning`) "Server storage is full. Free space (empty the Trash) or raise the limit." Uploads paused with that reason; everything else works |
| Integrity error | Item hidden; banner "1 item failed its integrity check and is hidden · Details" (diagnostics list) |
| Trash | Banner "Items in Trash are deleted forever after 30 days" + Empty trash; each card "Deletes in 12 days" |
| Error (other) | One sentence + Retry, never a stack trace |

### 12.3 Stash popover (sidebar, lazy chunk)

```
┌──────────────────────────────────────┐
│ Stash · 4          Deletes after 24 h │   header: title, count, lifetime (link to settings), [Open Vault ↗] [×]
├──────────────────────────────────────┤
│ ┌ ─ ─ ─ ─ ─ ─ ─ ─ ─ ─ ─ ─ ─ ─ ─ ─ ┐ │
│   Drop or paste anything     [+] [⎘] │   drop zone; + = choose files, ⎘ = paste; Ctrl/Cmd+V anywhere in the popover
│ └ ─ ─ ─ ─ ─ ─ ─ ─ ─ ─ ─ ─ ─ ─ ─ ─ ┘ │
│ [ Type a note or link…         ↵ ]    │   quick text input (Enter stashes; a URL becomes a link)
├──────────────────────────────────────┤
│ ▣  IMG_2041.jpg                       │   40 px thumbnail or kind icon
│    2.4 MB · Mac · 14:02 · Deletes in 52m │   meta line; "Deletes in" turns --warning under 1 h
│                      ⎘  ↓  ↗  ⇥  🗑   │   on hover/focus: Copy, Download, Open, Move to Vault, Delete
│ ¶  "meeting notes for…"               │
│ 🔗 github.com/…                        │
│ ▤  report.pdf  ▓▓▓▓░░ 61 %            │   uploading placeholder (this device only)
├──────────────────────────────────────┤
│ Clear all                  Open Vault │
└──────────────────────────────────────┘
```

- Anchored above the footer, as wide as the sidebar (min 260 px: it overlaps the page like other rail
  menus when the sidebar is narrower or collapsed, VT-002), max height 70 % of the window, scrolls inside.
  Registers with `dismiss.ts` (closes on outside press, Esc). Follows theme and finish (`--glass` if the finish
  defines it, `--shadow-popover`).
- Item click = default action: link → open in a new tab; image/video/PDF/text file → open in a tab; text →
  copy (toast "Copied"); other file → download. Keyboard: Up/Down move, Enter default action, Ctrl/Cmd+C
  copy, Delete delete, Ctrl/Cmd+V paste, Esc close; the list is a `listbox`, actions are buttons in each
  option's toolbar (reachable with Tab).
- "Deletes in": `< 1 min` "Deleting…", `< 1 h` "Deletes in 52m", `< 24 h` "Deletes in 5h", else "Deletes in
  3d"; refreshed every 30 s **only while the popover is open** (no idle timers, PERF-014).
- "Move to Vault" moves to the last-used folder (default the root), toast "Moved to Vault · Open". "Clear all"
  asks inline ("Delete all 4 items? · Delete · Cancel").
- Empty: the drop zone fills the popover: "Stash things here to get them on your other devices. Items are
  deleted after 24 hours."
- Signed out: "Stash uses your Veyra Sync account" + "Open Sync settings". Offline: items from the local copy,
  greyed actions that need the server, adds queue as "Waiting for the server".

### 12.4 Footer change (sidebar, eager, tiny)

Today: `[Veyra lockup] [Offline] … [Profile][Ambient][Settings]`. New:

```
[Fold+Veyra] [Profile] [Offline]  ………  [Stash][Ambient][Settings]
```

The **profile avatar moves left**, right after the lockup (the empty spot), the **Stash button** takes its
old place. Stash button: `icon-button` with a new `stash` icon (tray with an arrow, 24-unit grid, 1.75
stroke like `icons.ts`), `aria-label="Stash"`, title "Stash (Ctrl+Shift+S)"; a small count badge (accent dot
with a number ≤ 99, `aria-label` "Stash, 3 items") when items exist; it is also a drop target (dragover
highlights it; a drop opens the popover and stashes). The count comes from the `stash.changed` event (the
browser sends it once to each sidebar after `ui.ready` and on every change), so the sidebar makes **no call
at startup**. To fit 200 px sidebars, the footer is a size container: below 248 px the lockup shows only the
Fold mark (wordmark hidden), which also fixes the ROADMAP item "Footer Offline pill overlaps the logo". In
the collapsed rail the Stash button sits in the rail's footer stack above Settings. Private windows: no
Stash button. Budget: the button + event hook ≤ 1.5 KB of the sidebar's 94 KB; the popover, its model and
the "Deletes in" formatting are a lazy chunk (`src/components/stash/StashPopover.svelte`).

### 12.5 Settings section "Vault & Stash" (`veyra://settings/#vault`, lazy section)

Server and connection line; storage meter with the breakdown (Files, Trash, Versions, Stash) and "Server
backup: database only (files are not backed up yet)"; **Stash: Delete items after** — segmented `1 hour ·
24 hours · 7 days · Custom…` (custom: number + minutes/hours/days, 10 minutes…30 days; shortening asks first
with the count from `stash.previewTtl`); **Trash**: "Deleted forever after 30 days" + Empty trash (confirm);
**On this device**: cache size (256 MB · 512 MB · 2 GB · 8 GB) + Clear cache, "Large transfers on metered
connections" (Wait · Allow), downloads go to the Downloads folder setting (link to Downloads section); "Open
Vault". Signed out: the same hero as the page. Uses the shared controls (`ui/src/lib/controls`).

### 12.6 Keyboard and accessibility (VLT-012)

| Key | Action |
|---|---|
| Ctrl/Cmd+K, `/` | focus search (Esc clears, Esc again leaves) |
| Arrows, Home/End, PageUp/Down | move focus in the grid (2-D) or list; Shift extends the selection |
| Enter / Space | open / quick look |
| Ctrl/Cmd+A | select all in the view |
| Ctrl/Cmd+click, Shift+click | toggle / range selection |
| F2 | rename (inline field; Enter saves, Esc cancels) |
| Delete | move to Trash (in Trash: delete forever, with confirm) |
| Alt+Enter, `i` | properties / details pane |
| Backspace, Alt+Up | parent folder |
| Ctrl/Cmd+C / X / V | copy / cut items inside the Vault, paste them (move or copy); Ctrl/Cmd+V with OS clipboard content uploads it |
| Shift+F10, context-menu key | context menu |

The grid is an ARIA `grid` (rows of cells) with roving `tabindex`, `aria-selected`, `aria-multiselectable`;
the list view a `grid` with column headers (sortable, `aria-sort`); the folder tree in dialogs a `tree`.
Every icon button has a label; transfers and actions are announced in a polite live region ("3 files
uploaded"); drop targets have keyboard equivalents (Upload buttons, Move to…); focus is visible
(`--focus-ring`, `--focus-w`); `prefers-reduced-motion` turns transitions off; forced-colors mode keeps
borders and selection visible; text contrast ≥ 4.5:1 in both themes (thumbnail overlays get a scrim).

### 12.7 Budgets and code layout

`ui/vault.html` + `src/pages/vault/` (`main.ts`, `Vault.svelte`, `api.ts` (validated replies, like
`syncModel.ts`), `devMock.ts`, views and components). Eager JS for the page ≤ 70 KB (default budget; aim ≤ 55
KB): the note editor, dialogs, quick look, transfers list, details pane and context menu are lazy chunks.
Sidebar: + ≤ 1.5 KB eager. Settings: one lazy section (+ ≤ 1 KB to `sections.ts`).

## 13. Errors

HTTP status + `Error.code` (body) for routes; per-op codes in batch results.

| Code | HTTP | Meaning |
|---|---|---|
| `bad_request` | 400 | malformed request, invalid ID, field out of range |
| `bad_chunk_length` | 400 | chunk body length ≠ expected for that index |
| `unauthorized` / `token_expired` / `device_revoked` | 401 | as Sync |
| `not_found` | 404 | unknown node / content / upload / item, or keyring/prefs not created yet |
| `version_conflict` | 409 (keyring, prefs, stash PATCH) / per op | CAS failed; per op with `current` |
| `name_taken` | per op | another live node in that folder has the same name tag (`existing_node_id`) |
| `node_exists` | per op | create with an existing `node_id` and another `op_id` |
| `item_exists` | 409 | stash create with an existing `item_id` and another `op_id` |
| `upload_mismatch`, `upload_committed`, `chunk_mismatch`, `chunks_missing` | 409 | §6.3 |
| `chunk_hash_mismatch`, `manifest_mismatch` | 422 | data differs from its declared hash (resend / start over) |
| `parent_not_found`, `parent_not_folder`, `parent_trashed`, `cycle`, `too_deep`, `in_trash`, `not_trashed`, `content_not_found`, `content_wrong_area`, `meta_too_large` | per op (REJECTED) | §5.1, §6.4 |
| `request_too_large` | 413 | as Sync |
| `resync_required` | 410 | feed below `purged_seq` |
| `rate_limited` | 429 | as Sync (+ more than 6 chunk transfers at once per device) |
| `too_many_uploads` | 429 | 64 open uploads |
| `quota_exceeded`, `insufficient_storage`, `too_many_nodes`, `stash_full` | 507 | §10.4, §9 |
| `vault_unavailable` | 503 | Vault switched off or its folders missing/unwritable |
| `internal` | 500 | as Sync |

Client mapping (bridge, `docs/bridge/vault.md`): transfer errors `network`, `server`, `quota`, `disk_full`
(server), `local_disk` (this device), `integrity`, `source_changed`, `source_missing`, `cancelled`.

## 14. What the server sees (metadata) and what it does not

**Sees** (per account): that the Vault is used; per node: random node ID, **parent ID (the shape of the
tree: how many items per folder, depth)**, folder flag, whether it has content (files and long notes) or not
(folders, short notes, links), version, seq, name tag (only: two names in one folder are equal, or a name
came back to an earlier value in that folder), padded meta size, content and thumbnail IDs, **content size
padded to 64 KiB** (to a power of two below that), chunk count, server times of creation, every change,
trashing and purging, **which device** created and changed it, number and times of kept versions; per stash
item the same kind of data plus the Stash lifetime setting; upload activity (sizes and timing); usage totals;
the keyring and prefs envelopes (ciphertext). **Does not see**: file contents, names, extensions or types
(beyond folder / has-content), tags, note text, link URLs and titles, thumbnails, which items are images or
videos, original file dates, where an item was dragged from. Threat model: R21, R22 in
`docs/THREAT_MODEL.md`.

## 15. Testing

- **Go (A)**: store unit tests (CAS, name uniqueness incl. restore and move, cycles/depth, trash subtree
  purge, versions keep/expire/restore, quota and reserve with a fake disk-free, upload idempotency, chunk hash
  and length errors, manifest mismatch, ENOSPC via a tiny tmpfs or an injected writer, commit with failing
  attach, crash points of §10.2 by injected failures + reconcile, relocation across two directories (EXDEV
  path), stash expiry and TTL changes with a fake clock, account deletion cleanup, scrub flags a flipped
  byte); integration tests on a real server (loopback) with the reference client `vaultclient`: two devices,
  upload/download byte-exact for the vector sizes, concurrent rename/edit (keep both), move-to-vault without
  re-upload, events with `topics=vault`, `410` full read after compaction, a plaintext-marker scan of
  `vault.db` and content files (as `TestPairingAndEncryptedRecords`); vectors + `verify_libsodium.py`;
  `cmd/veyra-sync-client vault-smoke` against a throwaway server.
- **C++ (B)**: `vault_crypto_test.cc` (all vectors), `vault_chunk_layout_test.cc` (geometry, Range mapping,
  edge sizes), `vault_name_rules_test.cc`, `vault_transfers_test.cc` (fake transport + fake files: kill and
  resume at every step, chunk failures, 409/422/507, source changed, verification failures never produce a
  final file), `vault_engine_test.cc` against an in-memory fake server implementing §6 semantics
  (`tests/unit/vault_fake_server.h`): conflict rules of §7.3, offline outbox, rotation hook, rollback
  warning, integrity errors; `vault_store_test.cc` (FTS search, ranking, 100k nodes < 30 ms per query).
  Test hooks behind `VEYRA_TEST_HOOKS` only (`--veyra-vault-test`: commands to upload a given path and
  download to a given path without dialogs; must pass `tests/security/check_test_code.ps1`).
- **UI (C)**: `ui/tests/vault.test.mjs` (reply validators, search query parser, filters, sort, grid keyboard
  model, "Deletes in" formatting, keep-both display), `stash.test.mjs`, mock bridge (`devMock.ts`), budgets
  through `npm run build`.
- **End-to-end**: `tests/vault/vault_e2e.ps1 -ExePath <exe> -Server <throwaway>` with two Veyra processes
  (two temp user-data dirs = two devices of one `veyratest-*` account, deleted at the end): uploads of 0 B,
  1 B, 4 MiB exactly, 9 MiB and 300 MB random files + a folder tree, downloads on device B compared by SHA-256;
  kill device A mid-upload (only processes the script started) → restart → resume, and B never sees a partial
  item; offline rename on both → reconnect → last rename wins, no duplicates; concurrent note edit → both
  kept; trash/restore/purge; stash text + image + file, lifetime set to the test minimum on a throwaway server
  started with `VEYRA_STASH_MIN_TTL=5` → items disappear on both devices and from `/stash/content`; move to
  Vault keeps the content ID (no upload). Runs only when the owner says the machine is free (opens windows).
  Throwaway server on the mini PC with its own temp data folders, never the live `/mnt/data/veyra/*`.

## 16. Phasing

**v1 (next round, three helpers)**: everything in §§3–15 except the items below: Vault files, folders,
notes, links, E2E, chunked resumable upload/download, open in tab with Range, rename/move/copy/trash/restore/
purge, tags, properties, versions (list, download, restore), pinned collections (folders and tags), recent,
client-side search and filters, change feed + SSE, Stash with lifetime, popover, footer change, settings
section, `veyra://vault` page with all states, admin commands, scrub, backups of `vault.db`.

**v1.5**: share links (§16.1), "Save to Vault / Stash" in the page, link and image context menus (needs the
page-menu API to allow more than one feature submenu), downloads listed in `veyra://downloads`, video
thumbnails in the stash popover, item-level restore from inside a trashed folder.

**v2**: mobile clients (Android/iOS share sheet → Stash, Vault browser), folder download as zip, edit in
place (open with an app, watch, upload a new version), offline-pinned folders (local mirror), smart
collections (saved searches), text search inside PDFs/documents (client-side extraction), photo timeline,
re-encrypting old content after a rotation, server-side `Range` for the share viewer, public HTTPS after the
VPS move.

### 16.1 Sharing (v1.5 sketch, not a contract yet)

A share = server record `{share_id, account, expires_at, revoked, mode: view|download, password_salt?,
sealed_manifest}`. The link is `https://<server>/s/<share_id>#k=<b64u share key>`: the **key is in the URL
fragment**, which browsers never send to the server. `sealed_manifest` (XChaCha20-Poly1305 under the share
key) lists the shared node(s) with names, sizes, mimes and FKs; the server serves the ciphertext chunks to
anyone holding `share_id` (rate limited) and a small static viewer page (JS XChaCha20 + BLAKE2b, ~20 KB,
served by veyra-sync) that decrypts in the recipient's browser. Optional password: Argon2id is too heavy for
a phone browser in JS, so the password wraps the share key with a strong PBKDF; decide then. Revoke = delete
the record (and any cached chunks). **Reachability**: the server is tailnet-only; friends need the VPS move
(ROADMAP) or Tailscale sharing/ACLs. Folder shares seal a subtree manifest at share time (later additions are
not included unless re-shared).

## 17. Open points and owner decisions

| # | Decision for the owner | Recommendation |
|---|---|---|
| D-1 | Storage meter: show usable space ("24 GB of 586 GB") or the whole disk ("of 837 GB")? And the disk reserve for other projects | Usable space; reserve 50 GB |
| D-2 | **Off-disk backup of Vault files** (devices do not hold full copies): a USB disk on the mini PC with nightly `restic` (one-time cost of a disk), or another machine | Buy/attach a disk before trusting the Vault with only-copies |
| D-3 | Sharing with friends needs the server reachable outside the tailnet (VPS ~$4–6/month + storage for shared files, or Tailscale sharing) | Decide at v1.5 |
| D-4 | Stash lifetime change applies to existing items (can delete them at once after a confirmation) | Yes, as specified |
| D-5 | Trash 30 days and file versions 30 days / 20 per file cost disk space | Keep |
| D-6 | Local cache default 512 MB (C: is nearly full) | 512 MB; the cache could later move to another drive |
| D-7 | Name tags reveal "these two names in one folder are equal" to the server in exchange for guaranteed unique names | Accept |
| D-8 | PDF in a tab depends on Chromium's viewer accepting a custom scheme (checked by B); else PDFs are download-only in v1 | Accept |

Open technical points (decided during implementation, reported back here): whether Chrome-style tabs deliver
`OnDragEnter` to the vault page (§11.6); exact Chromium behaviour of `<video>` Range requests on the custom
scheme (§11.5); NFC differences between the platform APIs and Go's `x/text` for newly assigned characters
(vectors cover common cases).

## 17a. Implementation notes from the server (veyra-sync 0.3.0, 2026-11-27)

- Aborting an unknown upload ID answers 200 `ABORTED` (abort is idempotent).
- A node write referencing an already-stored content checks only the account quota (not disk free − reserve).
- `to-vault` with an empty `thumb_id`: the item's thumbnail is deleted.
- `name_taken` on a create carries no `current`; on an update `current` is the node.
- A damaged content moves its nodes to the feed head (new seq, same version) so devices see `damaged=true`.
- Unknown `topics` → 400. Size limits act at 64 KiB granularity (the server only sees `cipher_size`).
- `GET /v1/vault/contents/{id}` also returns UPLOADING contents; chunks are served only for committed/dead/damaged ones.
- Missing or unwritable vault folders → 503 `vault_unavailable` (logged), never a failed start (`VEYRA_VAULT` defaults to `on`).
- Stash expiry timer: every min(60 s, min TTL / 2). Daily `vault.db` backup 03:40 UTC into `/vault/backups`.

## 18. Work split

Three helpers in parallel, each in its own worktree. **Nobody edits another helper's files**; shared contracts
(this spec, the protos, `docs/bridge/vault.md`, `ui/src/lib/vault-types.ts`, the `core/*.h` contract headers)
change only by a note to the orchestrator, who updates them for everyone.

### (A) Go server — `server/veyra-sync/`

Owns: `internal/vaultstore/` (new: `vault.db` schema + migrations, nodes, contents, uploads, versions, stash,
blob store with fsync/rename, relocation, quota, jobs, scrub, reconcile, backups), `internal/server/vault*.go`
and `internal/server/stash*.go` (new handlers), the small edits to `internal/server/server.go` (routes, chunk
route timeouts, `ServerInfo.features`), `internal/server/events.go` (`topics=vault`), `internal/store` only for
the account-deletion hook call, `cmd/veyra-sync/` (config env, admin `vault …` commands), `vaultcrypto/`
(reference crypto + `testdata/vectors.json` + `verify_libsodium.py`), `vaultclient/` (reference client),
`cmd/veyra-sync-client` (`vault-smoke`), `integration/vault_*_test.go`, `syncpb/vaultpb/` (generated),
`buf.gen.yaml` (if needed for the new package), `docker-compose.yml` (volumes + env, **after** the
reorganization branch is merged), `README.md` (Vault section), `Dockerfile` (unchanged unless needed); the
field `features = 6` in `proto/veyra/sync/v1/api.proto` (ServerInfo) — the only edit to a sync proto. Version
**0.3.0**. Deploys only with the owner's go-ahead (backup first, as in the README), plus the folder ownership
step of §10.1.

### (B) C++ client core, bridge, scheme handler — `app/`

Owns: everything under `app/features/vault/` (core + feature + service + scheme + drop tracker + sync link +
file IO + clipboard header), `app/platform/win/clipboard_win.cc`, `app/platform/mac/clipboard_mac.mm`, the
small edits in `app/features/sync/core/engine.h/.cc` + `engine_rotation.cc` (public accessors for
AccountLink, the rotation hook) and `app/features/sync/sync_service.*` (exposing the engine to the Vault
service), `app/features/sync/core/env.h` + `cef_env.cc` (additive only: a request `content_type` for raw chunk
bodies, response headers in `HttpResponse` for `Veyra-Chunk-Sha256`, a longer timeout for chunk requests; the
sync engine's behaviour must not change), `app/core/internal_pages.h/.cc` (hosts `vault`, `vault-file`), `app/core/ui_scheme.cc` (per-host CSP
headers for `vault` and the sidebar's `img-src`), the sidebar's drag handling hook in `app/core/` where
`OnDragEnter` lives today, `CMakeLists.txt`/`app/CMakeLists.txt` entries, `tests/unit/vault_*` and
`tests/vault/vault_e2e.ps1`, `docs/bridge/vault.md` updates **only** for facts found during implementation
(e.g. the Chrome-style drop answer) — told to the orchestrator. Builds with `tools/win/wt_build.ps1` to
`E:\veyra_wt\<name>` (never C:), Mac via its own clone. Uses the Go vectors (from A's branch, or the
orchestrator copies them in) for `vault_crypto_test.cc`.

### (C) UI — `ui/`

Owns: `ui/vault.html`, `ui/src/pages/vault/**`, `ui/src/components/stash/**` (StashButton, StashPopover,
model, mock), `ui/src/components/Footer.svelte` (layout change), `ui/src/lib/icons.ts` (new icons: `stash`,
`vault`, `folder`, `note`, `link`, `file`, `image`, `video`, `trash`, `tag`, `pin`, `download`, `upload`,
`copy`, `move` — the sidebar build only includes what it imports), `ui/src/pages/settings/VaultSection.svelte`
+ its `sections.ts` entry + `vaultApi.ts`, `ui/vite.config.ts` (per-page CSP: vault page and sidebar
`img-src`/`media-src` additions; must match B's headers), `ui/src/lib/vault-types.ts` (may only add
UI-internal types; wire types change through the orchestrator), `ui/tests/vault.test.mjs`,
`ui/tests/stash.test.mjs`. Builds against `devMock.ts` and the bridge doc; no C++.

### Interfaces between them

| Between | Contract |
|---|---|
| A ↔ B | HTTP API §6, errors §13, events §8.2, crypto §4 with `vaultcrypto/testdata/vectors.json`, protos `proto/veyra/vault/v1/*.proto` |
| B ↔ C | `docs/bridge/vault.md` (commands, replies, events, errors, permissions) + `ui/src/lib/vault-types.ts`; `veyra://vault-file` URLs come from B in item views, C never builds them; thumbnails from C to B as WebP base64 |
| B ↔ Sync | `AccountLink` (`app/features/vault/core/account_link.h`), rotation hook (§11.2) |

### Integration order

1. Orchestrator merges the mini-PC reorganization branch first (compose paths, README).
2. **A** lands first (or in parallel, merged first): `go test ./...`, vectors, `vault-smoke` on a throwaway
   container on the mini PC (temp data folders). Vectors are copied to B.
3. **B** merges next: unit tests green against the vectors and its fake server; then against A's throwaway
   server (`vault_e2e.ps1` once the UI exists, or the test-hook commands before that).
4. **C** merges last (or with B): builds within budgets with the mock; then on a dev build with B's bridge.
5. Orchestrator: build merged `main`, run unit tests, `vault_e2e.ps1` against a throwaway server, check
   budgets, then (owner go-ahead) deploy server 0.3.0 (backup first, folder ownership), version bump, release
   notes; the owner ships.
