# Known Gaps vs. Google Chrome

Veyra uses Chromium via CEF but is **not** Chrome. Some Chrome features depend on Google services, licences or entitlements Veyra does not have or deliberately disables (requirements 0.6 rule 2, Section 16.1, Section 29). This file lists them honestly so that fallback to another browser during the 30-day validation (SC-1) is only for documented reasons.

Status of every gap below: **expected** (nothing is implemented yet, CEF `158.0.3+g8c29be2+chromium-158.0.8127.18`). Verify each against the real build and update the "Verified" column.

| # | Gap | Why | Impact | Workaround / plan | Related IDs | Verified |
|---|---|---|---|---|---|---|
| 1 | **DRM streaming (Widevine + VMP)** — Netflix, Disney+, Prime Video, Spotify web at high quality | Widevine CDM needs Google licence (LIC-004); desktop services additionally require **VMP signing**, generally unavailable to individual developers | Protected video fails or plays at low resolution / not at all | One-click **"Open in…"** another installed browser for DRM sites (MED-004). Status expected **Blocked/Experimental**. Investigate VMP options periodically (Phase 8+) | MED-004, LIC-004, PRIV-004 (Widevine component), SC-1 | — |
| 2 | **Web Push (Push API via FCM)** | Chromium's push delivery uses Google Firebase Cloud Messaging with Google-issued keys; Veyra has none and disables Google services (PRIV-004) | Sites cannot send push notifications while closed (web apps such as chat, email, calendars). Notifications from **open** tabs (Notifications API) still work via OS centres | Keep important web apps pinned/open; use native desktop apps for critical notifications. No plan to proxy FCM | PRIV-004, UI-030, OSW-006, OSM-006 | — |
| 3 | **Web Speech API recognition** (`SpeechRecognition`) | Chrome sends audio to Google speech servers with Google keys | Voice input on sites (voice search, dictation in web apps) fails | OS dictation (Windows Voice Typing Win+H, macOS Dictation) into text fields. Speech **synthesis** (OS voices) is unaffected | PRIV-004, PG-011 | — |
| 4 | **Built-in Google Translate** (Chrome's translate bar) | Disabled and replaced by Veyra Translation (PRIV-004) | No Chrome translate infobar | Veyra Translation (local Bergamot, LLM, optional cloud — Section 21, Phase 5). Until then, the **Google Translate extension** (must-have, EXT-005), which contacts Google itself as a third-party extension | TRN-001..TRN-011, EXT-005, AI-025 | — |
| 5 | **Manifest V2 extensions** (full uBlock Origin, legacy MV2-only extensions) | MV2 removed upstream in Chromium | Full uBO and other MV2 extensions cannot be installed | Built-in **Shields** (Section 16.3) replaces uBO; uBlock Origin Lite (MV3) as secondary option. **Shields v1 is implemented** (Brave's adblock-rust, ADR-0005; `docs/bridge/shields.md`): network blocking with uBO/ABP syntax, redirect resources, hostname-specific and generic (non class/id) cosmetic filtering, per-site toggle and levels, custom allow/blocklists, daily list updates. Still missing vs. full uBO (v1 gaps): scriptlet injection (`##+js`, SHLD-006), procedural cosmetic filters (`:has-text`, `:style`, ...), generic class/id hide rules (`##.ad` without a hostname, ~15k EasyList rules), `$removeparam` and `$csp` network options, element picker and custom rules editor (SHLD-007), cosmetic filters are injected into the page's main world (no isolated world in CEF), service-worker requests without a tab are not filtered, user-added list URLs (SHLD-002), sync of exceptions (SHLD-010) | EXT-008, EXT-001, SHLD-001..SHLD-011 | Shields v1 (Win, 2026-11-22) |
| 6 | **Proprietary codecs** (H.264, AAC, MP3, MP4; HEVC) until **Phase 6** | Prebuilt CEF distributions exclude them; enabling requires a custom source build (`proprietary_codecs=true ffmpeg_branding=Chrome`) | Some video sites, MP4 files, certain WebRTC/H.264 calls and audio formats fail or fall back. Open codecs (VP8/VP9/AV1/Opus/Vorbis/FLAC) work | Most major sites serve VP9/AV1/Opus; open problem sites in another browser; custom CEF build in Phase 6 (ADR-0006). Ambient player local music is unaffected (OS decoders, AMB-005) | MED-002, MED-003, ADR-0006, BLD-010, LIC-003 | — |
| 7 | **Google Cast / Media Router** | Uses Google services; disabled (PRIV-004) | No "Cast tab" / casting to Chromecast; sites' cast buttons do nothing | Use the OS/device's own casting (e.g., native apps, AirPlay from macOS for screen mirroring). Revisit at P3 | PRIV-004 | — |
| 8 | **macOS platform passkeys / iCloud Keychain** | Platform authenticator access for browsers requires Apple entitlements (browser passkey entitlement) not available to an ad-hoc-signed app | Passkeys stored in iCloud Keychain may not be usable on macOS; hardware security keys and Windows Hello should work | Use hardware security keys, or passkeys stored in a password-manager extension (Bitwarden/1Password, PWD-010). Status **Experimental** until verified | PWD-007, PWD-010, OSM-009, UPD-010 | — |

## Other Google-dependent behaviour (smaller gaps)

| Item | Veyra policy | Impact | Related IDs |
|---|---|---|---|
| Chrome Sync / Google account sign-in to the browser | Non-goal (Section 2.5) | Use Veyra Sync; signing into Google **websites** works normally | SYNC-*, Section 2.5 |
| Spell-check dictionary download | Replaced by OS spell checker | Suggestions come from OS dictionaries | CTX-002, PRIV-004 |
| Autofill server predictions, password leak check | Disabled | Less accurate field classification; no Google leak alerts (HIBP optional, P2) | PRIV-004, PWD-006 |
| Safe Browsing | Optional, own API key, local-list mode only | Off when no key configured | SAFE-001..SAFE-003, ADR-0008 |
| Component updater (non-security components) | Disabled except CRLSet (and Widevine if enabled) | Some components (e.g., on-device models Chrome downloads) absent | PRIV-004 |
| Code signing | Unsigned (Win) / ad-hoc (Mac) for now | SmartScreen/Gatekeeper warnings on first launch; some OS features keyed to signed identity may be affected | UPD-010, OSM-009 |

## Privacy and security UI (vs. Chrome's own UI, which Veyra hides)

Chromium's protections run unchanged (verified by `tests/privacy/privacy_e2e.ps1`), but some of Chrome's UI around
them lives in the hidden Chrome toolbar / omnibox:

| Item | Status in Veyra | Impact | Related IDs |
|---|---|---|---|
| Blocked pop-up indicator (omnibox icon with "always allow") | Missing: Chromium blocks the pop-up silently | Allow a site in Settings → Privacy and security → All sites → site → "Pop-ups and redirects"; the indicator belongs in Veyra's address bar (bridge has no "pop-up blocked" event yet) | SEC-023 |
| Allowed pop-ups keep their opener | Veyra opens allowed pop-ups as tabs without an opener (`OnBeforePopup`), so `window.open` returns `null` and OAuth-style pop-ups that talk to their opener do not work | Phase 1 limitation of the window code | SEC-023, WIN-* |
| Cookie / site data viewer grouping | Grouped by cookie host (`a.example.com` and `example.com` are separate rows), no public-suffix list outside Chromium; sites that store only local storage / IndexedDB (no cookies, no exceptions) are not listed | Delete those from the site's own page (`veyra://settings/site/<origin>`) or with Clear data | PERM-007 |
| Site data in private windows | Site settings and the viewer refuse private windows (normal profile data); there is no viewer for the private session's own cookies | Close the private windows to drop everything | PERM-007, INC-001 |
| External app dialog | Chromium's own "Open <app>?" dialog is used for custom schemes; not yet seen in a Veyra tab (the automated test never launches anything); mailto/news use a plain native Yes/No box (Windows only; blocked on macOS until a native dialog exists) | Unverified UI | SEC-024 |

## Maintenance

- Add a row when a new gap is found (including extension-specific gaps — those go in `docs/EXTENSIONS_COMPAT.md`, EXT-005).
- Release notes list known gaps per version (UPD-007).
- A gap is closed only after verification on both platforms; then move it to a "Resolved" section with the version.
