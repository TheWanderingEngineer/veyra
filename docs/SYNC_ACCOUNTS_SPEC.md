# Veyra Sync accounts, profiles and passwords (round 11 design, 2026-11-26)

Owner request: "do the passwords, the profiles and ... register system and login to sync and save
profiles, passwords, etc." This note is the binding design for round 11. It amends
`docs/SYNC_PROTOCOL.md` (v1); the server agent folds it into that document (new sections) and the Go
reference client and test vectors become the arbiter again once written. Anything below marked
*(server decides)* may be adjusted by the server work, which then tells the client side.

## A. What changes for the user

- **Create account**: username + password (+ password again) in Settings → Sync. Veyra also creates a
  **recovery key** and shows the recovery kit once ("save this; it resets a forgotten password").
- **Sign in** on another device: server address (prefilled), username, password. No setup token, no
  second device needed. Pairing with a code (7.2) stays as an alternative; recovery key (7.3) stays for
  "forgot password".
- One account per Veyra install holds **several profiles**. Each local profile has a "Sync this
  profile" switch and per-type switches (bookmarks, history, open tabs, settings, passwords).
  Signing in on a new device brings the account's profiles: a profile this device lacks is created
  (name, color, avatar), the local Default profile is linked to the account's first profile unless
  the user picks another in the sign-in dialog.
- The server still never sees passwords, keys or data in the clear. The account password never leaves
  the device; the server stores only a public key derived from it.

## B. Protocol additions (amend SYNC_PROTOCOL.md)

### B.1 Usernames and passwords

- Username: `[a-z0-9][a-z0-9._-]{2,31}` after the client lowercases ASCII. Unique per server.
- Password: UTF-8, Unicode NFC, at least 10 characters; the client rejects weak passwords (a simple
  strength estimate: length, character classes, top common passwords list, not equal to the username).
  The password is never sent anywhere.

### B.2 Key derivation (adds to 3.1)

| Key | Derivation |
|---|---|
| Login master | `L = Argon2id(password NFC bytes, salt 16 bytes, opslimit, memlimit)`, 32 bytes; v1 writes opslimit 3, memlimit 268435456 (as recovery) |
| Login wrap key | `KDF(L, "veyra-sync/v1/login/wrap")` |
| Login auth key | Ed25519 key pair from seed `KDF(L, "veyra-sync/v1/login/auth")` |

`KeyBundle` gains `login` (same message shape as `RecoveryWrap`: kdf, opslimit, memlimit, salt,
`wrapped_ark = nonce(24) || XChaCha20-Poly1305(login wrap key, ARK, AAD = "veyra-sync/v1/login-wrap" ||
u32(epoch))`, `auth_pub`). `vault_wrap` becomes **required** for accounts created by registration (the
vault key is generated at registration).

### B.3 Register (new 7.0)

1. Client: device keys, ARK (epoch 1), vault key, recovery key + salt, login salt; key bundle with
   `recovery`, `login`, `key_check`, `vault_wrap`; own device certificate.
2. `POST /v1/accounts/register {username, device, bundle, cert}` → `EnrollResponse {account_id,
   device_id}` (+ the username). Errors: 409 `username_taken`, 403 `registration_closed`, 429.
