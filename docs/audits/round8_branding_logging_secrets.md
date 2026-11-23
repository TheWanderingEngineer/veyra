# Round 8 audit: branding, logging, secrets (LIC-002, REL-007, ARC-022)

Date: 2026-11-23. Build: `win-x64-dev` (CEF `158.0.3+g8c29be2+chromium-158.0.8127.18`), Windows 11 x64. macOS was
not compiled. Every run used a fresh `--veyra-user-data-dir` under `%TEMP%`.

Status words: **fixed** (changed in this round), **documented** (cannot be fixed in Veyra's code; written down in
`docs/KNOWN_GAPS.md` or `docs/DIAGNOSTICS.md`), **not an issue** (checked, nothing to change).

## How it was checked

- Source: every `LOG(...)`, `VLOG`, `PLOG`, `Log(...)` and logger callback in `app/` and `app/launcher/`; every
  "Chrome"/"Chromium"/"Google" string in `app/`, `ui/src/`, `resources/`, CMake and the macOS bundle files.
- Binaries: version resources of `veyra.exe`, `veyra_launcher.exe` and the CEF files (PowerShell `VersionInfo`).
- Locale strings: a small `.pak` (v5) reader over `Resources/locales/en-US.pak` (602 strings with "Chromium", 431
  with "Chrome").
- Running build: a CDP probe (`--veyra-test-remote-debugging-port`, test builds only) that navigated a tab to 35
  `chrome://` pages, read their visible text including shadow DOM, and listed the window titles of the launched
  process tree.
- Logs: `tests/privacy/selftest_offline.ps1` now gives the self-test and the private test a unique token in page
  URLs and cookies and fails if a `veyra_debug*.log` contains it.
- Secrets: a kept self-test profile was opened read-only (Python `sqlite3` on a copy) to check the `Cookies`
  table and `Local State` `os_crypt` (no values printed).

## LIC-002: branding

