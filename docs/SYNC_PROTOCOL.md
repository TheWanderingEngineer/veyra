# Veyra Sync Protocol, version 1

Status: **v1, server implemented** (2026-11-26, `server/veyra-sync/`; client-started key rotation, zstd uploads, `history_deletes` rule IDs: 2026-11-26 sync gaps; accounts with username and password,
profiles in one account: round 11, server 0.2.0; full-read continuation `purged`: 0.2.1); the Veyra client (C++, `app/features/sync/`) is being written. This document is the contract between the two: a client built from
it must interoperate with the server and with the Go reference client (`server/veyra-sync/synccrypto`,
`server/veyra-sync/syncclient`), whose test vectors (`server/veyra-sync/synccrypto/testdata/vectors.json`) are
the arbiter when this text and code disagree. Decisions behind it: ADR-0003. Requirements: Sections 18 and 19
(SYNC-*, SRV-*).

Contents: 1 Overview · 2 Accounts, devices, keys · 3 Cryptography · 4 Records and collections · 5 Versioning
and conflicts · 6 Tombstones, retention, compaction · 7 Enrollment, pairing, recovery · 8 Authentication ·
9 Wire format and API · 10 Notifications · 11 Limits and errors · 12 Client algorithm · 13 Per-collection
payloads and merge rules · 14 Server metadata (what the server sees) · 15 Backups · 16 Open points.

## 1. Overview

```
 Device A (enrolled)                    Veyra Sync Server (mini PC, tailnet only)          Device B (new)
 ARK in OS keystore                     ciphertext + routing metadata, no keys             ARK in OS keystore
   │ encrypt(record) ── HTTPS /v1 ──▶  records(collection, keyed-hash id, version, seq) ◀── /v1 ── decrypt
   │ ◀────────── SSE /v1/events: "change bookmarks seq=812" ─────────────────────────────────▶ fetch changes
```

- The server is a **versioned blob store with compare-and-swap**: per account and collection it keeps the
  latest ciphertext of every record, a per-record version and a per-collection sequence number. It never sees
  plaintext and never merges; clients merge after decrypting (SRV-012).
- Every record is encrypted on the client with XChaCha20-Poly1305 under a per-collection key derived from the
  account's random 256-bit **Account Root Key (ARK)** (SYNC-020, SYNC-021). Record IDs are keyed hashes
  (SYNC-024). The ciphertext is bound to (collection, record ID, version, key epoch) (SYNC-023).
- Devices authenticate with an **Ed25519 device key** (challenge → 1-hour bearer token). The server stores no
  passwords (SYNC-026).
- An account is created by **registering** a username and a password (7.0); further devices **sign in** with
  username and password (7.5), by **pairing** with an existing device (short code + 6-digit comparison
  string, X25519) or with the **recovery key** (SYNC-025). The password never leaves the device: it derives
  (Argon2id) a key that wraps the ARK and an Ed25519 key whose public half is all the server keeps. The older
  one-time **setup token** from the admin CLI (7.1) still creates accounts without a username.
- One account holds **several browser profiles**: per-profile data lives in collections named
  `<type>_<sync id>` (4), the account-wide `profiles` collection lists them (13).
- Changes reach other devices through a **Server-Sent Events** stream (`/v1/events`); clients poll
  (`/v1/collections`) when the stream is down (SYNC-003).