3. Server config `VEYRA_SYNC_REGISTRATION = open | token | closed` (default **open**: the server is
   reachable only inside the owner's tailnet); `token` requires a setup token in the request.
   `veyra-sync admin` gets `accounts` (list usernames, created, devices, bytes) and `delete-account`.
4. Show the recovery kit (now also with the username), user confirms it is saved.

### B.4 Sign in (new 7.5)

1. `GET /v1/login/params?username=` → `{kdf, opslimit, memlimit, salt}`. Unknown usernames get a
   deterministic fake salt (keyed hash of the username with a server secret) and the same limits, so the
   endpoint does not reveal which usernames exist.
2. Derive `L`, the wrap key and the auth key pair.
3. `POST /v1/enroll/login/challenge {username}` → challenge (60 s, single use);
   `POST /v1/enroll/login {username, challenge, device, signature}`, `signature = Ed25519(login auth key,
   "veyra-sync/v1/login-enroll" || lp(server_id) || lp(username) || lp(challenge) || lp(sign_pub) ||
   lp(box_pub))` → `EnrollResponse`. A wrong password and an unknown username give the same error
   (401 `login_failed`). Failed attempts are rate limited per username and per client address
   *(server decides the numbers; e.g. 10 per 15 minutes per username)*.
4. Authenticate (8), `GET /v1/keys`, unwrap `login.wrapped_ark`, check `key_check`, unwrap the vault
   key, `PUT /v1/devices/self/cert`, then first sync (12.4).

### B.5 Change password, forgot password, delete account

- **Change password** (any enrolled device; asks for the current password): new login salt and
  `login` slot, `PUT /v1/keys` with `login_change_sig = Ed25519(current login auth key,
  "veyra-sync/v1/login-change" || lp(server_id) || lp(account_id) || lp(new login auth_pub))`. The server
  accepts a changed `login.auth_pub` only with a valid signature by the old login key **or** by the
  recovery auth key (`recovery_change_sig`, same message with "veyra-sync/v1/login-reset").
- **Forgot password**: sign in with username + recovery key (7.3, extended to look up the account by
  username), then set a new password (recovery-signed change).
- **Delete account**: `DELETE /v1/account` with a login-key signature over
  `"veyra-sync/v1/account-delete" || lp(server_id) || lp(account_id)` deletes everything on the server.

### B.6 Profiles and collections (amends 2 and 4)

- An account is per **install/user**, no longer per profile. Per-profile data types use wire collection
  names `<type>_<sync id>` (see `app/features/sync/collection_adapter.h`); account-wide types are
  `profiles` and `send_tab`. The server's per-account collection limit rises to 256 *(server decides)*.
- New collection `profiles`: natural ID = sync ID; body `SyncProfile` (new `PlainRecord` oneof field
  `profile = 17`): `sync_id`, `name` (LwwString), `color` (LwwString), `avatar` (LwwString), `order`
  (LwwString holding a decimal), `created_ms`. Delete = tombstone; another device then **unlinks** its
  local copy (keeps the local data, stops syncing it, tells the user) rather than deleting it.
  *Amended 2026-12-05 (client 0.2.6, profile pictures):* `picture = 7` (LwwString): `""` or a WebP/PNG/JPEG data
  URL of at most 40 KiB of image data, per-field LWW; details and compatibility with 0.2.5 clients in
  SYNC_PROTOCOL.md 13.1 ("Profile pictures"). No server change.
- Passwords: collection `passwords_<sync id>`, keys from the vault key (3.1), body `PasswordEntry`
  (natural ID = entry ID). Add fields to `PasswordEntry`: `entry_id = 6`, `created_ms = 7`. Origin and
  username are fixed per entry (editing either = delete the entry + add a new one); password and notes
  are per-field LWW (existing `LwwString`s).

## C. Who builds what (round 11)

| Part | Where |
|---|---|
| Server: register/login/change/delete, params, limits, proto, Go reference client + vectors, protocol doc, deploy on the mini PC | `server/veyra-sync`, `proto/`, `docs/SYNC_PROTOCOL.md` |
| Sync engine: libsodium (`cmake/FetchSodium.cmake`), `app/services/crypto` (contract `crypto.h`), accounts (register/sign in/recovery/pairing/devices/change password/sign out), keystore use, transport (CefURLRequest, SSE), `sync.db`, outbox, Settings → Sync UI, `veyra://sync-internals` | `app/features/sync` (not `collections/`), `app/services/crypto`, `ui/` sync pages |
| Collections: PlainRecord codec (unknown fields kept), HLC use, adapters for profiles, bookmarks, history, history_deletes, settings, tabs, passwords; profile sync IDs; merge rules; deterministic simulation tests (SYNC-049) | `app/features/sync/collections`, small hooks in the bookmarks/history/prefs/profiles stores |
| Password manager: vault, capture/fill, save prompt, Settings → Passwords, generator, OS re-auth, CSV import/export, `PasswordSyncSource` | `app/features/passwords`, renderer hooks, `ui/` passwords pages |
