# Veyra Threat Model

Expands requirements Section 15.4. Security invariants (Section 15.1, SEC-001..SEC-009) are non-negotiable (requirements 0.6 rule 1). This is a living document: update it with every change touching a trust boundary (SEC-042) and at each phase exit.

Last updated: 2026-12-12 (security audit `docs/audits/2026-12-12-security.md`: B2 feature events per page and tab-page URL limits, B1 parser robustness tests, dashboard local-address guard; open: S6 agent Vault-note reads, S7 dangerous downloads, S8 CRLSet/CT, S9 update freeze). Before that, 2026-11-26 (password manager follow-up: B5 rows and R6 for Windows Hello re-auth, trusted events only, shadow-root forms, the pinned Public Suffix List; round 11: built-in password manager — B5 stolen-device and web-page rows, R6; sync accounts with username and password — B6 rogue enrollment / stolen token / logs rows, R9 usernames and profile count visible, R19 offline password guessing, R20 sign-in lockout and username discovery). Before that, same day (sync server implemented and deployed: B6 sync rows, R8/R9 detailed, R17 shared mini PC, R18 backups on one disk; `docs/SYNC_PROTOCOL.md`). Before: 2026-11-25 (R15 local CEF pinned and R16 test code out of release builds, audit F1/F7; security and privacy audit `docs/audits/2026-11-25-security-privacy.md`: veyra:// subresources refused to web pages, renderer process messages, local CEF build R15, test switches R16, R5/R14 updated; 2026-11-22: privacy and security defaults R11..R13, DNS row; earlier rows: Phase 1 start, mitigations **planned** unless noted).

## 1. Scope and assumptions

- **In scope:** the Veyra browser (C++ browser process, CEF/Chromium child processes, internal `veyra://` UI), its local data, the self-hosted sync server, the update feed, and the build/release pipeline.
- **Out of scope:** vulnerabilities inside Chromium itself (mitigated by staying current, SEC-043), OS kernel compromise, a fully compromised developer machine, physical attacks on an unlocked running machine.
- **Assumptions:** single user; devices reach the mini PC over Tailscale (SRV-003); builds are unsigned (Windows) / ad-hoc signed (macOS) for now, so update integrity rests entirely on Ed25519 (UPD-002, UPD-010); the developer enables OS disk encryption (BitLocker / FileVault) — recommended, not enforced.

## 2. Assets

| ID | Asset | Where | Sensitivity |
|---|---|---|---|
| A1 | Browsing data: history, bookmarks, open tabs, reading list, sessions | Profile SQLite DBs (5.4) | High (privacy) |
| A2 | Web credentials & cookies, site storage | Chromium-managed profile storage; password-manager extensions | Critical |
| A3 | Sync keys: Account Root Key (ARK), per-collection keys, device Ed25519 key, recovery passphrase | OS keystore (DPAPI/Credential Manager, Keychain); wrapped ARK on server | Critical |
| A4 | AI provider API keys; Safe Browsing API key | OS keystore | High (financial) |
| A5 | AI chat history and page context sent to providers | Profile (encrypted at rest, AI-017); in transit to providers | High |
| A6 | Integrity of browser UI (what the user sees as "Veyra" vs. web content) | Rendering | High (anti-phishing) |
| A7 | Integrity of Veyra binaries and updates | Install dir; update feed | Critical (code execution) |
| A8 | Ed25519 update-signing private key | Developer-controlled storage | Critical |
| A9 | Sync server data (ciphertext, metadata, wrapped ARK, device list) | Docker volume on mini PC + backups | Medium (ciphertext) / metadata privacy |
| A10 | Private-window data | Memory only | High |
| A11 | Logs, crash dumps | `…/Veyra/Logs`, `…/Veyra/Crashpad` | Medium (may leak data if misconfigured) |
| A12 | Veyra Vault and Stash (planned, `docs/VAULT_SPEC.md`): files, notes, links, tags; Vault keyring | Server: `/mnt/data/veyra/vault` + `/stash` (ciphertext); devices: `<User Data>/Veyra/vault/index.db` (decrypted names, tags, note text), encrypted chunk cache | High (personal files); the server copy may be the only copy (R22) |

## 3. Trust boundaries

```
 [Web content renderer]  [Extension processes]   (sandboxed, site-isolated, untrusted)
          │  Mojo IPC (Chromium)    │
          ▼                         ▼
 ┌──────────────────── Browser process (trusted) ───────────────────────┐
 │  CEF client handlers ◀──B2── veyra:// UI renderer (semi-trusted)      │
 │  (cefQuery JSON bridge, validated)                                    │
 │  Services: Sync, AI, Shields, Updater, Storage ──B5── OS keystore     │
 └───────┬───────────────┬──────────────┬───────────────┬────────────────┘
      B6 │ TLS           │ TLS          │ TLS           │ local FS (B7)
         ▼               ▼              ▼               ▼
  Sync server      Update feed     AI providers /   Profile dir, logs,
  (mini PC, tailnet) (mini PC)     filter lists      downloads
```

| ID | Boundary | Trusted side | Untrusted side |
|---|---|---|---|
| B1 | Renderer ↔ browser process (Chromium Mojo IPC, CEF callbacks) | Browser process | Web-content renderers (any site) |
| B2 | `veyra://` UI renderer ↔ browser process (CEF message router `window.cefQuery`, JSON) | Browser process | UI renderer (trusted code, but treated as untrusted input — it renders some web-derived data such as titles/URLs/favicons) |
| B3 | Extensions ↔ browser/web content | Browser process | Extension processes and their content scripts |
| B4 | Web content ↔ browser UI surface (visual) | Veyra chrome | Page pixels, popups, full-screen, dialogs |
| B5 | Browser process ↔ OS keystore / OS integration | OS | — (protects secrets at rest) |
| B6 | Client ↔ network services (sync server, update feed, AI providers, filter-list hosts, search suggestions) | Client | Network and remote servers |
| B7 | Client ↔ local filesystem (profile, downloads, imports, themes) | Browser process | Files written by other software or downloaded |
| B8 | Page content ↔ AI model prompt | User intent | Page text (prompt injection) |
| B9 | Build/release pipeline ↔ third-party sources | Pinned, hashed inputs | CDNs, registries, CI actions |

## 4. Threats and mitigations per boundary

STRIDE category in brackets (S spoofing, T tampering, R repudiation, I information disclosure, D denial of service, E elevation of privilege).

### B1 — Renderer ↔ browser process
| Threat | Mitigations | Req IDs |
|---|---|---|
| Renderer exploit escapes to OS [E] | Chromium sandbox on for renderer/GPU/utility, asserted in CI; no `--no-sandbox` | SEC-001, TST-006 |
| Compromised renderer reads other sites' data [I] | Site-per-process isolation never relaxed for memory | SEC-002, ARC-002 |
| Malformed IPC to Veyra handlers (CefClient callbacks, custom process messages) [E/T] | Treat all messages as untrusted; validate type/size/range/origin; fail closed; fuzzing. Implemented: the only custom renderer→browser message is `veyra.audio` (TAB-005): accepted only from `PID_RENDERER` with a single bool, keyed by the browser-side frame id, at most 64 frames per tab (`tabs::TabAudioReports`); a compromised renderer can at most show its own tab's speaker, keep that tab awake and duck ambient sound. No fuzz target yet | SEC-009, SEC-040, TAB-005 |
| Dangerous switches weaken model [E] | Switch scan in CI; remote debugging only in test builds on 127.0.0.1 | SEC-003, TST-003 |
| Renderer hang/crash DoS [D] | Crash page, hung-page dialog, other tabs unaffected | SES-004, SES-006 |

### B2 — `veyra://` UI bridge
| Threat | Mitigations | Req IDs |
|---|---|---|
| Web page or extension calls the bridge (`cefQuery`) [E] | Browser process checks frame origin is the expected `veyra://` page, main-frame, correct browser/view identity; non-`veyra://` origins rejected and logged. As built (audited 2026-11-25): the renderer adds `window.cefQuery` only to main frames on `veyra://ui/` or a known internal page; the browser accepts the sidebar's main frame on `veyra://ui/` (full access) and a tab's main frame on a known internal page (per-feature `AllowCommandFromPage` lists, overlay-only pages refused in tabs); the palette and profile picker answer only their own page; extension popups and adopted stray browsers have no message router at all. `tests/security/scheme_isolation_e2e.ps1` checks that a web page has no `cefQuery`. Feature events (`events.subscribe`) reach a tab page only for its own features (`PageEventDeliveryFor`, 2026-12-12 audit S1; before, every page got every event, e.g. the sync recovery key during sign-up), and the sync flow secrets only Settings and a normal window's sidebar (S2); tab pages cannot open `devtools:` or the Vault file viewer (S4) | ARC-005, SEC-006, EXT-007 |
| XSS in UI via page-derived strings (tab titles, URLs, favicons, AI output) [E] | Strict CSP (no inline/eval/remote), text-only rendering of page-derived data, sanitized Markdown | SEC-007, AI-045 |
| Over-privileged page (e.g., history page reading secrets) [I] | Per-page capability scoping; secrets never exposed to any UI page in plaintext except explicit, OS-re-auth flows | ARC-005, ARC-022, PWD-003 |
| Bridge message parser bugs [E/D] | Versioned typed schema, size limits, fuzz target (2026-12-12: randomized robustness test of the parsers of untrusted input, `tests/unit/parser_robustness_test.cc`, also under AddressSanitizer) | ARC-005, SEC-009, SEC-040 |
| `veyra://` content loaded from network or tampered resources [T] | Scheme registered standard + secure (not display-isolated: the error pages are reached by `location.replace()` from Chromium's error document, which display isolation refuses). Since 2026-11-25 a tab's `veyra://` subresource requests whose initiator is not a `veyra://` origin are cancelled (`BlockForeignInternalLoad`); before, any web page could load `veyra://` stylesheets and scripts and so detect Veyra and its build (`tests/security/scheme_isolation_e2e.ps1`); resources bundled in app only; served with CSP, `nosniff`, `no-store`, exact MIME types, no traversal (`IsSafeRelativePath`, `InternalPageFile`) | ARC-004, SEC-008 |
| Navigation of web content to `veyra://` URLs / framing internal pages [E/S] | Block web→`veyra://` navigation and framing (tabs: `OnBeforeBrowse` allows only Veyra-initiated main-frame loads; extension popups refuse every `veyra://` navigation since 2026-11-25; subresources: see the row above); `frame-ancestors` CSP | SEC-006, SEC-007 |
| UI renderer shares process with web content [E] | Internal UI in its own process; verified in Phase 1 (ADR-0001 check #11) | ARC-003 |

### B3 — Extensions
| Threat | Mitigations | Req IDs |
|---|---|---|
| Malicious/compromised extension steals data [I] | MV3 permission model, site access controls, install/permission-increase warnings | EXT-002, EXT-004 |
| Extension reaches Veyra internals (bridge, `veyra://`, sync/AI keys) [E] | No extra privileges; internal pages not scriptable by extensions | EXT-007, SEC-006 |
| Extension in private windows [I] | Disabled unless individually allowed | INC-004 |
| Extension update hijack [T] | Updates from original source via Chromium mechanisms | EXT-006 |

### B4 — Visual UI integrity (spoofing)
| Threat | Mitigations | Req IDs |
|---|---|---|
| Content draws over / impersonates browser UI [S] | Chrome UI is a separate surface; content can't draw outside its view | ARC-003 |
| URL spoofing, IDN homographs [S] | Registrable domain emphasized, IDN spoof checker, elision rules | OMN-008, SEC-026 |
| Full-screen / popup spoofing [S] | "Press Esc" notice, popups show read-only origin | WIN-005, WIN-008, SEC-026 |
| Fake permission or JS dialogs [S] | Omnibox-anchored prompts showing origin; tab-modal dialogs with origin | PERM-002, UI-032 |
| Private window disguised as normal [S] | Non-overridable private tint | INC-003, THM-010 |

### B5 — Secrets at rest / OS integration
| Threat | Mitigations | Req IDs |
|---|---|---|
| Secrets read from disk by malware or on stolen device [I] | OS keystore only; never in plaintext files/SQLite/logs/dumps | ARC-022, AI-006 |
| Stolen device reveals passwords [I] | Built-in manager (2026-11-26, `app/features/passwords/`): passwords, notes and previous passwords sealed in `passwords.db` with XChaCha20-Poly1305 under a per-profile 32-byte vault key kept in the OS keystore (Windows: DPAPI, current user; macOS: Keychain); AAD binds entry ID, field, origin and username, so edited clear columns or moved ciphertext do not decrypt; a key check marks a copied profile "locked" instead of creating a new key. Revealing, copying, editing and exporting ask the OS to confirm the user (Windows Hello when set up for the user, else the Windows credential prompt verified with LogonUser; a cancelled Hello prompt or exhausted Hello tries is final, `core/reauth_policy.h`; macOS LocalAuthentication; 60 s grace); copied passwords leave Windows clipboard history/cloud clipboard and are cleared after 30 s. A thief who is logged in as the user (or knows the Windows password) can unseal the vault, like Chrome's: disk encryption recommended; remote device revocation | PWD-003, SYNC-027, ARC-022 |
| A web page obtains saved passwords of another site, or triggers a fill [I/S] | Renderer-side watch installed before page scripts with captured DOM originals and native listeners (page code cannot call or observe it); click, key and submit events count only when trusted (`isTrusted`, unforgeable), so a page cannot make the watch report by dispatching events; nothing saved is sent to a renderer until the user picks one login in Veyra's sidebar; the fill goes to the one frame whose login field was focused (fields inside that frame's open shadow roots included, never another frame); the browser re-checks the frame's committed origin at fill time (exact / same-site rules on the pinned Public Suffix List with private suffixes, so `alice.github.io` never gets `bob.github.io`'s login; never https into http, never a cross-site frame, `origin_match.h`); capture origins come from `CefFrame::GetURL`, never from page data; private tabs never captured | PWD-002, SEC-006 |
| Downloaded files lose origin marking [E] | MOTW / quarantine, dangerous-file warnings | DL-003, DL-004, SEC-025 |

### B6 — Network services
| Threat | Mitigations | Req IDs |
|---|---|---|
| MITM / downgrade on web traffic [T/I] | Chromium verifier, CT, HSTS preload, no auto-accept of cert errors, HTTPS-First | SEC-004, SEC-005, SEC-020, SEC-021 |
| DNS spoofing / on-path DNS observation [T/I] | Secure DNS (Chromium DoH): automatic upgrade by default, "secure" with a chosen provider in Settings (implemented 2026-11-22, Win; `app/features/privacy/`) | SEC-022 |
| Separate TLS stack with weaker validation [T] | All Veyra HTTP through Chromium network stack | ARC-007, AI-047 |
| **Compromised sync server** reads data [I] | E2EE XChaCha20-Poly1305 with per-collection keys from the ARK; keyed-BLAKE2b record IDs; padding to size buckets; the server holds no key (only the recovery-key-wrapped ARK, 160-bit generated recovery key so offline guessing is infeasible, and since round 11 the password-wrapped ARK of accounts with a username, which a compromised server can attack by offline guessing: R19). What it **does** see is listed in `docs/SYNC_PROTOCOL.md` §14 (R17). Server implemented 2026-11-26; SIM-004-style test `TestPairingAndEncryptedRecords` scans the database files for plaintext markers | SYNC-020, SYNC-022, SYNC-024, SYNC-013, SRV-010 |
| Compromised server tampers/swaps/replays records [T] | AEAD bound to (collection, record ID, version, key epoch); deleted flag inside the ciphertext (a forged delete or undelete fails); idempotent op IDs; integration tests cover version replay and flag flips | SYNC-023, SYNC-007 |
| Server rollback / withholding [T/D] | Highest-sequence and per-record version tracking in the client, warning; a restored backup looks like this and is explained in the README | SYNC-028 |
| Rogue device enrollment [S] | Sign-in with username + password (round 11): the server stores only the Ed25519 public key derived from the password (Argon2id), a sign-in signs a single-use 60 s challenge bound to the new device's keys, wrong password and unknown username give the same 401 after the same work, 10 failures / 15 min per username and 30 per address; a password change needs a signature by the current password key or the recovery key, so a stolen bearer token cannot take over the account; setup token (single use, 24 h, admin CLI only) for accounts without username; pairing with commitment + 6-digit SAS so a relaying server cannot substitute keys (≤ 10⁻⁶ per attempt), ARK boxed to the joiner and authenticated by the initiator's ephemeral key; recovery enrollment needs a signature by the recovery-derived key; device certificates (ARK-keyed MAC) let clients flag devices the server added on its own and keep them out of key rotation | SYNC-025, SYNC-026, SRV-007 |
| Server reachable from internet, brute force [E/D] | Bound to the Tailscale address only (LAN and localhost refuse, checked 2026-11-26); per-device and per-address rate limits, auth lockout 2 s … 15 min after 5 failures, pairing-code guessing limited to 10 / 10 min per address and 50 in total (codes live 10 min, single use) | SRV-003, SRV-013 |
| Stolen access token [S] | 1-hour bearer tokens stored hashed; only inside WireGuard (HTTP in the tailnet until D1); revocation is checked on every request; changing the password and deleting the account need a password- or recovery-key signature in addition to the token | SYNC-026, SYNC-027 |
| Server logs or backups leak data [I] | Logs: route, status, duration, bytes only (no addresses, IDs, usernames, tokens, codes); backups hold the same ciphertext as the database, on the server's own disk (0700, uid 65532) | SRV-006, SRV-014 |
| **Malicious update** [E] | Ed25519-signed manifests and packages independent of TLS (code signing deferred), rollback | UPD-002, UPD-004, UPD-010 |
| Update feed unavailable / freeze attack (old manifest replayed) [D/T] | Quiet retry; manifest should carry version + timestamp, reject downgrade (to specify in ADR-0004) | UPD-001, UPD-005 |
| Data leakage to AI providers [I] | Nothing sent without user submit; context chips; sensitive-site exclusions; no form/password fields; local-only mode | AI-040, AI-012, AI-042, AI-043, AI-046 |
| Telemetry / unexpected outbound traffic [I] | No telemetry; endpoint register; idle-traffic privacy test | PRIV-001..PRIV-004 |
| Filter-list poisoning [T] | Lists are data parsed by hardened engine; last-good fallback; no code execution | SEC-008, SHLD-003 |

### B6a — Veyra Vault and Stash (planned 2026-11-27, `docs/VAULT_SPEC.md`, ADR-0013; nothing implemented yet)
| Threat | Mitigations (designed) | Req IDs |
|---|---|---|
| Compromised server or stolen disk/backup reads files [I] | E2E: per-content random file keys, XChaCha20-Poly1305 per 4 MiB chunk; names, tags, notes, links, thumbnails sealed in metas under keyring generation keys; the keyring sealed by an ARK-derived key (VAULT_SPEC §4). The server sees tree shape, padded sizes, times, writer devices and name equality within a folder (§14, R21) | VLT-002, STH-008 |
| Server tampers with, reorders, truncates or swaps content [T] | AEAD binds (content ID, chunk index, chunk count, plaintext size); metas bind (account, node, parent, version, folder flag); manifest and whole-file hash checked after downloads; mismatches hide the item and are reported, never "repaired" | VLT-004, VLT-005 |
| Server rolls back or withholds Vault data [T/D] | Highest seq and per-node version tracked by clients ("Server presented older data"), as SYNC-028 | VLT-017 |
| A malicious file in the Vault attacks the browser UI [E] | Files open only on the separate `veyra://vault-file` origin with no bridge, an inert allow-list of types (HTML/XML/JS served as text/plain), `CSP: sandbox; default-src 'none'`, `nosniff`; only Veyra navigates there; subresource loads only from `veyra://vault` and the sidebar | VLT-015 |
| A web page reads or plants Vault/Stash data [I/T] | Web content cannot navigate to or load `veyra://` URLs (existing rules); bridge commands only from `veyra://vault`, the sidebar and settings, per-command allow-lists; bytes are taken from the browser's own drag/clipboard/picker data, not from page-supplied paths | VLT-024, STH-004 |
| Downloaded file is partial or wrong [T] | Temp file, every chunk and the whole-file hash verified, then renamed; Mark-of-the-Web on Windows | VLT-005 |
| Removed device keeps reading [I] | Revoked tokens stop all access at once; a key rotation adds a keyring generation the removed device cannot open, so new data is closed to it; older files stay readable to it only with the server's help (same as Sync) | VLT-019 |
| Disk fills and breaks other services on the mini PC [D] | Free-space reserve (default 50 GB), uploads refused before they start, preallocated staging files, per-account quota | VLT-044 |
| Stash items outlive their lifetime [I] | The server deletes expired items and their files every minute, independent of clients | STH-002 |

### B7 — Local filesystem
| Threat | Mitigations | Req IDs |
|---|---|---|
| Malicious import files (bookmark HTML, themes JSON, CSV) [E/T] | Hardened parsers, fuzz targets, schema validation | SEC-040, THM-006 |
| Private browsing leaves traces [I] | In-memory request context; profile-diff test | INC-001, INC-002 |
| Logs/dumps leak URLs or secrets [I] | No URLs/content/secrets at default log level (`diagnostics::RedactUrl`, tab ids instead of titles; `--veyra-log-urls` in test builds only); crash dumps stay local in `<user data root>/Crashpad` (no upload URL); redacted export not built yet. See R14 | REL-007, ARC-022, SES-010 |
| Data corruption / loss [T/D] | WAL, atomic writes, daily `quick_check` + verified local backups (keep 7), damaged files moved to `Backups/Damaged` and replaced by the newest good backup, disk-full writes rolled back and retried (docs/DIAGNOSTICS.md) | ARC-020, SES-002, REL-001..REL-005, REL-009 |
| Backups keep deleted browsing data [I] | `Backups/` lives inside the profile (same protection as the databases); deleting history deletes every history backup and damaged copy; private windows write no databases, so nothing private is ever copied | REL-003, HIS-003, INC-001 |
| Crash upload turned on from outside [I] | `crash_reporter.cfg` has no `ServerURL`; Veyra has no upload code. Crashpad reads `CEF_CRASH_REPORTER_SERVER_URL` / `CHROME_CRASHPAD_SERVER_URL` from the environment before Veyra code runs; the installed launcher removes them (2026-11-25), a directly started `veyra.exe` does not (R14) | SES-010, PRIV-001 |

### B8 — Prompt injection (page content → AI)
| Threat | Mitigations | Req IDs |
|---|---|---|
| Page instructs the model to exfiltrate other tabs' data or mislead [I/T] | Content labelled untrusted; assistant cannot act (no clicks/typing/navigation); links show real destinations; no auto-loading of remote images in answers (prevents exfil via image URLs) | AI-044, AI-045 |
| Private or sensitive tabs pulled into context [I] | Private tabs excluded; sensitive-site list; explicit chips | AI-041, AI-042, AI-012 |

### B9 — Supply chain
| Threat | Mitigations | Req IDs |
|---|---|---|
| Tampered CEF download [T] | Pinned version + SHA-256 | BLD-004 |
| Tampered or mis-configured local CEF build (`-DVEYRA_CEF_ROOT`, ADR-0006) [T/E] | Pinned by `cmake/cef_local_build.cmake` (2026-11-25, audit F1): SHA-256 of every file under `Release/` and `Resources/`, a digest of the build-time sources, the recorded GN args (rules: official, non-debug, no DCHECKs, codecs on), checked at every configure; release presets take it only from an explicit `-DVEYRA_CEF_ROOT`; configure prints the engine used (R15) | BLD-004, BLD-010 |
| Compromised dependency [T/E] | Pinned versions with hashes, minimal deps, license check, SBOM, vuln monitoring | BLD-005, SEC-041, SEC-044 |
| Remote code in UI bundle [E] | No runtime CDN; bundled resources only | BLD-011, ARC-004 |
| Compromised CI action [T] | Actions pinned by commit SHA (see NETWORK_ENDPOINTS B9) | TST-002 |
| Lagging Chromium security fixes [E] | 7-day / 72-hour update SLA | SEC-043 |

## 5. Open risks (accepted or unresolved)

| # | Risk | Status | Notes |
|---|---|---|---|
| R1 | **No code signing** (unsigned Windows, ad-hoc macOS): users can't distinguish genuine first install from a tampered one via OS signature; SmartScreen/Gatekeeper warnings normalise click-through | Accepted (Q-05) until before Phase 7 | First install must come from the developer's own build; updates protected by Ed25519 |
| R2 | Ed25519 update key compromise = arbitrary code on all devices | Open | Key storage/rotation procedure to be defined in ADR-0004 / release pipeline |
| R3 | WebUI chrome enlarges attack surface (B2) vs native Views | Open — depends on ADR-0001 | Bridge fuzzing and capability scoping mandatory if WebUI |
| R4 | Chrome-style CEF brings Chrome background services that may contact Google | Open — Phase 1 capture (ADR-0002 #13) | PRIV-003 test closes this continuously |
| R5 | Security-update SLA (SEC-043) vs. custom codec source builds (ADR-0006) and off-tailnet devices | Open | Since 2026-11-25 the Windows build uses the local CEF build (about 24 h for a first build, incremental builds faster). Fallback: the prebuilt CEF stays the default of `cmake/FetchCEF.cmake`, so a security build without codecs can always be made by leaving `VEYRA_CEF_ROOT` unset; when to do that is still to be decided |
| R6 | Credentials: password-manager extensions (v1.0 strategy) and, since 2026-11-26, Veyra's built-in manager (PWD-002..006) hold the most sensitive data | Accepted / mitigated | Extensions: Chromium extension isolation, EXT-007. Built-in: vault sealed under a keystore key (B5 row), fill only after a user pick in Veyra's UI with browser-side origin checks, OS re-auth for reveal/copy/edit/export, Chromium's own manager switched off (`credentials_enable_service`, leak check off) so no second copy lands in "Login Data". Left: a compromised renderer of a site can read what the user fills into that site (inherent); the Public Suffix List is a pinned copy (a suffix added upstream after it is treated as one site until the next update); the Windows Hello and password prompts have not been tried by a person yet; the macOS re-auth is not built yet |
| R7 | macOS ad-hoc signing may limit Keychain access-group behaviour and entitlements (passkeys) | Open — verify Phase 1/2 | KNOWN_GAPS #8 |
| R8 | Tailscale certificate trust and MagicDNS validated through Chromium's verifier | Open — Phase 3 | ADR-0003 consequences. 2026-11-26: the tailnet has HTTPS certificates disabled, so the sync server runs plain HTTP inside WireGuard (ADR-0003 D1, owner decision); enabling them publishes the tailnet host name in Certificate Transparency logs |
| R9 | Sync metadata visible to the server (and to anyone with its disk or backups) | Accepted (mitigated by padding SYNC-013) | Exactly (SYNC_PROTOCOL §14): account and device IDs; device names and platforms as typed; public keys and certificates; enrollment method; created / last-seen (minute) / revoked times; collection names = data types in use; per collection record count, bytes, head and purge sequence; per record keyed-hash ID, version, sequence, deleted flag, padded size, modification time, expiry; applied op IDs (30 days); key bundle (wrapped ARK, Argon2id salt and limits, key check, recovery public key). Since round 11 (2026-11-26) also: the **username** of accounts created by registration (chosen by the user, may identify them; also kept in memory as a rate-limit key, never logged), the login slot (password-wrapped ARK, its salt and limits, the login public key), the vault-wrapped vault key, and per-profile collection names `<type>_<sync id>`, which show how many synced profiles an account has (not their names). Activity timing can be inferred from sequence growth. Device names in clear: decision D5 |
| R10 | Requirements reference "Section 20.5" for AI untrusted-content handling; the actual section is 20.4 | Doc issue | Reported, not fixed here |
| R11 | Web content asks the OS to launch an app through an external protocol (`search-ms:`, `ms-msdt:` style abuse, drive-by `zoommtg:` spam) [E/S] | Mitigated (2026-11-22, Win) | `app/features/privacy/` (SEC-024): abused / internal / file schemes never launched; other schemes only after Chromium's "Open <app>?" dialog (gesture and flood checks); `mailto:`/`news:`/`snews:` (silent in Chromium) behind Veyra's own confirmation with a strict URL character check. Chromium's dialog inside Veyra's tabs is not verified yet (the e2e test never launches) |
| R12 | Cookie rules ("allow third-party cookies on <site>") are written straight into Chromium's `profile.content_settings.exceptions.cookies` pref: a Chromium change of that format would silently drop them [T] | Accepted, tested | The e2e test (`tests/privacy/privacy_e2e.ps1`) proves the rule takes effect and survives a restart; re-run on every CEF upgrade. Rules also apply in private windows (Chromium inherits cookie exceptions into incognito) |
| R13 | Site settings / site data commands reach the normal profile's cookies and permissions [I] | Mitigated | `privacy.*` site commands refuse callers in private windows (403) and every page but `veyra://settings`; cookie values never leave the browser process (names and metadata only) |
| R14 | Local crash dumps (minidumps) hold process memory: page content, possibly secrets in memory at crash time; an environment variable set by whoever starts Veyra (`CEF_CRASH_REPORTER_SERVER_URL`, `CHROME_CRASHPAD_SERVER_URL`) would make Crashpad upload them [I] | Accepted / open | Dumps never leave the machine on their own (no URL in `crash_reporter.cfg`, max 50 MB / 30 days). Setting a user's environment already implies local compromise; since 2026-11-25 an installed copy's launcher removes both variables before it starts the browser (`app/launcher/launcher_win.cc`); a `veyra.exe` started directly still inherits them. Chromium's own log lines are not filtered by Veyra |
| R15 | The Windows build runs on a **locally built CEF** (ADR-0006). Before 2026-11-25 `cmake/FetchCEF.cmake` checked only the version string in `include/cef_version.h`, and the `VEYRA_CEF_ROOT` environment variable silently switched the engine of any build [T/E] | Mitigated (2026-11-25, audit F1) | The distribution must match the committed pin `cmake/cef_local_build.cmake` (rules in `cmake/CefLocalPin.cmake`): SHA-256 of all 235 files under `Release/` and `Resources/` (`libcef.dll`, `chrome_elf.dll`, `icudtl.dat`, ...; changed, missing or extra files fail), one digest over `include/`, `libcef_dll/`, `cmake/`, `tests/gtest/`, and the recorded `args.gn` text (must keep `is_official_build`, `is_debug=false`, `proprietary_codecs`, `ffmpeg_branding="Chrome"`; no `dcheck_always_on`/ASan/UBSan; an `args.gn` next to the distribution must match it). `tools/pin_local_cef.ps1` updates the pin after a rebuild (refuses args newer than the build and a distribution whose libcef/chrome_elf differ from the build folder). The environment variable counts only for test-hook presets; `win-x64-release` needs `-DVEYRA_CEF_ROOT`; configure prints the engine, its source and the libcef SHA-256. Left: the pin proves what was built, not that the build machine or checkout were clean (git commits, B10); GN args checked by hand once (audit F12) |
| R16 | Self-tests and test helpers were compiled into release builds and ran on a command-line switch: the loopback fixture HTTP server (`--veyra-test-fixtures`, `--veyra-self-test`, ...), synthetic page clicks of the sidebar test (`PostPressForTest`), `--veyra-download-dir`, `--veyra-log-urls`, `--veyra-alloy-tabs` [E/I] | Fixed (2026-11-25, audit F7) | `*_selftest.cc`, `test_fixtures.cc`, `page_test_*` are built only with `VEYRA_TEST_HOOKS` (dev/debug presets; release presets cannot enable it, `scan_forbidden_switches.ps1`), and every test switch and test hook in shared code (synthetic clicks `WindowFrame::*ForTest`, the basics test hooks, download folder, URL logging, Alloy tabs, test registry roots, Shields test site, update test switches under `VEYRA_UPDATE_TEST_HOOKS`) is inside `#if`. `tests/security/check_test_code.ps1` checks the sources and that a release `veyra.dll` contains none of the test switch names (CI, release script). Kept in release builds: `--veyra-user-data-dir`, `--veyra-profile`, `--veyra-create-profile`, `--veyra-private-window`, `--veyra-new-window`, `--veyra-start-url(s)`, `--veyra-perf-markers`, update feed/channel, the installer options of the launcher |
| R17 | Compromised mini PC (any of the ~20 other services there) reaches the sync data [I/T/D] | Accepted | It gets ciphertext + R9 metadata and can delete or roll back data (clients warn, devices still hold their copies); it cannot decrypt or forge records without a device's ARK. The container is non-root, read-only, no capabilities, and owns its data directory (0700) |
| R18 | All 30 backups live on the same disk as the database [D] | Open — owner decision D6 | A disk failure loses the server copy; every device still has its local data and re-uploads after "Reset sync" |
| R19 | Offline guessing of an account password by whoever has the sync database or a backup (compromised mini PC, R17) [I] | Accepted (round 11, 2026-11-26) | Each guess costs one Argon2id derivation (256 MiB, 3 passes) and is checked against the stored login public key; a found password unwraps the ARK, so all synced data of that account (bookmarks, history, tabs, settings; passwords too, since the vault key is wrapped by the ARK) can be decrypted. Mitigations: client password rules (≥ 10 characters, strength estimate, common-password list, not the username), Argon2id moderate limits (can be raised per account), server reachable only in the tailnet, backups on the server's own disk (0700). The 160-bit recovery key is not guessable. Online guessing: 10 per 15 min per username (SYNC_PROTOCOL §7.5) |
| R20 | Account-level denial of service and username discovery inside the tailnet [D/I] | Accepted (round 11) | Anyone on the tailnet can lock password sign-in and recovery by username for a username for 15 minutes (10 wrong attempts; enrolled devices, pairing and recovery by account ID from the recovery kit keep working) and can learn whether a username exists by trying to register it (409 `username_taken`, 10 registrations per hour per address). Sign-in and recovery do not reveal existence (fake salts, uniform `login_failed`). Registration can be set to `token` or `closed` (ADR-0003 D9) |
| R21 | Vault metadata visible to the server (planned feature, VAULT_SPEC §14) [I] | Accepted in design (2026-11-27, owner to confirm) | The server sees the tree shape (items per folder, depth), folder vs has-content, content sizes padded to 64 KiB, chunk counts, times of every change, which device wrote, version counts, Stash lifetime and activity, and (through name tags) whether two names in one folder are equal. Not: contents, names, types, tags, notes, links, thumbnails |
| R22 | Vault files have a single copy on the server disk (devices hold only what they cached or downloaded) [D] | Open — owner decision D-2 (VAULT_SPEC §17) | Only `vault.db` gets daily snapshots on the same disk; contents are immutable, so an incremental off-disk copy (restic to a second disk) is cheap once set up. Until then a disk failure loses Vault files |

## 6. Review checklist (for SEC-042 PRs)

- Which boundary does the change touch? Which threats above apply?
- Are new messages validated (type, size, range, origin, profile) and fuzzed?
- Any new outbound request → `docs/NETWORK_ENDPOINTS.md` + privacy-test allow-list.
- Any new secret → OS keystore only; not in logs/dumps.
- Any new switch/flag → not in the SEC-003 denylist.