Notation: `||` concatenation; `u8/u32/u64` big-endian unsigned integers; `lp(x)` = `u32(len(x)) || x`;
strings are UTF-8 without terminator; `b64u` = base64url without padding (RFC 4648 §5); `b64` = standard
base64 with padding (protojson's encoding of `bytes`).

## 2. Accounts, devices, keys

| Thing | Format | Where |
|---|---|---|
| Server ID | 16 random bytes, b64u (22 chars) | `GET /v1/info`; the client stores it at enrollment and binds signatures to it |
| Account | one per Veyra install/user, holding several synced profiles (SYNC-001, round 11). Account ID: 16 random bytes, b64u, server-assigned | server; recovery kit |
| Username | `[a-z0-9][a-z0-9._-]{2,31}` (3–32 characters) after the client lowercases ASCII letters; unique per server; empty for setup-token accounts | server (visible metadata, 14); recovery kit |
| Account password | UTF-8, Unicode NFC, at least 10 characters; the client rejects weak ones (length, character classes, a list of common passwords, not equal to the username) | never stored or sent anywhere; derives the login keys (3.1) |
| Profile sync ID | 8 characters `[a-z2-7]`, random, assigned by the client's profiles adapter | collection names, `profiles` records |
| Device ID | 16 random bytes, b64u, server-assigned | server; client |
| Device signing key | Ed25519 key pair (`crypto_sign_keypair`) | private key in the OS keystore; public key on the server |
| Device box key | X25519 key pair (`crypto_box_keypair`) | private key in the OS keystore; public key on the server (used to deliver a new ARK after key rotation) |
| ARK | 32 random bytes (`randombytes_buf`) | OS keystore of every enrolled device; on the server only wrapped by the recovery key (and, after a rotation, sealed to each device's box key) |
| Key epoch | u32, starts at 1, +1 per key rotation | part of every ciphertext |
| Recovery key | 20 random bytes shown as 32 Crockford base32 characters in 8 groups of 4 (`7H2K-…`) | printed/saved recovery kit only; never sent anywhere |
| Vault key (passwords, P2) | 32 random bytes, separate from the ARK (PWD-004) | OS keystore; on the server wrapped by an ARK-derived key |

The **recovery kit** (SYNC-029) is a text/PDF with: server URL, server ID, account ID, username (if any),
recovery key, creation date, and the sentence "If you lose every device and this key, your synced data cannot be recovered by anyone."

## 3. Cryptography

All primitives are libsodium functions (SYNC-030, no custom primitives); the Go reference uses the
equivalent `golang.org/x/crypto` / standard-library functions, shown in brackets.

| Use | libsodium | Go |
|---|---|---|
| Record and key encryption | `crypto_aead_xchacha20poly1305_ietf_encrypt` (24-byte nonce, 16-byte tag) | `chacha20poly1305.NewX` |
| Key derivation | `crypto_kdf_hkdf_sha256_extract` + `_expand` (libsodium ≥ 1.0.19) | `crypto/hkdf.Key(sha256.New, …)` |
| Keyed hash (record IDs) | `crypto_generichash` (BLAKE2b, key 32 bytes, output 16 bytes) | `blake2b.New(16, key)` |
| Plain hash (pairing commit/SAS, MACs) | `crypto_generichash` (BLAKE2b, output 32 bytes, keyed or not) | `blake2b.New256(key)` / `blake2b.Sum256` |
| Passphrase/recovery KDF | `crypto_pwhash` with `crypto_pwhash_ALG_ARGON2ID13` | `argon2.IDKey(pw, salt, ops, mem/1024, 1, 32)` |
| Device auth signatures | `crypto_sign_detached` (Ed25519) | `crypto/ed25519` |
| Pairing key transfer | `crypto_box_easy` / `crypto_box_open_easy` (X25519-XSalsa20-Poly1305) | `nacl/box.Seal/Open` |
| ARK delivery after rotation | `crypto_box_seal` / `crypto_box_seal_open` | `nacl/box.SealAnonymous/OpenAnonymous` |
| Randomness | `randombytes_buf` | `crypto/rand` |

### 3.1 Key derivation

`KDF(ikm, info) = HKDF-SHA256(salt = empty, ikm, info, length 32)` (RFC 5869; an empty salt equals 32 zero
bytes). Info strings are ASCII; `{c}` is the collection name, `{e}` the key epoch in decimal.

| Key | Derivation |
|---|---|
| Collection encryption key | `KDF(ARK, "veyra-sync/v1/collection/{c}/epoch/{e}/enc")` |
| Collection record-ID key | `KDF(ARK, "veyra-sync/v1/collection/{c}/epoch/{e}/id")` |
| Key check value | `BLAKE2b-256(key = KDF(ARK, "veyra-sync/v1/key-check"), msg = "veyra-sync/v1/key-check")`, first 16 bytes |
| Device certificate key | `KDF(ARK, "veyra-sync/v1/device-cert")` |
| Vault wrap key | `KDF(ARK, "veyra-sync/v1/vault-wrap")` |
| Password collections | the collection keys above with **the vault key in place of the ARK** (collections `passwords_<sync id>`) |
| Recovery master | `M = Argon2id(recovery key normalized, salt 16 bytes, opslimit, memlimit)`, 32 bytes |
| Recovery wrap key | `KDF(M, "veyra-sync/v1/recovery/wrap")` |
| Recovery auth key | Ed25519 key pair from seed `KDF(M, "veyra-sync/v1/recovery/auth")` (`crypto_sign_seed_keypair`) |
| Login master | `L = Argon2id(password, login salt 16 bytes, opslimit, memlimit)`, 32 bytes; the password input is its Unicode NFC form as UTF-8 bytes |
| Login wrap key | `KDF(L, "veyra-sync/v1/login/wrap")` |
| Login auth key | Ed25519 key pair from seed `KDF(L, "veyra-sync/v1/login/auth")` (`crypto_sign_seed_keypair`) |

Argon2id parameters are stored in the key bundle so they can be raised later; v1 writes
`opslimit = 3`, `memlimit = 268435456` (libsodium `MODERATE`, 256 MiB), parallelism 1 (libsodium's fixed
value), for the recovery key and for the password alike. The server accepts `kdf = 1`, `1 ≤ opslimit ≤ 64`
and `8192 ≤ memlimit ≤ 4 GiB` in a key bundle; clients should refuse to derive with parameters outside their own
sane range (the Veyra client: below opslimit 2 / memlimit 64 MiB or above opslimit 16 / memlimit 1 GiB) so a
malicious server cannot make them derive a weak key or exhaust memory. Recovery key normalization: uppercase; remove spaces and `-`; map `O`→`0`, `I`/`L`→`1`; the
result must be 32 characters of `0123456789ABCDEFGHJKMNPQRSTVWXYZ`; the Argon2id password is those 32 ASCII
bytes. (The 20 random bytes are encoded as Crockford base32, most significant bits first, no padding.)

### 3.2 Record envelope

A record payload (what the server stores) is:

```
u8  format = 1
u32 key_epoch
24  nonce (random)
..  XChaCha20-Poly1305 ciphertext of padded(inner), including the 16-byte tag
AAD = "veyra-sync/v1/record" || u8(format) || u32(key_epoch) || lp(collection) || lp(record_id) || u64(version)
inner  = u8(compression) || body          compression 0 = none, 1 = zstd frame (SYNC-013)
body   = serialized PlainRecord protobuf (proto/veyra/sync/v1/records.proto)
padded = ISO/IEC 7816-4 padding of inner (0x80 then 0x00 bytes) to the bucket size B, where
         B = max(64, smallest power of two ≥ len(inner) + 1)   if len(inner) + 1 ≤ 65536
         B = len(inner) + 1 rounded up to a multiple of 65536   otherwise
         (libsodium: sodium_pad(…, blocksize = B, …); unpad with sodium_unpad and any block size ≤ B)
```

`record_id` in the AAD is the b64u string as sent on the wire, `version` is the version the record will have
after this write (expected version + 1, Section 5). The client checks after decryption that the header epoch
is a known epoch and that `PlainRecord.deleted` equals the server's `deleted` flag; a mismatch is an integrity
error (server tampering or a bug), reported in `veyra://sync-internals`, and the record is ignored.

Compression: clients compress with zstd only when `len(body) ≥ 512` and the result is smaller; every client
must be able to decompress (zstd is a stable format; compressed bytes need not be identical across
implementations, so test vectors use compression 0). The Veyra client compresses at zstd level 3 (pinned zstd
1.5.7, `cmake/FetchZstd.cmake`) and decompresses at most 32 MiB with a window of at most 32 MiB.

### 3.3 Record IDs

`record_id = b64u(BLAKE2b-128(key = collection record-ID key, msg = natural ID))` (22 characters). The natural
ID per collection is defined in Section 13 (bookmark GUID, normalized URL, setting key, …). The server only
sees uniformly random-looking IDs. IDs change with the key epoch (a rotation re-uploads everything, 3.6).

### 3.4 Key bundle (server-stored, per account)

`KeyBundle` (proto `api.proto`) is readable by enrolled devices and written with compare-and-swap:

- `epoch`: current key epoch.
- `recovery`: `kdf = 1` (Argon2id13), `opslimit`, `memlimit`, `salt` (16 random bytes), `wrapped_ark` =
  `nonce(24) || XChaCha20-Poly1305(key = recovery wrap key, ARK, AAD = "veyra-sync/v1/recovery-wrap" ||
  u32(epoch))`, `auth_pub` = the recovery auth public key (32 bytes). The server serves only `kdf`, the
  limits and the salt without authentication (7.3), never `wrapped_ark`.
- `key_check`: key check value; a device holding an ARK compares it before using the ARK ("Key mismatch",
  SYNC-009).
- `vault_wrap`: `nonce(24) || XChaCha20-Poly1305(key = vault wrap key, vault key, AAD =
  "veyra-sync/v1/vault-wrap" || u32(epoch))` (72 bytes). **Required** for accounts created by registration
  (the vault key is generated at registration); optional for setup-token accounts.
- `login` (same message as `recovery`, accounts with a username): `kdf = 1`, `opslimit`, `memlimit`,
  `salt` (16 random bytes, its own, not the recovery salt), `wrapped_ark = nonce(24) ||
  XChaCha20-Poly1305(key = login wrap key, ARK, AAD = "veyra-sync/v1/login-wrap" || u32(epoch))`, `auth_pub`
  = the login auth public key. The server serves `kdf`, the limits and the salt without authentication
  (`GET /v1/login/params`, 7.5) and checks every change of the slot (7.6). A key rotation (3.6) re-wraps the
  new ARK under the same login wrap key (the rotating device asks for the password), so `auth_pub` and the
  salt stay and no signature is needed.

### 3.5 Device certificates

Whoever holds the ARK vouches for a device's keys: `cert = BLAKE2b-256(key = device certificate key, msg =
"veyra-sync/v1/device-cert" || lp(sign_pub) || lp(box_pub))`. The pairing initiator writes the new device's
certificate on approval, the first device and a recovery-enrolled device write their own
(`PUT /v1/devices/self/cert`). Clients verify every device's certificate in the device list and show a device
without a valid one as **"Unverified device — not added by one of your devices"** (it can only have been
added by someone controlling the server); key rotation never seals the ARK to such a device. After a rotation
(3.6) every device writes its own certificate under the new ARK when it adopts it (there is no call to write
another device's certificate); until then the Veyra client also accepts a non-revoked device's certificate
under the previous ARK, which it keeps in the keystore for that purpose.

### 3.6 Key rotation (SYNC-027, optional after a revocation)

As implemented by the Veyra client (`app/features/sync/core/engine_rotation.cc`, 2026-11-26). Settings → Sync
offers it when removing a device ("Also lock the removed device out of future data") and as "Rotate encryption
keys".

1. The rotating device revokes the device(s) (7.4), fetches `GET /v1/keys` (its epoch and key check must be
   the ones it holds), and asks for the account password (accounts with a username): it derives the login keys
   from the bundle's `login` salt and limits and checks they reproduce `login.auth_pub` (else "wrong
   password", nothing is sent). It generates a new ARK, a **new vault key**, a **new recovery key** and
   recovery salt; epoch + 1.
2. It writes `PUT /v1/keys` (`expected_version` = the fetched version) with: `epoch` + 1; a new `recovery`
   slot (new salt, new auth key, the new ARK wrapped with AAD epoch + 1); the new `key_check`; `vault_wrap` =
   the new vault key under the new ARK's vault wrap key; and the **same `login` slot** (kdf, limits, salt and
   `auth_pub` unchanged) whose `wrapped_ark` is the new ARK under the unchanged login wrap key with AAD epoch +
   1. The server accepts this without `login_change_sig` (7.6: only `wrapped_ark` differs); a changed salt
   or auth key would need one, so a rotation never changes them. `sealed[]` holds `crypto_box_seal(new ARK,
   box_pub)` for every non-revoked device with a valid certificate (3.5), **this device included** (so a
   rotating device that lost its local state can still pick the key up like any other device). The server
   drops sealed keys for revoked devices. On 409 the client fetches the bundle once more and retries if the
   epoch, key check and login key are unchanged.
3. It adopts the new keys (the previous ARK is kept only to verify certificates, 3.5), writes its own
   certificate, resets **every collection of the account** listed by `GET /v1/collections` (`DELETE
   /v1/collections/{c}`, also those of profiles not on this device; 404 is fine) and does a full resync with
   merge of its own collections (12.4), which uploads everything under the new epoch. The new recovery kit is
   shown like at registration and kept until the user confirms it is saved; the old recovery key no longer
   works.
4. Other devices get a `keys` event (or notice a record with a newer epoch, or check the keys at "Sync now"),
   fetch `GET /v1/keys` (`sealed_for_me`), open it with their box key, check `key_check`, unwrap the new
   vault key from `vault_wrap` with the new ARK, store both, write their own certificate under the new ARK
   and do a full resync with merge (their pending outbox is dropped: the adapters hand their current state
   over again). Records still under an older epoch (written by a device before it learned the new key) are
   skipped without an integrity error; their writer uploads the same data again under the new epoch.

**Passwords**: `passwords_<sync id>` collections use the vault key (3.1); since the vault key is replaced
too, the removed device cannot derive the new password collection keys either.

**State machine and crash safety** (sync.db kv `rotation` = `<state>:<new epoch>`; the new ARK, vault key
and recovery key of `prepared` in the keystore item `sync.rotation`, written before the PUT):

| State | Next | After a crash or network failure |
|---|---|---|
| (none) | password checked, keys made → `prepared` | — |
| `prepared` | PUT applied → keys adopted → `keys_put` | Next key check: the bundle has the new epoch and its key check matches the stored ARK → the PUT went through, continue at `keys_put` (no password). Otherwise the keys never reached the server: dropped, and the rotation is reported as not finished ("Finish" asks for the password and starts again) |
| `keys_put` → `reset` | every collection deleted → (none) | The resets run again at the next key check (DELETE is idempotent; a collection another device refilled meanwhile is emptied again and refilled by the full resyncs that follow; no password) |

The sync loop waits while collections are being reset.

### 3.7 Signed messages (summary)

Every signature is Ed25519 (`crypto_sign_detached`) over the exact bytes below; labels are ASCII without a
terminator, `server_id`, `device_id`, `account_id` and `username` are the UTF-8 strings as on the wire,
`challenge` and keys are raw bytes. The test vectors contain each message and signature. (In the raw table text, `\|\|`
is the concatenation `||`, escaped for Markdown tables.)

| Purpose | Signer | Message |
|---|---|---|
| Access token (8) | device signing key | `"veyra-sync/v1/auth" \|\| lp(server_id) \|\| lp(device_id) \|\| lp(challenge)` |
| Recovery enrollment by account ID (7.3) | recovery auth key | `"veyra-sync/v1/recovery-enroll" \|\| lp(server_id) \|\| lp(account_id) \|\| lp(challenge) \|\| lp(sign_pub) \|\| lp(box_pub)` |
| Recovery enrollment by username (7.3) | recovery auth key | `"veyra-sync/v1/recovery-enroll-username" \|\| lp(server_id) \|\| lp(username) \|\| lp(challenge) \|\| lp(sign_pub) \|\| lp(box_pub)` |
| Sign in (7.5) | login auth key | `"veyra-sync/v1/login-enroll" \|\| lp(server_id) \|\| lp(username) \|\| lp(challenge) \|\| lp(sign_pub) \|\| lp(box_pub)` |
| Change password (7.6) | current login auth key | `"veyra-sync/v1/login-change" \|\| lp(server_id) \|\| lp(account_id) \|\| lp(new login auth_pub)` |
| Reset password (7.6) | recovery auth key | `"veyra-sync/v1/login-reset" \|\| lp(server_id) \|\| lp(account_id) \|\| lp(new login auth_pub)` |
| Delete account (7.7) | login auth key (or recovery auth key) | `"veyra-sync/v1/account-delete" \|\| lp(server_id) \|\| lp(account_id)` |

`sign_pub` and `box_pub` are the new device's keys from `DeviceInfo`, so a captured signature cannot
enroll a different device.

## 4. Records and collections

A **collection** is named `[a-z][a-z0-9_]{0,31}`. Account-wide data types use the type name (`profiles`,
`send_tab`); per-profile types use `<type>_<sync id>` with the profile's 8-character sync ID, e.g.
`bookmarks_k7q29xmd`, `history_deletes_k7q29xmd`, `passwords_k7q29xmd` (Section 13). Each wire
collection has its own keys (3.1), derived from the full wire name. The server treats names as opaque; an
account may have up to 256 collections. A **record** is the server's unit of storage and concurrency:

| Field | Meaning |
|---|---|
| `record_id` | keyed-hash ID, `[A-Za-z0-9_-]{1,64}` |
| `version` | u64, 1 for the first write, +1 for every write (including deletes); client-predictable, bound into the AAD |
| `seq` | u64, the collection's sequence number at the last write; strictly increasing per (account, collection) |
| `deleted` | tombstone flag (also inside the ciphertext) |
| `payload` | envelope (3.2), ≤ 256 KiB |
| `modified_at_ms` | server time of the last write |
| `expires_at_ms` | 0 or the time after which the server deletes the record (send-tab messages) |

The server keeps **only the latest version** of each record; older versions exist only in backups (15).
Every collection has a `seq` (head) and a `purged_seq` (highest `seq` of a record that compaction removed;
Section 6).

## 5. Versioning and conflicts

Two layers, deliberately separate:

1. **Server: per-record compare-and-swap.** Every write names the version the client based it on
   (`expected_version`, 0 = "the record must not exist"). The server applies it only if the stored version
   equals `expected_version`, stores `version = expected_version + 1` and `seq = ++collection.seq`, and
   otherwise returns **CONFLICT with the current record**. The server never picks a winner, so it can never
   lose a concurrent edit silently. Sequence numbers come from one server, so there is no clock involved.
2. **Client: deterministic merge of plaintext.** On CONFLICT the client decrypts the current record, merges
   it with its local state using the collection's rule (Section 13: per-field last-writer-wins by **Hybrid
   Logical Clock**, set union, owner-only, …), and writes the merge result with `expected_version =
   current.version`. The merge is commutative and idempotent, so every device converges to the same value
   no matter in which order the writes arrived (SYNC-041). Repeat until APPLIED (bounded: after 5 conflicts
   in a row for one record, back off and retry at the next sync).

Why not server-side last-writer-wins with client timestamps: a device with a wrong clock would win every
conflict, and whole-record LWW loses concurrent edits of different fields. Why not vector clocks per record:
CAS + per-field HLCs inside the encrypted payload give the same convergence with a fixed-size header, and the
server stays simple and blind.

**HLC** (SYNC-008): a u64 `hlc = physical_ms << 16 | counter` (48-bit Unix milliseconds, 16-bit counter).
Local event: `l' = max(l.physical, now_ms)`; counter = `l.counter + 1` if `l'` equals `l.physical`, else 0.
Receiving a value `r`: `l' = max(l.physical, r.physical, now_ms)`, counter = max of the counters of the
inputs equal to `l'` plus 1 (0 if only `now_ms` equals `l'`). Ignore (and log) remote values more than
24 h ahead of `now_ms` for the clock update, but still merge them. Order: compare `hlc`, then the writer's
device ID bytewise (ties are deterministic). HLC values live only inside the encrypted payload.

**Idempotency** (SYNC-007): every write carries a client-generated 16-byte `op_id`, stored in the outbox with
the encrypted payload before the first attempt. The server remembers applied op IDs for 30 days and answers a
repeat with the original result (`APPLIED`, `replayed = true`). After 30 days the CAS itself prevents
duplicates: a resent write finds `version ≠ expected_version` and gets CONFLICT with (usually) its own data,
which merges to a no-op.

**Rollback detection** (SYNC-028): the client keeps the highest `seq` seen per collection and the highest
`version` seen per record; a server that answers with a lower collection head (without a `purged_seq` /
reset explanation) or a lower record version triggers the "Server presented older data" warning.

## 6. Tombstones, retention, compaction

- Deleting is a write: `deleted = true`, `payload` = envelope of a `PlainRecord` with `deleted = true` (and
  whatever the collection needs, e.g. the HLC of the delete). The server keeps it like any record so that
  offline devices learn about the delete.
- **Tombstone retention: 120 days** after the delete (SYNC-048 needs ≥ 90 days of offline tolerance). Expired
  send-tab messages are removed after `expires_at_ms`. Applied op IDs are kept 30 days.
- **Compaction** (SRV-016) runs every 6 hours and on `veyra-sync admin compact`: it removes expired
  tombstones and expired records, raises `purged_seq` of the collection to the highest removed `seq`, and
  removes old op IDs.
- A client asking for `changes?since=S` with `0 < S < purged_seq` gets **410 `resync_required`**: it may have
  missed a delete, so it does a full resync with merge of that collection (12.4). This keeps a device that was
  away from overwriting newer data with stale writes (merge by HLC instead of blind uploads), but it cannot
  bring back deletes whose tombstones are gone: a device offline longer than 120 days re-uploads its live copies
  of items others deleted meanwhile, and they reappear everywhere (checked in the simulation,
  `SyncResync.DeviceOfflineLongerThanTombstoneRetention`; history delete rules, kept 180 days, still apply).
- **Full-read continuation** (server ≥ 0.2.1): the later pages of a full read (12.4) send
  `changes?since=<next_since>&purged=<P>`, where `P` is the `purged_seq` of the read's first page
  (`since=0`). The server then answers `0 < since < purged_seq` normally as long as `P` still equals the
  collection's `purged_seq` (nothing was compacted or reset since the read began); otherwise it answers 410
  and the client restarts the full read from `since=0`. Without `purged` (incremental reads) the rule above
  applies unchanged. (Without this, a full read of a collection bigger than one page could never finish
  after a compaction: page 2 would start below `purged_seq`.)
- On the last page of any read (`more = false`) `next_since` is the collection head `seq` (records and head
  come from one read transaction), so the cursor never stays below `purged_seq` when the newest records were
  compacted away.
- **Reset** (SYNC-046): `DELETE /v1/collections/{c}` removes all records of a collection; `seq` is kept (it
  never goes backwards) and `purged_seq = seq`, so every other device behind that point gets 410 and resyncs. A
  device whose cursor equals the head at the reset does not (`since = purged_seq` is not below it); it merges
  its items back only at its next full resync. A key rotation has no such gap (every device does a full resync).

## 7. Enrollment, pairing, recovery

### 7.0 Create an account (register)

1. The user enters server URL, username and password (twice). The client lowercases ASCII letters of the
   username, checks the format (2) and the password rules (2), and generates: device keys, ARK (epoch 1),
   vault key, recovery key + recovery salt, login salt. It derives the recovery keys and the login keys (3.1)
   and builds the key bundle with `recovery`, `login`, `key_check` and `vault_wrap` (3.4) and its own
   device certificate (3.5).
2. `POST /v1/accounts/register` `RegisterRequest {username, device, bundle, cert, setup_token?}` →
   `EnrollResponse {account_id, device_id, username}` (device `enrolled_via = "register"`). Errors: 409
   `username_taken`, 400 `invalid_username` / `bad_request` (bundle, device, cert), 403
   `registration_closed`, 401 `unauthorized` (mode `token` without a valid setup token), 429 `rate_limited`.
3. The server's registration mode is `VEYRA_SYNC_REGISTRATION` = `open` (default: the server is reachable
   only inside the owner's tailnet) | `token` (a setup token from `veyra-sync admin setup-token` is required
   in `setup_token` and consumed) | `closed`; `GET /v1/info` reports it (`registration`) so the client can
   hide "Create account".
