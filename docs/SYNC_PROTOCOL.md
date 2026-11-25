# Veyra Sync Protocol, version 1

Status: **v1, server implemented** (2026-11-26, `server/veyra-sync/`); the Veyra client (C++,
`app/features/sync/`) is not written yet. This document is the contract between the two: a client built from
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
- The first device of an account enrolls with a one-time **setup token** from the server's admin CLI. Further
  devices enroll by **pairing** with an existing device (short code + 6-digit comparison string, X25519) or
  with the **recovery key** (SYNC-025).
- Changes reach other devices through a **Server-Sent Events** stream (`/v1/events`); clients poll
  (`/v1/collections`) when the stream is down (SYNC-003).

Notation: `||` concatenation; `u8/u32/u64` big-endian unsigned integers; `lp(x)` = `u32(len(x)) || x`;
strings are UTF-8 without terminator; `b64u` = base64url without padding (RFC 4648 §5); `b64` = standard
base64 with padding (protojson's encoding of `bytes`).

## 2. Accounts, devices, keys

| Thing | Format | Where |
|---|---|---|
| Server ID | 16 random bytes, b64u (22 chars) | `GET /v1/info`; the client stores it at enrollment and binds signatures to it |
| Account | one per Veyra **profile** that enables sync (SYNC-001). Account ID: 16 random bytes, b64u, server-assigned | server; recovery kit |
| Device ID | 16 random bytes, b64u, server-assigned | server; client |
| Device signing key | Ed25519 key pair (`crypto_sign_keypair`) | private key in the OS keystore; public key on the server |
| Device box key | X25519 key pair (`crypto_box_keypair`) | private key in the OS keystore; public key on the server (used to deliver a new ARK after key rotation) |
| ARK | 32 random bytes (`randombytes_buf`) | OS keystore of every enrolled device; on the server only wrapped by the recovery key (and, after a rotation, sealed to each device's box key) |
| Key epoch | u32, starts at 1, +1 per key rotation | part of every ciphertext |
| Recovery key | 20 random bytes shown as 32 Crockford base32 characters in 8 groups of 4 (`7H2K-…`) | printed/saved recovery kit only; never sent anywhere |
| Vault key (passwords, P2) | 32 random bytes, separate from the ARK (PWD-004) | OS keystore; on the server wrapped by an ARK-derived key |

The **recovery kit** (SYNC-029) is a text/PDF with: server URL, server ID, account ID, recovery key, creation
date, and the sentence "If you lose every device and this key, your synced data cannot be recovered by anyone."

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
| Password collections | the collection keys above with **the vault key in place of the ARK** (collection `passwords`) |
| Recovery master | `M = Argon2id(recovery key normalized, salt 16 bytes, opslimit, memlimit)`, 32 bytes |
| Recovery wrap key | `KDF(M, "veyra-sync/v1/recovery/wrap")` |
| Recovery auth key | Ed25519 key pair from seed `KDF(M, "veyra-sync/v1/recovery/auth")` (`crypto_sign_seed_keypair`) |

Argon2id parameters are stored in the key bundle so they can be raised later; v1 writes
`opslimit = 3`, `memlimit = 268435456` (libsodium `MODERATE`, 256 MiB), parallelism 1 (libsodium's fixed
value). Recovery key normalization: uppercase; remove spaces and `-`; map `O`→`0`, `I`/`L`→`1`; the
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
implementations, so test vectors use compression 0).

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
- `vault_wrap` (optional, P2): `nonce(24) || XChaCha20-Poly1305(key = vault wrap key, vault key, AAD =
  "veyra-sync/v1/vault-wrap" || u32(epoch))`.

### 3.5 Device certificates

Whoever holds the ARK vouches for a device's keys: `cert = BLAKE2b-256(key = device certificate key, msg =
"veyra-sync/v1/device-cert" || lp(sign_pub) || lp(box_pub))`. The pairing initiator writes the new device's
certificate on approval, the first device and a recovery-enrolled device write their own
(`PUT /v1/devices/self/cert`). Clients verify every device's certificate in the device list and show a device
without a valid one as **"Unverified device — not added by one of your devices"** (it can only have been
added by someone controlling the server); key rotation never seals the ARK to such a device.

### 3.6 Key rotation (SYNC-027, optional after a revocation)

1. The rotating device revokes the device(s), generates a new ARK, epoch + 1.
2. It writes a new key bundle (new recovery wrap with a **new recovery key** shown to the user, new key check)
   and, for every other non-revoked device with a valid certificate, `sealed = crypto_box_seal(new ARK,
   box_pub)` (`PUT /v1/keys` with `sealed[]`), and re-issues their certificates under the new ARK.
3. It resets every collection (`DELETE /v1/collections/{c}`) and re-uploads all local data under the new
   epoch (same as "Reset sync", SYNC-046).
4. Other devices get a `keys` event, fetch `GET /v1/keys` (`sealed_for_me`), open it with their box key,
   check `key_check`, store the new ARK and do a full resync with merge (12.4).

## 4. Records and collections

A **collection** is a data type (Section 13) named `[a-z][a-z0-9_]{0,31}`. A **record** is the server's unit
of storage and concurrency:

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
  missed a delete, so it does a full resync with merge of that collection (12.4). A device offline more than
  120 days therefore merges instead of resurrecting deleted data with stale writes.
- **Reset** (SYNC-046): `DELETE /v1/collections/{c}` removes all records of a collection; `seq` is kept (it
  never goes backwards) and `purged_seq = seq`, so every other device gets 410 and resyncs.

## 7. Enrollment, pairing, recovery

### 7.1 First device (setup token)

1. The owner runs `docker exec veyra-sync veyra-sync admin setup-token` on the mini PC (valid 24 h, single
   use; one token per account, i.e. per synced profile).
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

1. The user enters server URL, account ID and recovery key (from the kit).
2. `GET /v1/recovery/params?account_id=…` → `{kdf, opslimit, memlimit, salt}`; derive `M`, the wrap key and
   the recovery auth key pair.
3. `POST /v1/enroll/recovery/challenge {account_id}` → challenge; `POST /v1/enroll/recovery {account_id,
   challenge, device, signature}` with `signature = Ed25519(recovery auth key, "veyra-sync/v1/recovery-enroll"
   || lp(server_id) || lp(account_id) || lp(challenge) || lp(sign_pub) || lp(box_pub))` → `{device_id}`.
4. Authenticate, `GET /v1/keys`, unwrap `wrapped_ark`, check `key_check`, `PUT /v1/devices/self/cert`.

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

## 8. Authentication

1. `POST /v1/auth/challenge {device_id}` → `{challenge (32 bytes), expires_at_ms}` (60 s, single use).
2. `POST /v1/auth/token {device_id, challenge, signature}`, `signature = Ed25519(device signing key,
   "veyra-sync/v1/auth" || lp(server_id) || lp(device_id) || lp(challenge))` →
   `{access_token, expires_at_ms, account_id}`.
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
| `POST /v1/enroll/first` | setup token | `EnrollFirstRequest` → `EnrollResponse` | creates the account |
| `POST /v1/auth/challenge` | – | `ChallengeRequest` → `ChallengeResponse` | |
| `POST /v1/auth/token` | signature | `TokenRequest` → `TokenResponse` | |
| `GET /v1/recovery/params?account_id=` | – | → `RecoveryParams` | |
| `POST /v1/enroll/recovery/challenge` | – | `RecoveryChallengeRequest` → `ChallengeResponse` | |
| `POST /v1/enroll/recovery` | recovery signature | `EnrollRecoveryRequest` → `EnrollResponse` | |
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
| `PUT /v1/keys` | bearer | `PutKeysRequest` → `PutKeysResponse` | CAS on `version`; 409 with the current bundle on mismatch |
| `GET /v1/collections` | bearer | → `CollectionsResponse` | heads of all collections (polling) |
| `GET /v1/collections/{c}/changes?since=S&limit=N` | bearer | → `ChangesResponse` | records with `seq > S` by `seq`; `more` + `next_since` for paging |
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
| Collections per account | 64 |
| Account quota | 2 GiB of payload, 1,000,000 records (`quota_exceeded`) |
| Authenticated requests | 50/s per device, burst 200 (429 with `Retry-After`) |
| Unauthenticated requests | 60/min per client address, burst 30 |
| Failed auth / recovery signatures | lockout after 5 failures per device ID or address: 2, 4, 8 … s, max 15 min |
| Pairing joins with unknown codes | 10 per 10 min per address, 50 per 10 min in total |
| Event streams | 4 per device |
| Pairing sessions | 3 open per account, 10 min lifetime |

Errors are HTTP status codes with an `Error {code, message, retry_after_seconds}` body. Codes:
`bad_request` (400), `unauthorized` / `token_expired` / `device_revoked` / `bad_signature` (401),
`forbidden` (403), `not_found` (404), `conflict` (409, key bundle CAS; pairing state), `resync_required`
(410), `request_too_large` (413), `unsupported_media_type` (415), `quota_exceeded` (507),
`rate_limited` / `locked_out` (429), `unsupported_protocol` (400), `internal` (500).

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

Download the whole collection (`since = 0`), merge every record with the local state (first-sync dedupe of
bookmarks, SYNC-042), upload the local items the server lacks or that changed by the merge, then continue
incrementally.

### 12.5 Timing

Debounce uploads 300 ms after a local change (SYNC-004: ≤ 1 s on LAN); send-tab immediately. Metered
connections: defer history (SYNC-014).

## 13. Per-collection payloads and merge rules

All payloads are `PlainRecord` (`records.proto`) with `schema` (per-collection schema version, 1), `deleted`,
`hlc`, `device_id` (writer) and one body. Clients keep unknown fields when re-encrypting.

| Collection | Natural ID (input of 3.3) | Body | Merge rule |
|---|---|---|---|
| `bookmarks` | node GUID (`00000000-0000-4000-8000-00000000000{1,2,3}` for bar / other / mobile roots) | `Bookmark`: kind (url/folder/separator), `title`, `url` (each `LwwString`), `placement` (parent GUID + fractional-index position + HLC), `date_added_ms` | per-field LWW by HLC; delete wins over concurrent edits (the edited copy goes to "Recently deleted"); a move that would create a cycle is rejected and the node goes to "Recovered items"; children of a missing parent go to "Recovered items" until it arrives; first-sync merge dedupes same URL + same parent path (SYNC-042) |
| `history` | normalized URL (lowercase scheme and host, no fragment) | `HistoryPage`: url, `title` (LwwString), visits (visit ID 16 random bytes, time µs, transition), ≤ 200 visits / ≤ 90 days synced | visits: set union by visit ID; title LWW; then drop visits matched by any `history_deletes` rule (SYNC-043) |
| `history_deletes` | rule ID (16 random bytes, hex) | `HistoryDeleteRule`: kind (url / host / time range / all), url, host, from/to µs, created HLC | grow-only; retained 180 days; applied to existing and later-arriving visits |
| `tabs` | the writer's device ID | `DeviceTabs`: device name, windows → tabs (url, title, pinned, group, last active), groups, updated ms | owner-only writes, never conflicts; others read (SYNC-011) |
| `settings` | setting key (e.g. `appearance.theme`) | `Setting`: key, value as JSON text | per-key LWW by HLC; device-local keys are never uploaded (18.2) |
| `send_tab` | message ID (16 random bytes, hex) | `SendTab`: target device ID, url, title, sent ms, sender device ID | written once with `ttl_seconds = 30 days`; the target opens it and deletes it (SYNC-012) |
| `passwords` (P2) | entry ID (random) | `PasswordEntry`: origin, username, password, notes, history | per-entry LWW + previous values kept inside the entry; keys from the vault key (PWD-004) |

P1 types (reading list, search engines, Shields exceptions, themes, tab groups, ambient mixes) follow the
same pattern (per-entry LWW records); they get their own collection names and body messages when built.

## 14. What the server sees (metadata)

Stored per account: account ID, creation time, key bundle (recovery wrap, salt, Argon2id limits, key check,
recovery auth public key), devices (ID, **name and platform as entered on the device**, public keys,
certificate, created / last-seen time, revocation time, how it enrolled), sealed ARKs after rotations; per
collection: name (= data type), head and purged sequence, record count and bytes; per record: keyed-hash ID,
version, sequence, deleted flag, ciphertext size (padded to buckets), modification time, expiry; applied op
IDs (30 days). In memory only: pairing sessions, auth challenges, rate-limit counters by client address,
event-stream subscriptions. Logged: method, route pattern, status, duration, bytes; never tokens, record IDs,
codes, payloads or client addresses (SRV-006).

Not visible: URLs, titles, bookmark tree, history, tab contents, settings values, passwords, which record is
which. Visible patterns: how many records of each type and how big, when devices are active and write, how
many devices and their names. The threat model lists this as accepted risk R9.

## 15. Backups (SRV-014)

The server takes a consistent online snapshot (`VACUUM INTO`) every day at 03:30 UTC into
`/data/backups/veyra-sync-YYYYMMDD-HHMMSS.db`, verifies it (`PRAGMA integrity_check`), and keeps the newest 30.
`veyra-sync admin backup` makes one on demand. Restore: `server/veyra-sync/README.md`. Snapshots contain
the same ciphertext as the live database, so a restored older snapshot looks like a rollback to clients
(SYNC-028 warning) and devices re-upload what they have that the server lacks.

## 16. Open points

- QR code pairing (P2): same protocol, the QR carries the code.
- Passwords (P2): whether the vault key should be wrapped by an extra secret (OS re-auth only, or its own
  passphrase) instead of only by the ARK — decide with the built-in password manager.
- History volume limits beyond SYNC-005 (e.g. 1 million visits) are untested.