| # | Finding | Where | Status |
|---|---|---|---|
| B1 | `veyra.exe` is CEF's `bootstrap.exe`; its version resource said "CEF Bootstrap Application" (Task Manager's process name, Explorer's Details tab, Windows error dialogs). `veyra_launcher.exe` (installed as `veyra.exe`, also the setup program) had no version resource | `app/CMakeLists.txt`, `app/launcher/CMakeLists.txt` | **fixed**: `tools/win/set_exe_icon.cc --version-info` writes a Veyra version resource (description and product "Veyra", version from `project(VERSION)`); verified with `(Get-Item veyra.exe).VersionInfo` |
| B2 | `chrome://settings`, `chrome://help`, `chrome://history`, `chrome://bookmarks`, `chrome://downloads`, `chrome://newtab` could be typed and showed Chromium's pages ("About Chromium", "Sign in to Chromium", "Customize Chromium"; 28 "Chromium" on the settings page) | `app/core/url_input.cc`, `app/core/veyra_window.cc` (`OnBeforeBrowse`) | **fixed**: `VeyraPageForChromeUrl` sends them to `veyra://settings/` (`#about` for help), `veyra://history/`, `veyra://bookmarks/`, `veyra://downloads/`, `veyra://newtab/`, whether typed or reached any other way; CDP probe confirmed, unit test `UrlInput.ChromePagesWithAVeyraEquivalentOpenVeyrasPage` |
| B3 | macOS `InfoPlist.strings` copyright said "© Chromium Embedded Framework Authors, 2013" | `app/mac/English.lproj/InfoPlist.strings` | **fixed** (not compiled) |
| B4 | Other `chrome://` pages still show Chromium branding: version, extensions ("Chrome Web Store", "Chrome Apps"; Veyra's "Manage extensions" opens it), flags, gpu, crashes, management, policy, system, intro, inspect | CEF locale packs and WebUI | **documented** (KNOWN_GAPS 12): needs a custom CEF build |
| B5 | 602 "Chromium" strings in `locales/en-US.pak`, e.g. IDS_PRODUCT_NAME (id 101), "$1 - Chromium" (475), "Task Manager - Chromium" (938); `chrome_elf.dll` version resource "Chromium" / "The Chromium Authors" | CEF binaries | **documented** (KNOWN_GAPS 12) |
| B6 | Chromium's Task Manager (Shift+Esc) would be titled "Task Manager - Chromium" if its shortcut reaches a tab; unregistered shortcuts fall through to Chromium | `app/core/veyra_window_commands.cc` | **documented**, not verified (tests send no keystrokes) |
| B7 | A built-in component extension named "Gemini in Chrome" (`admccjkmockfdflocgggjfgdacdodkdf`) runs a service worker and is listed in `chrome://system` | CEF 158 component extensions | **fixed** (2026-11-23): its manifest is externally connectable from google.com / gemini.google.com and uses `glicPrivate`; the `ApiGlicPrivate` feature is now disabled (`app/core/veyra_app.cc`), so ComponentLoader does not load it (checked: no service worker target, no CHECK failures) |
| B8 | Window titles: "&lt;page title&gt; - Veyra", "Command palette - Veyra", "Choose a profile - Veyra". Chromium's child render windows are titled "Chrome Legacy Window" (internal, not shown) | `app/core/veyra_window.cc`, CDP probe | **not an issue** |
| B9 | Default Apps registration ("Veyra", "Veyra HTML Document"), AppUserModelID, Jump List tasks, installer messages, crash_reporter.cfg (`ProductName=Veyra`) | `app/services/shell/`, `app/launcher/`, `resources/` | **not an issue** |
| B10 | User agent keeps `Chrome/158.0.0.0` (Chromium default, `CefSettings.user_agent` / `user_agent_product` unset; CEF 158 has no `product_version`); `navigator.userAgentData.brands` = "Not.A/Brand" 24, "Chromium" 158 (read over CDP), no "Google Chrome" | `app/core/settings.cc` | **not an issue**: web compatibility token, used by every Chromium browser; documented in KNOWN_GAPS 12 |
| B11 | Settings → About "Chromium 158 · CEF ..."; Privacy options "(Chromium default)"; credits | `ui/src/pages/settings/` | **not an issue**: engine attribution, not branding (LIC-001) |
| B12 | Web notifications would use Chromium's identity | `chrome_elf.dll` | **documented** already (KNOWN_GAPS 10); Veyra shows no permission UI for them yet |
| B13 | Context menu Google/Chrome items (Lens, Translate, Send to devices, Chrome profiles) | `app/core/page_basics.cc` | **not an issue**: already removed or replaced |

## REL-007: logging

Default: Chromium's logging to `<user data root>/veyra_debug.log`, `LOGSEVERITY_WARNING` (`app/core/settings.cc`),
`--log-severity` changes it per run. Veyra code already used `diagnostics::RedactUrl` for URLs.

| # | Finding | Where | Status |
|---|---|---|---|
| L1 | A database that could not be opened was logged with its full path (`C:\Users\<name>\...`) at ERROR | `app/services/db/db_worker.cc` | **fixed**: file name only |
| L2 | "Cannot create &lt;profile data dir&gt;" with the full path | `app/core/veyra_window.cc` | **fixed** |
| L3 | "Download folder not usable: &lt;path&gt;" | `app/features/downloads/downloads_feature.cc` | **fixed**: "(default)" / "(chosen)" |
| L4 | "update: cannot save &lt;path&gt;\update.state" | `app/features/update/update_client.cc` | **fixed** |
| L5 | "shields: cannot read list &lt;id&gt; (&lt;path&gt;)" | `app/services/shields/shields_service.cc` | **fixed** |
| L6 | Profile names from `--veyra-profile` / `--veyra-create-profile` repeated in warnings | `app/core/veyra_app.cc` | **fixed** |
| L7 | `launcher.log` named the setup program's full path and the install root | `app/launcher/installer_win.cc` | **fixed**: setup file name only, "into this folder" |
| L8 | Rotation: 3 x 16 MB left only 2 MB of the 50 MB budget for the running session | `app/services/diagnostics/log_files.h` | **fixed**: 3 x 12 MB (36 MB), `static_assert` in `tests/unit/diagnostics_log_test.cc` |
| L9 | No automated check that URLs stay out of the log | `tests/privacy/selftest_offline.ps1` | **fixed**: token scan of every `veyra_debug*.log` after the self-test (`--veyra-self-test=<token>`) and private test; passes |
| L10 | URLs at default level: blocked navigations, unexpected tab close, media/permission denials all use `RedactUrl`; tab ids instead of titles; Shields and self-test lines that print URLs only run under their test switches | `app/core/veyra_window*.cc`, `app/features/shields/` | **not an issue** |
| L11 | VLOG(1) lines contain URLs (`CreateBrowser ... url=`, extension popup URL) and profile directories | various | **not an issue**: VLOG is off unless `--v=1` (debugging) |
| L12 | Palette page console warnings are copied to the log ("palette: ...") | `app/core/palette_window.cc` | **not an issue**: Veyra's own UI code; no user data seen; keep an eye on it |
| L13 | Chromium's own WARNING/ERROR lines are not filtered (e.g. "Requested load of chrome://newtab/ for incorrect profile type", JS errors of chrome:// pages with their `chrome://resources` source) | Chromium | **documented** (DIAGNOSTICS.md 4): web pages' console messages are INFO, below the default level; no web URL seen in the token runs |
| L14 | Logs are line-based Chromium format, not JSON ("structured" only by area prefix) | | **documented** (DIAGNOSTICS.md 4) |
| L15 | No "Export diagnostics" (redacted bundle) | | **documented**: not built; STATUS REL-007 note |
| L16 | A single session can grow the log past the budget (a running log cannot be rotated) | | **documented** |

## ARC-022: secrets

| # | Finding | Where | Status |
|---|---|---|---|
| S1 | Update signing: only the public key is in the repository (`resources/update/update_public_key.txt`, `ed25519:` line); the release tool writes the private key only to a path given on its command line, outside the repo; git history contains no `ed25519-secret:` value (only the format in code, docs and a unit test) | `resources/update/`, `tools/release/`, `app/services/update/crypto.cc` | **not an issue** (the private key file is plaintext by design and kept offline, docs/RELEASE.md) |
| S2 | Cookies: Chromium's os_crypt is active. In a test profile the cookie's `value` column was empty and `encrypted_value` started with `v10` (AES-GCM); `Local State` `os_crypt.encrypted_key` starts with `DPAPI` | Chromium | **not an issue** (verified); saved passwords use the same key (not exercised: Veyra has no password UI yet) |
| S3 | No switch weakens os_crypt (`--password-store`, `--use-mock-keychain` absent) | `app/core/veyra_app.cc` | **fixed** (guard): both added to `tests/security/scan_forbidden_switches.ps1` |
| S4 | Veyra's own stores (`prefs.db`, `profiles.db`, history, bookmarks, session, downloads, Shields site settings, `update.state`, `launcher.log`) hold settings and browsing data, no credentials, keys or tokens | `app/features/*`, `app/services/*` | **not an issue** today; any future secret (sync keys, AI API keys) must go to DPAPI / Keychain (ARCHITECTURE.md storage table) |
| S5 | Custom search engine URLs and the custom DNS-over-HTTPS server URL are stored as entered (`prefs.db`, Chromium `Local State`); a user could put an API key or account id into them | `app/features/search/`, `app/features/privacy/` | **not an issue** (user configuration, not a secret Veyra issues); noted for the future "Export diagnostics" redaction |
| S6 | Shields filter lists and their cache: public data | `<user data root>/Shields` | **not an issue** |
| S7 | Logs contain no cookies, tokens or keys (L1-L16); the token run found the cookie name only in `Cookies`, not in logs | | **not an issue** |
| S8 | Crashpad minidumps (release builds) contain stacks and referenced memory, so page content or cookies in memory can end up in a dump | Chromium Crashpad | **documented** (KNOWN_GAPS 13, DIAGNOSTICS.md 5): local only, never uploaded |
| S9 | Test hooks: CDP port only in test builds and on loopback; private-test tokens are random per run | `app/core/test_hooks.cc` | **not an issue** |

## Tests run

- `tools/build.ps1 -Preset win-x64-dev` (warnings as errors) and its unit tests: pass.
- `tests/privacy/selftest_offline.ps1` (self, profile, private, palette): pass, log redaction pass for self and
  private. One earlier run had `SELFTEST new-tab-address-focus FAIL loaded=0` (new tab page not loaded in time);
  the next runs passed. The palette test failed twice in a row on `page-first-zoom-in-tab` (zoom stayed 0) and
  passed on the third run with the same build. Both look like timing/focus flakes, not related to these changes
  (neither test loads a page these changes touch).
- `tests/security/check_hardening.ps1 -BinDir out\win-x64-dev\app\Release`: pass (the rewritten version resource
  leaves the hardening flags intact).
- `tests/security/scan_forbidden_switches.ps1`: pass.