4. The client shows the recovery kit (with the username); the user confirms it is saved. Then authenticate
   (8) and do the first sync (12.4).

Registering reveals whether a username is taken (409); this is inherent to choosing a unique name and is
limited by the per-address registration limit (11).

### 7.1 First device with a setup token (accounts without a username)

1. The owner runs `docker exec veyra-sync veyra-sync admin setup-token` on the mini PC (valid 24 h, single
   use; one token per account). Such an account has no username and no password slot; its devices join by
   pairing or with the recovery key. (Kept for compatibility and tests; Veyra creates accounts by
   registration, 7.0.)
2. The client generates its device keys, an ARK (epoch 1), a recovery key, Argon2id salt; computes the key
   bundle and its own device certificate; shows the recovery kit (SYNC-029; the user must confirm they saved
   it).
3. `POST /v1/enroll/first {setup_token, device, bundle, cert}` → `{account_id, device_id}`.
4. Authenticate (Section 8) and start syncing.

### 7.2 Pairing a new device (SYNC-025)

The existing device E shows a **code**; the user types it on the new device N; both then show a **6-digit
comparison string**; the user checks they are equal and confirms on E. The server relays messages but cannot
learn the ARK and cannot impersonate either side without the comparison strings differing (except with
probability 10⁻⁶ per attempt): the joiner commits to its key and nonce before it sees E's nonce, so neither
side's comparison value can be steered (the numeric-comparison scheme of Bluetooth LE Secure Connections /
Vaudenay's SAS protocols).

```
E (authenticated)                                server                                N (no account yet)
e = X25519 ephemeral key pair
POST /v1/pairing {initiator_pub = e.pub} ──────▶ code (8 chars), pairing_id, expires (10 min)
show code "K7Q2-9XMD"
                                                                          user types code; N has sign/box keys,
                                                                          n_nonce = 32 random bytes
                                                 ◀─── POST /v1/pairing/join {code, device, commit}
                                                      commit = BLAKE2b-256("veyra-sync/v1/pairing/commit" ||
                                                               lp(box_pub) || lp(sign_pub) || lp(n_nonce))
                                                 ───▶ {pairing_id, join_token, initiator_pub, server_id}
SSE "pairing" / GET /v1/pairing/{id} ◀────────── state JOINED, joiner device, commit
e_nonce = 32 random bytes
POST /v1/pairing/{id}/nonce {e_nonce} ─────────▶ state INITIATOR_NONCE
                                                 ◀─── POST /v1/pairing/{id}/poll (join_token)  → e_nonce
                                                 ◀─── POST /v1/pairing/{id}/reveal {n_nonce}  (join_token)
GET /v1/pairing/{id} → n_nonce; check commit                              both compute SAS and show it:
SAS = decimal(u64(BLAKE2b-256("veyra-sync/v1/pairing/sas" || lp(server_id) || lp(pairing_id) ||
      lp(initiator_pub) || lp(box_pub) || lp(sign_pub) || lp(e_nonce) || lp(n_nonce))[0..8]) mod 10^6), 6 digits
user compares "482 913" on both screens and presses Confirm on E (Cancel on either side → POST …/cancel)
payload = PairingPayload{ark, epoch, account_id, server_id, vault_key?}
sealed = nonce(24) || crypto_box_easy(payload, nonce, N.box_pub, e.priv)
POST /v1/pairing/{id}/approve {sealed_payload, cert(N)} ─▶ creates device N  → {device_id}
                                                 ◀─── POST /v1/pairing/{id}/poll → APPROVED, device_id, account_id,
                                                      sealed_payload
                                                                          open with (e.pub, N.box_priv); check
                                                                          key_check from GET /v1/keys after auth
```

Rules: E sends `e_nonce` only after it has the commit; N reveals `n_nonce` only after it has `e_nonce`; E
checks the commit before showing the SAS; a session is single-use and expires 10 minutes after creation; a
wrong SAS means **Cancel**, never retry the same session. The 8-character code (Crockford base32, 40 bits) is
only a rendezvous name; joins with unknown codes are rate-limited (11). A QR code (P2) carries the same code.

### 7.3 Recovery (SYNC-022, "I lost my devices" or a new device without another one nearby)

1. The user enters server URL, the **username** (accounts with a username) or the account ID (from the kit),
   and the recovery key.
2. `GET /v1/recovery/params?username=…` or `?account_id=…` → `RecoveryParams {kdf, opslimit, memlimit,
   salt}`; derive `M`, the wrap key and the recovery auth key pair. By username, an unknown username gets a
   deterministic fake salt (as in 7.5, with its own label); by account ID, an unknown account answers 404.
3. `POST /v1/enroll/recovery/challenge {username}` (or `{account_id}`) → challenge; `POST
   /v1/enroll/recovery {username, challenge, device, signature}` with `signature = Ed25519(recovery auth key,
   "veyra-sync/v1/recovery-enroll-username" || lp(server_id) || lp(username) || lp(challenge) || lp(sign_pub)
   || lp(box_pub))`; by account ID `{account_id, challenge, device, signature}` with
   `"veyra-sync/v1/recovery-enroll" || lp(server_id) || lp(account_id) || …` → `EnrollResponse {account_id,
   device_id, username}`. Exactly one of `username` and `account_id` is set. A wrong key and an unknown
   username both answer 401 `bad_signature`; failures by username count toward the per-username and
   per-address limits of 7.5.
4. Authenticate, `GET /v1/keys`, unwrap `recovery.wrapped_ark`, check `key_check`, unwrap the vault key,
   `PUT /v1/devices/self/cert`. "Forgot password" continues with a password reset (7.6).

An attacker on the tailnet without the recovery key cannot enroll (signature) and does not get `wrapped_ark`
(it needs an enrolled device's token). A compromised server has `wrapped_ark` and the salt and could try to
guess the recovery key offline: with 160 random bits that is infeasible (this is why v1 uses generated keys,
not user-chosen passphrases).

### 7.4 Revocation (SYNC-027)

`DELETE /v1/devices/{id}` (any enrolled device of the account, including itself = "Sign out of sync") or
`veyra-sync admin revoke <device_id>`: the device is marked revoked, its event streams close (at once, or
within one ping interval after an admin-CLI revocation), every later request with its tokens answers 401
`device_revoked`, and it gets no new token; its sealed keys are deleted. Data the device already has stays on it; to cut it off from future data
too, rotate the key (3.6).

### 7.5 Sign in with username and password

1. `GET /v1/login/params?username=…` → `LoginParams {kdf, opslimit, memlimit, salt}`. For a username that
   does not exist (or whose account has no password slot) the server answers a **deterministic fake salt**
   (the first 16 bytes of HMAC-SHA256(server secret, "veyra-sync/v1/fake-login-salt" || username), the
   secret being 32 random bytes kept in the database) with the current default limits, so the answer does
   not reveal which usernames exist.
2. Derive `L`, the login wrap key and the login auth key pair (3.1). Generate the device keys.
3. `POST /v1/enroll/login/challenge {username}` → `ChallengeResponse` (60 s, single use; issued for any
   well-formed username). `POST /v1/enroll/login {username, challenge, device, signature}` with
   `signature = Ed25519(login auth key, "veyra-sync/v1/login-enroll" || lp(server_id) || lp(username) ||
   lp(challenge) || lp(sign_pub) || lp(box_pub))` → `EnrollResponse {account_id, device_id, username}`
   (device `enrolled_via = "login"`).
4. A wrong password, an unknown username and a wrong, used or expired challenge all answer the same **401
   `login_failed`**, after the same work (the server verifies against a dummy key for unknown usernames).
   Failed attempts (sign in, and recovery by username) are limited per username (**10 per 15 minutes**) and
   per client address (**30 per 15 minutes**); beyond that the challenge and enroll calls answer 429
   `locked_out` with `Retry-After`. A successful sign-in clears the username's counter. (So someone on the
   tailnet can block password sign-in and recovery by username for 15 minutes; enrolled devices, pairing and
   recovery by account ID from the recovery kit keep working.)
5. Authenticate (8), `GET /v1/keys`, unwrap `login.wrapped_ark` with the login wrap key (AAD with the bundle's
   epoch), check `key_check`, unwrap `vault_wrap`, `PUT /v1/devices/self/cert`, then the first sync (12.4).

### 7.6 Change password, forgot password

- **Change password** (any enrolled device; the user enters the current password): the client derives the
  current login keys from `GET /v1/keys` (`login` salt and limits) and checks that they reproduce
  `login.auth_pub` (else "wrong password", nothing is sent). It makes a new login salt and slot (new
  `auth_pub`, the ARK wrapped under the new wrap key) and sends `PUT /v1/keys {expected_version, bundle with
  the new login, login_change_sig}`, `login_change_sig = Ed25519(current login auth key,
  "veyra-sync/v1/login-change" || lp(server_id) || lp(account_id) || lp(new login auth_pub))`.
- **Forgot password**: enroll with username + recovery key (7.3), then set a new password the same way, with
  `recovery_change_sig = Ed25519(recovery auth key, "veyra-sync/v1/login-reset" || lp(server_id) ||
  lp(account_id) || lp(new login auth_pub))` instead of `login_change_sig`.
- **Server rule**: a `PUT /v1/keys` whose `login` differs from the stored slot in `auth_pub`, `salt`, `kdf`,
  `opslimit` or `memlimit` is accepted only with a `login_change_sig` valid for the **stored** login auth key
  or a `recovery_change_sig` valid for the **stored** recovery auth key (checked in the same transaction as
  the version compare-and-swap), else 403 `forbidden`. A bundle without `login` for an account that has
  one, or with `login` for an account without a username, is 400 `bad_request`. A change of
  `login.wrapped_ark` alone (rotation, 3.6) needs no signature. Other devices get the `keys` event; they keep
  their ARK and need nothing else (the password only enrolls new devices). Changing the password does not
  sign out other devices; use 7.4 for that.

### 7.7 Delete account

`DELETE /v1/account` (bearer) with body `DeleteAccountRequest {signature}`, `signature = Ed25519(login auth
key, "veyra-sync/v1/account-delete" || lp(server_id) || lp(account_id))` (the client asks for the password),
or `{recovery_signature}` = the same message signed by the recovery auth key (accounts without a password
slot, or a forgotten password) → `DeleteAccountResponse {account_id}`. The server deletes the account, its
username, devices, tokens, key bundle, sealed keys, collections, records and op IDs in one transaction;
open event streams of the account get `revoked` and end; later requests with its tokens answer 401
`unauthorized`; the username becomes free. A bad signature is 401 `bad_signature` (lockout per account as
in 8). Daily backups (15) keep the deleted ciphertext until they rotate out (30 days).
`veyra-sync admin delete-account <username|account-id>` does the same on the server.

## 8. Authentication

1. `POST /v1/auth/challenge {device_id}` → `{challenge (32 bytes), expires_at_ms}` (60 s, single use).
2. `POST /v1/auth/token {device_id, challenge, signature}`, `signature = Ed25519(device signing key,
   "veyra-sync/v1/auth" || lp(server_id) || lp(device_id) || lp(challenge))` →
   `{access_token, expires_at_ms, account_id, username}`.
3. Every other call sends `Authorization: Bearer <access_token>`. Tokens are 32 random bytes (b64u), valid
   1 hour, stored hashed (SHA-256) on the server, and checked against the device's status on every request,
   so revocation is immediate. On 401 `token_expired` get a new one; on 401 `device_revoked` stop syncing and
   tell the user ("This device was removed from sync").

Failed signatures count toward a lockout per device ID and per client address (11).

## 9. Wire format and API

- **Transport:** HTTP/1.1 inside the tailnet (Tailscale/WireGuard), port **8788** on the mini PC's tailnet
  address; HTTPS with a Tailscale certificate as soon as the tailnet's HTTPS certificates are enabled (ADR-0003,
  owner decision D1). Clients go through Chromium's network stack (`CefURLRequest`, ARC-007).
- **Encoding:** Protocol Buffers, `proto/veyra/sync/v1/api.proto` (API) and `records.proto` (plaintext inside
  the envelope). Requests and responses are `Content-Type: application/x-protobuf`; the server also accepts
  and answers `application/json` (protojson: lowerCamelCase field names, `bytes` as standard base64, 64-bit
  integers as strings) for debugging with `curl`. The response uses the request's `Accept` header if it names
  one of the two, else the request body's type, else protobuf.
- **Version:** every path starts with `/v1`; clients send `Veyra-Sync-Protocol: 1`; `GET /v1/info` lists the
  supported protocol versions (SYNC-047). Unknown protobuf fields are ignored by the server; clients keep
  unknown fields of `PlainRecord` when they re-encrypt a record (forward compatibility).

| Method and path | Auth | Request → Response | Notes |
|---|---|---|---|
| `GET /healthz` | – | → `ok` (text) | 200 when the database answers |
| `GET /v1/info` | – | → `ServerInfo` | server ID, protocol versions, limits |
| `POST /v1/accounts/register` | – (setup token in mode `token`) | `RegisterRequest` → `EnrollResponse` | creates an account with username and password (7.0) |
| `GET /v1/login/params?username=` | – | → `LoginParams` | fake salt for unknown usernames (7.5) |
| `POST /v1/enroll/login/challenge` | – | `LoginChallengeRequest` → `ChallengeResponse` | |
| `POST /v1/enroll/login` | login signature | `EnrollLoginRequest` → `EnrollResponse` | 401 `login_failed` for every failure (7.5) |
| `POST /v1/enroll/first` | setup token | `EnrollFirstRequest` → `EnrollResponse` | creates an account without username (7.1) |
| `POST /v1/auth/challenge` | – | `ChallengeRequest` → `ChallengeResponse` | |
| `POST /v1/auth/token` | signature | `TokenRequest` → `TokenResponse` | |
| `GET /v1/recovery/params?account_id=` or `?username=` | – | → `RecoveryParams` | by username: fake salt for unknown usernames |
| `POST /v1/enroll/recovery/challenge` | – | `RecoveryChallengeRequest` → `ChallengeResponse` | `account_id` or `username` |
| `POST /v1/enroll/recovery` | recovery signature | `EnrollRecoveryRequest` → `EnrollResponse` | `account_id` or `username` (7.3) |
| `POST /v1/pairing` | bearer | `CreatePairingRequest` → `CreatePairingResponse` | |
| `GET /v1/pairing/{id}` | bearer (initiator) | → `Pairing` | |
| `POST /v1/pairing/{id}/nonce` | bearer (initiator) | `PairingNonce` → `Pairing` | |
| `POST /v1/pairing/{id}/approve` | bearer (initiator) | `ApprovePairingRequest` → `EnrollResponse` | |
| `POST /v1/pairing/{id}/cancel` | bearer or join token | → `Pairing` | |
| `POST /v1/pairing/join` | code | `JoinPairingRequest` → `JoinPairingResponse` | |
| `POST /v1/pairing/{id}/poll` | join token (`Veyra-Join-Token` header) | → `Pairing` (joiner view) | poll every 1 s |
| `POST /v1/pairing/{id}/reveal` | join token | `PairingNonce` → `Pairing` | |
| `GET /v1/devices` | bearer | → `DevicesResponse` | includes revoked devices |
| `DELETE /v1/devices/{id}` | bearer | → `Device` | `self` allowed |
| `PUT /v1/devices/self/cert` | bearer | `SetCertRequest` → `Device` | |
| `GET /v1/keys` | bearer | → `GetKeysResponse` | |
| `PUT /v1/keys` | bearer | `PutKeysRequest` → `PutKeysResponse` | CAS on `version` (409 `conflict` on mismatch: fetch again); a changed `login` needs a signature (7.6) |
| `DELETE /v1/account` | bearer + login (or recovery) signature | `DeleteAccountRequest` → `DeleteAccountResponse` | deletes everything of the account (7.7) |
| `GET /v1/collections` | bearer | → `CollectionsResponse` | heads of all collections (polling) |
| `GET /v1/collections/{c}/changes?since=S&limit=N[&purged=P]` | bearer | → `ChangesResponse` | records with `seq > S` by `seq`; `more` + `next_since` for paging; 410 `resync_required` if `0 < S < purged_seq`, unless `P` (later pages of a full read: the first page's `purged_seq`) equals the current `purged_seq` (6) |
| `POST /v1/collections/{c}/batch` | bearer | `BatchRequest` → `BatchResponse` | ≤ 500 ops, one transaction, per-op results |
| `DELETE /v1/collections/{c}` | bearer | → `CollectionInfo` | reset (6) |
| `GET /v1/events` | bearer | → `text/event-stream` | Section 10 |

Batch semantics: ops are applied in order in one SQLite transaction; each gets its own result (`APPLIED`
with the new `version`/`seq`, `CONFLICT` with `current`, or `REJECTED` with an error code such as
`record_too_large`); a conflict does not abort the others. Several ops for the same record in one batch
chain (`expected_version` of the second = version of the first + … ). A replayed op ID answers its original
result. The response's `seq` is the collection head after the batch.

## 10. Notifications (SYNC-003)

`GET /v1/events` with the bearer token opens a Server-Sent Events stream (chosen over WebSocket because
`CefURLRequest` cannot open WebSockets but delivers a streaming response through `OnDownloadData`):

```
event: hello
data: {"collections":{"bookmarks":812,"tabs":40}}

event: change
data: {"collection":"bookmarks","seq":813}

event: pairing
data: {"pairing_id":"…","state":"JOINED"}

event: devices          (device list changed: enrolled, revoked, renamed, certificate)
event: keys             (key bundle changed)
event: revoked          (this device was revoked; the stream ends)
: ping                  (comment every 25 s)
```

The stream ends when the token expires (reconnect with a new token) and on server shutdown. A client
reconnects with exponential backoff and jitter (1 s … 5 min, SYNC-040) and, whenever the stream is down,
polls `GET /v1/collections` every 60 s (doubling up to 5 min while idle). After every (re)connect the
`hello` heads tell it which collections to fetch. Events carry no record data, only collection names and
sequence numbers.

## 11. Limits and errors (SRV-013)

| Limit | Value |
|---|---|
| Request body | 8 MiB (413 `request_too_large`) |
| Ops per batch | 500 |
| Record payload | 256 KiB (per-op `REJECTED record_too_large`) |
| Changes page | default 500, max 1000 records |
| Collections per account | 256 (`Limits.max_collections`; 507 `quota_exceeded` when a write would create one more) |
| Account quota | 2 GiB of payload, 1,000,000 records (`quota_exceeded`) |
| Authenticated requests | 50/s per device, burst 200 (429 with `Retry-After`) |
| Unauthenticated requests | 60/min per client address, burst 30 |
| Failed auth / recovery signatures | lockout after 5 failures per device ID or address: 2, 4, 8 … s, max 15 min |
| Failed sign-ins (7.5) and recoveries by username | 10 per 15 min per username, 30 per 15 min per address (429 `locked_out`) |
| Registrations (7.0) | 10 per hour per address, counting created accounts and `username_taken` answers (429 `rate_limited`) |
| Usernames | `[a-z0-9][a-z0-9._-]{2,31}` (400 `invalid_username`) |
| Pairing joins with unknown codes | 10 per 10 min per address, 50 per 10 min in total |
| Event streams | 4 per device |
| Pairing sessions | 3 open per account, 10 min lifetime |

Errors are HTTP status codes with an `Error {code, message, retry_after_seconds}` body. Codes:
`bad_request` / `invalid_username` / `unsupported_protocol` (400), `unauthorized` / `token_expired` /
`device_revoked` / `bad_signature` / `login_failed` (401), `forbidden` / `registration_closed` (403),
`not_found` (404), `conflict` (409, key bundle CAS; pairing state; device key already enrolled),
`username_taken` (409), `resync_required` (410), `request_too_large` (413), `unsupported_media_type`
(415), `quota_exceeded` (507), `rate_limited` / `locked_out` (429), `internal` (500). Clients must treat an
unknown code by its HTTP status.

## 12. Client algorithm (for `app/features/sync`)

### 12.1 Local state (per profile, SQLite `sync.db`)

- Per collection: `last_seq` (highest applied), `max_seen_seq` (rollback detection), enabled flag.
- Per record: natural ID, record ID, last known server `version`, last applied payload hash.
- **Outbox** (SYNC-002): `op_id`, collection, natural ID, encrypted payload, `expected_version`, attempts.
  Local edits write the local database and the outbox in one transaction; the UI never waits.
- Conflict log (SYNC-044) and last errors (SYNC-010).

### 12.2 Upload

Group outbox entries per collection into batches of ≤ 500 ops / ≤ 4 MiB. Encrypt with
`version = expected_version + 1`. On `APPLIED` update the known version and delete the outbox entry; on
`CONFLICT` merge `current` (5), re-encrypt and replace the outbox entry (new op ID); on `REJECTED` log and drop.
Before uploading a collection, download its changes first (fewer conflicts).

### 12.3 Download

On an event, at startup, after reconnecting and on "Sync now": `changes?since=last_seq` until `more` is false;
for every record: decrypt (skip and log integrity errors), merge into local state, record the version; then
set `last_seq = next_since`. A pending outbox entry for the same record is re-based on the downloaded version
(merged, re-encrypted).

### 12.4 Full resync with merge (first sync of a device, 410, key rotation, > 120 days offline)

Download the whole collection: `changes?since=0`, remember that page's `purged_seq` as `P`, then
`changes?since=<next_since>&purged=<P>` until `more` is false (6). A 410 on a later page means the server
compacted or reset the collection during the read: discard nothing already merged (merging is idempotent),
restart from `since=0`. Merge every record with the local state (first-sync dedupe of bookmarks,
SYNC-042, and of passwords, 13.1), forget the server versions of known records the full read did not return
(the collection was reset or compacted: their next write uses expected version 0), upload the local items the
server lacks or that changed by the merge, then continue
incrementally from the last page's `next_since` (without `purged`). Go reference:
`syncclient.Client.FullRead`.

### 12.5 Timing

Debounce uploads 300 ms after a local change (SYNC-004: ≤ 1 s on LAN); send-tab immediately. Metered
connections (SYNC-014; Windows: the connectivity hint's cost is fixed or variable, or roaming / over the data
limit; macOS: the path is expensive or constrained): with the default setting "Everything except history" the
`history_*` collections wait (download and upload; `history_deletes` does not), and so does an upload of more
than 1 MiB waiting in one collection (a first sync or reset); "Everything" ignores the network's cost, "Nothing"
pauses every collection. Everything waiting goes when the network is unmetered again.

**Store unavailable**: an adapter that cannot apply downloaded records (its database is not loaded or failed)
says so (`ApplyResult.applied = false`, `collection_adapter.h`); the client then records neither the records'
versions nor the new `last_seq` and downloads the same records again after a backoff. An adapter that does not
answer within 60 s is treated the same way.

## 13. Per-collection payloads and merge rules

All payloads are `PlainRecord` (`records.proto`) with `schema` (per-collection schema version, 1), `deleted`,
`hlc`, `device_id` (writer) and one body. Clients keep unknown fields when re-encrypting.

Wire names (4): `profiles` and `send_tab` are account-wide; every other type below is per profile and is
sent as `<type>_<sync id>` (`bookmarks_k7q29xmd`, `history_k7q29xmd`, `history_deletes_k7q29xmd`,
`tabs_k7q29xmd`, `settings_k7q29xmd`, `passwords_k7q29xmd`, `sharedgroups_k7q29xmd`, `readinglist_k7q29xmd`, `clipboard_k7q29xmd`, `pinnedtabs_k7q29xmd`, `ambient_k7q29xmd`, `spaces_k7q29xmd`). Keys and record IDs are derived from the full
wire name (3.1, 3.3); the passwords collections use the vault key.

| Collection | Natural ID (input of 3.3) | Body | Merge rule |
|---|---|---|---|
| `profiles` (account-wide) | profile sync ID (8 chars `[a-z2-7]`) | `SyncProfile` (`PlainRecord.profile = 17`): `sync_id`, `name`, `color`, `avatar`, `order` (each `LwwString`; `order` holds a decimal number as text, sort by (order, sync_id)), `created_ms`, `picture = 7` (`LwwString`, 0.2.6: `""` or a WebP/PNG/JPEG data URL of at most 40 KiB of image data, see 13.1) | per-field LWW by HLC. Delete = tombstone; another device then **unlinks** its local copy (keeps the local data, stops syncing it, tells the user) instead of deleting it. On sign-in a device creates local profiles for account profiles it lacks and links its Default profile to the first account profile unless the user picks another |
| `bookmarks` | node GUID (`00000000-0000-4000-8000-00000000000{1,2,3}` for bar / other / mobile roots) | `Bookmark`: kind (url/folder/separator), `title`, `url` (each `LwwString`), `placement` (parent GUID + fractional-index position + HLC), `date_added_ms` | per-field LWW by HLC; delete wins over concurrent edits (the edited copy goes to "Recently deleted"); a move that would create a cycle is rejected and the node goes to "Recovered items"; children of a missing parent go to "Recovered items" until it arrives; first-sync merge dedupes same URL + same parent path (SYNC-042) |
| `history` | normalized URL (lowercase scheme and host, no fragment) | `HistoryPage`: url, `title` (LwwString), visits (visit ID 16 random bytes, time µs, transition), ≤ 200 visits / ≤ 90 days synced | visits: set union by visit ID; title LWW; then drop visits matched by any `history_deletes` rule (SYNC-043) |
| `history_deletes` | `rule_id` (16 random bytes, 32 lowercase hex; `HistoryDeleteRule.rule_id = 7`); rules written before that field (2026-11-26) carry none and are identified by their content | `HistoryDeleteRule`: kind (url / host / time range / all), url, host, from/to µs, created HLC, rule_id | grow-only; retained 180 days; applied to existing and later-arriving visits |
| `tabs` | the writer's device ID | `DeviceTabs`: device name, windows → tabs (url, title, pinned, group, last active), groups, updated ms | owner-only writes, never conflicts; others read (SYNC-011) |
| `settings` | setting key (e.g. `appearance.theme`) | `Setting`: key, value as JSON text | per-key LWW by HLC; device-local keys are never uploaded (18.2) |
| `send_tab` | message ID (16 random bytes, 32 lowercase hex characters) | `SendTab`: target device ID, url, title, sent ms, sender device ID, `message_id = 6` (the natural ID), `sender_profile = 7` (sync ID of the sender's profile, may be empty) | written once with `ttl_seconds = 30 days`; the target opens it and deletes it (SYNC-012) |
| `passwords` | `entry_id` (16 random bytes as 32 lowercase hex characters) | `PasswordEntry`: `origin`, `username` (both fixed for the life of the entry: editing either = delete the entry + add a new one), `password`, `notes` (per-field `LwwString`), `history` (previous passwords), `entry_id = 6`, `created_ms = 7` | per-field LWW by HLC for password and notes; a replaced password goes to `history`; keys from the vault key (PWD-004) |
| `sharedgroups` (SYNC-018) | `g` + group ID, or `t` + tab ID (IDs: 16 random bytes as 32 lowercase hex) | `SharedGroupItem` (`PlainRecord.shared_group = 18`): a group (`group_id`, `title`, `color`, `created_ms`) or a tab (`tab_id`, `url`, `title`, `favicon`, `placement` = group ID + fractional position, `created_ms`); tombstones: the ID and `keep_open = 9` | per-field LWW by HLC, `placement` one LWW unit, deletes final; see 13.1 "Mirrored tab groups" |
| `readinglist` (client 0.2.8) | `item_id` = 32 lowercase hex: the first 16 bytes of SHA-256(`"readinglist:"` + normalized URL) | `ReadingListItem` (`PlainRecord.reading_list = 19`): `url` (`LwwString`; its stamp is the (re)add), `info` (title, site, excerpt, lead image, minutes, lang, dir), `state` (read), `progress` (permille 0..1000), each with its own `hlc` + `device_id`; `deleted_hlc` / `deleted_device` | per-unit LWW by (HLC, device); the delete stamp keeps the larger; units older than it are dropped and the item exists while `url` is left (an add after a delete revives it). Offline copies are never synced (13.1) |
| `clipboard` (client 0.2.9, SYNC-019) | head: `clip:` + the writer's device ID; chunk n: `clip:<device id>:<n>` | `ClipboardItem` (`PlainRecord.clipboard = 20`): the head (`part` 0) carries `item_id` (random per copy), `kind` (1 text, 2 link, 3 image), `size`, `digest` (SHA-256), `created_ms`, `device_name`, `platform`, images `mime`/`width`/`height`, and either the data inline (`parts` 0) or the number of chunk records (`part` 1..n, 160 KiB each, same `item_id`) | one live item per device, overwritten by each copy; all records written with `ttl_seconds = 3600`; LWW by (HLC, device); receivers use only the newest item (13.1) |
| `pinnedtabs` (client 0.2.10, SYNC-050) | as `sharedgroups`: `t` + tab ID; one group record `g` + `70696e6e656400000000000000000001` (fixed for every account) | `SharedGroupItem` (`PlainRecord.shared_group = 18`, the same body as `sharedgroups`): the fixed group and one tab record per synced pinned tab (`placement` = that group + position) | the `sharedgroups` merge; the pinned-tab rules of 13.1 "Pinned tabs" |
| `ambient` (client 0.2.10, AMB-011) | `item_id` = 16 random bytes as 32 lowercase hex (mixes and YouTube sources); `default` for the default mix | `AmbientItem` (`PlainRecord.ambient = 21`): `kind` (1 saved mix, 2 YouTube source, 3 default mix), `name`, mix `spec` (YouTube layers named `yt:<source item_id>`), source `video_id`, `title`, `duration_ms`, `options`, `thumb`, `created_ms`; default `value` (a preset id or `mix:<item_id>`); tombstones keep `item_id` and `kind` | whole-item LWW by (HLC, device); a delete wins over older writes, a later write revives (13.1 "Ambient mixes") |
| `spaces` (client 0.4.0, WS-002) | `item_id` = the space ID: `default` for the first space every profile has, else 16 random bytes as 32 lowercase hex | `SpaceItem` (`PlainRecord.space = 22`): `space_id`, `name` (clean UTF-8 ≤ 40 characters), `icon` (one emoji or letter, ≤ 32 bytes), `color` (a tab-group colour id or `#rrggbb`), `order`; tombstones keep `space_id` | whole-item LWW by (HLC, device); a delete wins over older writes (13.1 "Spaces") |

P1 types (search engines, Shields exceptions, themes, tab groups) follow the
same pattern (per-entry LWW records); they get their own collection names and body messages when built.

### 13.1 Merge details decided by the client (round 11, `app/features/sync/collections`)

The table above left these open; clients must implement them the same way (every merge is commutative,
associative and idempotent, checked by `tests/unit/sync_plain_record_test.cc` and the simulation in
`tests/unit/sync_collections_test.cc`):

- **Stamps.** Writes are ordered by (`hlc`, writer device ID bytewise); two different values with the same stamp
  fall back to the value bytewise. A merged record carries the later of the two record stamps and the later
  record's unknown fields; `schema` is the maximum.
- **Deletes are final** for `bookmarks`, `passwords` and `profiles`: a tombstone absorbs every edit of the same
  natural ID, earlier or later. A tombstone keeps only the ID (bookmark GUID, `entry_id`, `sync_id`; no title, URL
  or secret). Restoring a deleted bookmark or re-linking a deleted profile creates a new ID.
- **Bookmarks.** `placement` (parent + position) is one LWW unit with its own HLC; `kind` comes from the later
  record; `date_added_ms` is the earliest non-zero value. Positions are strings over `[0-9a-z]` not ending in `0`,
  compared bytewise; children sort by (position, GUID). The tree is derived from the records: a node whose parent
  record is missing, deleted or not a folder, or that is deeper than 64 levels, is shown in the local folder
  "Recovered items" (GUID `00000000-0000-4000-8000-000000000004`, never uploaded; a record may name it as parent);
  in a cycle the node with the newest placement stamp goes there. The record is not changed by this, so the node
  returns when the tree is consistent. Root records (GUIDs ...0001-0003) are never uploaded and are ignored when
  received. First-sync dedupe matches a downloaded node to a local never-synced node with the same kind, the same
  URL (folders: the same title) and the same parent (recursively, so the same parent path); the downloaded values
  win.
- **History.** A visit ID seen twice with different contents keeps the larger (time, transition, device,
  unknown fields) after each side's own filtering. A page whose visits are all filtered is a tombstone that keeps
  `url` and `title` (dropping the title would make the merge depend on order). Whether a merged page differs from
  the server copy is decided after trimming both to 200 visits / 90 days at the local clock, without applying the
  delete rules to the server copy (so visits a rule removed are rewritten away). Transitions: Veyra writes
  Chromium core values (LINK 0, TYPED 1, AUTO_TOPLEVEL 6; back/forward as LINK).
- **History delete rules.** `to_us = 0` on a `URL`, `HOST` or `ALL` rule means "before the rule was made": the
  bound is the physical time of `created_hlc`. Rules a user makes carry an explicit `to_us` (the delete time + 1 ms;
  a single deleted visit becomes a `URL` rule for that millisecond). Rules are uploaded with `ttl_seconds` = the
  rest of 180 days. New rules carry `rule_id` (field 7, the record's natural ID); a receiver identifies a rule
  by a valid `rule_id`, else (older rules) by its content; `CollectAll` re-uploads only the device's own rules.
- **Passwords.** `history` in the record is the union of both histories and both current passwords (a current
  password stamped with the physical time of its HLC), deduplicated by password (latest time), newest 11 kept; so a
  losing password lands in history, and the record's history also holds the current password, which the local view
  leaves out (at most 10 shown). `origin`/`username` come from the later record if two writers disagree.
  **First-sync dedupe**: a downloaded live entry with exactly the same `origin` and `username` as a local entry
  with another `entry_id` that was never synced takes that entry in: the downloaded ID wins, password and notes
  merge per field with the local values stamped with the local entry's last-change time (so the newer password
  wins and the other goes to history; empty notes never replace), histories are joined, the earlier
  `created_ms` is kept; the local entry becomes a local tombstone that is never uploaded. Entries already synced
  on both sides are not merged. The first upload of a never-synced entry stamps its fields with its own
  last-change time, not the time of the sync. Records with an `entry_id` that is not 32 lowercase hex, or a live
  record with an empty origin or one over 2048 characters, are skipped like unreadable ones.
- **Profiles.** `order` sorts as a decimal number (invalid or missing: last), then `sync_id`; local reorders
  renumber the linked profiles 0..n-1.
- **Profile pictures** (`SyncProfile.picture = 7`, since client 0.2.6). The value is `""` (no picture, written when
  a picture is removed) or `data:image/<webp|png|jpeg>;base64,<standard base64>` of at most 40 KiB of image data
  whose first bytes match the format (the client writes a 256 x 256 WebP of about 5-24 KiB, re-encoded from the
  user's image, no metadata). Text, not `bytes`, so the field stays valid UTF-8 for protobuf `string` decoders.
  A whole `profiles` record is then at most about 55 KB of plaintext, far below the 256 KiB record limit (11).
  The server sees the padded record size grow, so it can tell that a profile has a picture, not what it shows.
  Per-field LWW like `name`. A record **without** the field means nobody has set a picture: a device linking a
  local profile that has a picture to such an account profile uploads it (otherwise the account's values replace
  the local ones, as for the name). A value the receiver does not accept (other format, too large, bad base64) is
  not applied and not echoed back; the local picture stays. Older clients (0.2.5) keep field 7 as an unknown
  field and write it back (rule 13.1 "the later record's unknown fields"), so their edits keep the picture; the
  only loss is a race: if a 0.2.5 device edits the profile after another device changed the picture but before
  it downloaded that change, its record carries the older picture with its older stamp, and a newer client that
  merges it keeps the newer picture by its stamp and uploads the merge.
- **Settings.** Downloaded records for keys the receiver does not sync are ignored; values the receiver cannot
  take (wrong type, rejected by validation) stay in the record and are not echoed back.
- **Tabs.** On CONFLICT the owner's record wins with an HLC after the server's; a received record written under
  this device's ID is replaced by its current tabs. Veyra writes its record 3 s after the last tab change (at most
  15 s after the first unsent one) and only when the record would differ (the active tab's `last_active_ms` counts as
  set/unset only).
- **Mirrored tab groups** (`sharedgroups`, client 0.2.8, `app/features/sync/collections/core/shared_groups_sync.h`).
  A tab group marked "Mirror on all devices" is open on every device of the account that syncs the profile. Merge
  (`MergeSharedGroupItem`): `title`, `color`, `url`, `favicon` per-field LWW; `placement` (group + position, same
  position strings as bookmarks) one LWW unit; `created_ms` the earliest non-zero value; deletes final, and a
  merged tombstone has `keep_open` if any merged tombstone has it. The **view** is derived from the records only, so
  every device shows the same: live group records sorted by (`created_ms`, group ID), at most **10** (a later one is
  ignored; the device that has it open stops mirroring it and keeps it as a normal group with a `keep_open`
  tombstone); live tab records whose `placement` names a group of the view, sorted by (position, tab ID), at most
  **100** per group; `url` only `http(s)` up to 2048 bytes; `title` cut to 256 bytes; `favicon` only `""` or a PNG
  data URL up to 8 KiB (others are ignored). **Concurrent duplicates:** two tabs of one group with the same URL
  (without fragment) whose URL was never changed since creation (`url.hlc` physical time = `created_ms`), written by
  different devices within 10 s: the one with the later (`url.hlc`, device, tab ID) is hidden; the device that has it
  open binds that tab to the kept ID (or closes it) and writes a tombstone for the hidden one. **Closing:** a tab
  the user closed gets a tombstone (not `keep_open`) 1.5 s later; a window closing or the app quitting writes
  nothing. A group whose last tab was closed and that is not open on the writing device is deleted. **Stop
  mirroring** writes tombstones for the group and its tabs with `keep_open` = "keep it on my other devices": with
  it, receivers keep the tabs as a normal group; without it, they close them (the tab the user is on is never
  closed: it leaves the group). The collapsed state, custom tab names, pinning and the tab history are not synced.
- **Reading list** (RL-002, `readinglist_sync.cc`). Four last-writer-wins units, each ordered by (`hlc`, writer
  device ID): `url` (the add), `info`, `state`, `progress`; the delete stamp (`deleted_hlc`, `deleted_device`) keeps
  the larger. After a merge every unit older than the delete stamp is cleared, and `PlainRecord.deleted` = no `url`
  left: a delete wins over edits made before it, an add made after it brings the item back (with only the units
  written after the delete). Records that fail validation are ignored and never uploaded back: `item_id` is 32
  lowercase hex and equals the ID of the normalized `url`; `url` is `http(s)` with a host, at most 4096 bytes; no
  NUL characters; title ≤ 4096 bytes, site ≤ 1024, excerpt ≤ 8192, lead image ≤ 4096, lang ≤ 64, dir ≤ 8, device IDs
  ≤ 128, minutes ≤ 999, permille ≤ 1000. A device writes `progress` only after a move of 5 ‰ or more; reading to
  98.5 % marks the item read. Local only: the offline copies of articles (per profile, size-capped, never made in
  private windows) and the reader's look (theme, font, size, width, spacing, alignment). Tombstones are kept 120 days.
- **Universal clipboard** (SYNC-019, `clipboard_sync.cc`, rules in `app/features/clipshare/core/clip_rules.cc`). Each
  device keeps one live item: a copy overwrites its head record (and writes its chunks first, then the head), every
  record with `ttl_seconds = 3600`, so the server forgets it within the hour; nothing is ever deleted explicitly.
  Text and links: clean UTF-8 up to 1 MiB (links: one `http(s)` URL up to 4096 bytes, title up to 512 bytes).
  Images: decoded and re-encoded by the sender (PNG, or JPEG quality 85 when PNG is too big; at most 4096 px a side,
  smaller until it fits) to at most 2 MiB, so up to 13 chunk records (at most 16 accepted). A receiver puts an item on
  the system clipboard only when all of these hold: another device wrote it; it is less than an hour old by
  `created_ms` (and at most 5 minutes in the future); it is newer than the last item applied; nothing was copied
  locally after it was made; it was made after the receiver started (minus 60 s); its chunks are complete and match
  `size` and `digest`. Records that fail validation are ignored. Never shared: copies from password fields or
  from Veyra's password manager (the OS concealed / transient clipboard markers, and the manager's own copies), copies
  made in private windows, copies from other apps unless the profile turned that on. The engine sends a dirty
  `clipboard_*` collection right after `profiles` (latency: the 300 ms upload debounce plus one round trip,
  then the server's change notification to the other devices).
- **Pinned tabs** (`pinnedtabs`, SYNC-050, `app/features/sync/collections/core/pinned_tabs_sync.h`). The pinned tabs
  of a profile's normal windows as one mirrored group (the `sharedgroups` records, merge and view rules above) with
  these differences (`MirrorModelOptions::pinned`): one group with the fixed ID `70696e6e656400000000000000000001`
  that is never deleted (its last tab closing deletes only the tab); a tab **unpinned** by the user gets a `keep_open`
  tombstone (receivers unpin it and keep it open), a tab **closed** by the user a plain one (receivers close it; the
  tab the user is on is only unpinned); **duplicates** have no time limit: a tab whose URL (without fragment) was never
  changed since creation and equals the URL of an earlier kept tab written by another device is hidden and bound to
  that tab, so the first sync of a device whose pinned tabs show the same pages adds none (one device's own two tabs
  with the same page stay two). While the type is off or the device is signed out nothing is written and local
  pinned tabs that are not in the view are not closed or unpinned. Only `http(s)` pages sync; `veyra://` pages
  (including the workspace pages `veyra://kanban|canvas|mindmap|dashboard|pomodoro/?id=…`, whose IDs are local) and
  `file://` stay local pinned tabs. The local tab's ID in the session is `p` + the tab ID (so session restore never
  duplicates). The engine sends a dirty `pinnedtabs_*` or `ambient_*` collection right after `clipboard`.
- **Ambient mixes** (`ambient`, AMB-011, `app/features/sync/collections/core/ambient_sync.h`). Every record is one
  LWW unit ordered by (`hlc`, writer device ID), then by encoding: an edit replaces the whole item; a tombstone wins
  over every older write; a later write brings the item back. Validation (otherwise ignored, never uploaded back):
  `item_id` 32 lowercase hex for kinds 1 and 2, `default` for kind 3; names clean UTF-8 up to 60 bytes; a mix `spec`
  that parses (`master=0.80;rain=0.60;yt:<item_id>=0.50;yt:<item_id>:m=1`); an 11-character `video_id`; `thumb` empty
  or a `data:image/` URL up to 48 KiB. A device's own rows are matched to items through a local table (item ↔ row ↔
  last agreed content). **First sync:** a local mix or source with the same content as a downloaded item that no row
  holds yet takes that item (no duplicate); two items with the same content (saved on two devices before either
  synced) become one: the smaller `item_id` is kept and the device holding the other deletes it. Two different mixes
  with the same name are both kept, the arriving one renamed `<name> (2)` on every device. A mix waits until every
  source it names is present; items beyond 50 mixes / 50 sources wait. The default mix is written only when a user
  picks one (a device still on the built-in default that never synced it does not overwrite the account's choice).
  Not synced: what is playing, the current unsaved mix and its volumes, the last mix, playback positions.
- **Spaces** (`spaces`, WS-002, `app/features/sync/collections/core/spaces_sync.h`). The profile's list of spaces
  (name, icon, colour, order); one LWW unit per space, ordered by (`hlc`, writer device ID), then by encoding: an
  edit replaces the whole item, a tombstone wins over every older write. Validation (otherwise ignored): `space_id`
  `default` or 32 lowercase hex; the fields are sanitized like a local edit (name trimmed and cut, an unknown colour
  becomes `blue`). A profile that never added or edited a space (its list is the implicit single `default` space)
  uploads nothing, so a new device never overwrites the account's names. A deleted space's tabs move to the first
  space on each device. Not synced: which tab is in which space, the shown space, the tabs themselves (open tabs and
  pinned tabs have their own types). The engine sends a dirty `spaces_*` collection right after `clipboard`, with
  `pinnedtabs_*` and `ambient_*`.
- **Send tab.** Only `http(s)` URLs up to 2048 bytes; titles cut to 256 bytes. Only the device named in
  `target_device_id` shows a message (the sender's own and other devices' messages are ignored). Opening or dismissing
  it writes a tombstone (`deleted`, `send_tab` with only `message_id`; no URL, title or devices) with `ttl_seconds` =
  the rest of the 30 days (at least one day); a delete wins every conflict. Messages older than 30 days by `sent_ms`
  are not shown. A target keeps the IDs it deleted until their TTL ends and deletes a copy downloaded again (full
  resync before its delete arrived). Several profiles: the target shows a message in its local profile linked to
  `sender_profile`, else in its Default profile.

## 14. What the server sees (metadata)

Stored per account: account ID, **username** (accounts created by registration; chosen by the user, so it
may identify them), creation time, key bundle (recovery and login wraps, their salts and Argon2id limits,
key check, recovery and login auth public keys, vault wrap), devices (ID, **name and platform as entered on
the device**, public keys, certificate, created / last-seen time, revocation time, how it enrolled), sealed
ARKs after rotations; per collection: name (= data type, plus the 8-character profile sync ID for
per-profile types, so the server sees **how many synced profiles** an account has and which collections
belong to the same profile, but not their names), head and purged sequence, record count and bytes; per
record: keyed-hash ID, version, sequence, deleted flag, ciphertext size (padded to buckets), modification
time, expiry; applied op IDs (30 days). Per server: a random secret for the fake login salts (7.5). In
memory only: pairing sessions, auth challenges, rate-limit counters by client address and by username,
event-stream subscriptions. Logged: method, route pattern, status, duration, bytes; never tokens, record IDs,
codes, usernames, payloads or client addresses (SRV-006).

Not visible: URLs, titles, bookmark tree, history, tab contents, settings values, saved passwords, the
account password, profile names, colors, avatars and pictures, which record is which. Visible patterns: the
username, how many profiles and records of each type and how big, when devices are active and write, how
many devices and their names. The login and recovery slots let a server operator (or a thief of the
database or a backup) **guess the password offline**: each guess costs one Argon2id derivation (256 MiB, 3
passes) compared against `login.auth_pub`, so the account is as strong as its password; the client's
password rules (2) and Argon2id are the defense, the recovery key (160 random bits) cannot be guessed. The
threat model lists these as accepted risks R9 and R19.

## 15. Backups (SRV-014)

The server takes a consistent online snapshot (`VACUUM INTO`) every day at 03:30 UTC into
`/data/backups/veyra-sync-YYYYMMDD-HHMMSS.db`, verifies it (`PRAGMA integrity_check`), and keeps the newest 30.
`veyra-sync admin backup` makes one on demand. Restore: `server/veyra-sync/README.md`. Snapshots contain
the same ciphertext as the live database, so a restored older snapshot looks like a rollback to clients
(SYNC-028 warning) and devices re-upload what they have that the server lacks.

## 16. Open points

- Writing another device's certificate (a rotation re-certifies only itself; the others do so when they adopt
  the new key, 3.5).
- A collection reset reaches only devices behind the purge horizon (6); an explicit "reset" marker in the
  collection head would let up-to-date devices merge back at once.
- Bringing deletes back to a device that was away longer than the tombstone retention (6).

- QR code pairing (P2): same protocol, the QR carries the code.
- Attaching a username and password to an existing setup-token account (needs an "add login" call that sets
  the username; not in v1: such accounts keep pairing and the recovery key).
- Changing the username (not in v1: create a new account and move devices).
- Passwords (P2): whether the vault key should be wrapped by an extra secret (OS re-auth only, or its own
  passphrase) instead of only by the ARK — decide with the built-in password manager.
- History volume limits beyond SYNC-005 (e.g. 1 million visits) are untested.
