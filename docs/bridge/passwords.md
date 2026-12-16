# passwords bridge

Built-in password manager (PWD-002..PWD-006): `app/features/passwords/`. CEF-free logic in `core/` (vault store
`vault_store.h`, origin matching `origin_match.h` on the compiled-in Public Suffix List `public_suffix.h`, form
classification `form_classifier.h`, CSV import/export `csv.h`, generator and health `generator.h`, `health.h`, which
re-authentication prompt `reauth_policy.h`; unit tests `tests/unit/passwords_*_test.cc`). The
renderer side (`password_renderer.{h,cc}`, called from `app/core/veyra_app.cc`) watches login forms in web frames
and talks to the browser with process messages, never through this bridge (see "Renderer messages" below).

UI: the key button in the sidebar's navigation row with its account chooser (`ui/src/components/passwords/`, the
popover is a lazy chunk), the save / update prompt (the window's notice bar, `FeatureHost::ShowNotice`), the
"Passwords" section of `veyra://settings/#passwords` (`ui/src/pages/settings/PasswordsSection.svelte`, lazy; data
layer `passwordsApi.ts`) and the "Passwords" category of the clear-browsing-data dialog (`ClearDialog.svelte`).

Callers: the sidebar may call every command. `veyra://settings/` may call every command except `passwords.forTab`,
`passwords.fill` and `passwords.fillGenerated`. **Private windows:** `forTab`, `fill`, `generate`, `fillGenerated` and
`copyGenerated` work in a private window's sidebar (filling a saved login is allowed; nothing is captured or saved
from private tabs). Every other command answers 403 for a caller in a private window (they read or change the
profile's vault).

**Re-authentication.** `reveal`, `copy` with `field: "password"`, `update` (password or notes) and `export` ask the
OS to confirm it is the computer's user. Windows: Windows Hello (PIN, fingerprint or face; `UserConsentVerifier`
through `IUserConsentVerifierInterop`, parented to the browser window) when Windows reports it available for the
user; otherwise, or when Hello cannot ask (device gone, busy, policy, an API error), the Windows Security credential
prompt for the signed-in user, verified with LogonUser, as Chromium does. Cancelling Hello or running out of Hello
tries is the answer (no second prompt). The decision is `core/reauth_policy.h` (unit tested); neither prompt has been
shown by an automated test (the test switch skips re-authentication). macOS: LocalAuthentication, Touch ID or the
login password (`LAPolicyDeviceOwnerAuthentication`; no Keychain item, so never a Keychain prompt). The prompt says
what is asked for (`ReauthReason`: show / copy / edit / export a saved password; on the Mac it ends "Veyra is
trying to …"). A success is remembered for the profile for the "Ask again after" choice, 1, 5 or 15 minutes
(`reauthGraceMinutes`, default 5, pref `passwords.reauthGraceMinutes`; `reauthUntilMs` in `Status`), on the Mac
only until the screen locks or the computer sleeps (`ReauthLockEpoch`; Windows does not watch the lock yet,
KNOWN_GAPS). A cancelled or failed prompt answers 401 `re-authentication failed`; one already showing answers 409
`re-authentication in progress`. Test builds with `--veyra-reauth-test` replace the OS prompt by a stand-in:
`passwords.testReauth {answer?: 'ok' | 'cancel' | 'fail', lock?: true, expire?: true}` sets its answer, ends the grace
as a screen lock would, and replies `{prompts, lastReason, answer, untilMs, nowMs}` (`tests/passwords/reauth_e2e.ps1`,
`reauth_e2e_mac.sh`).

| Command | Args | Reply |
|---|---|---|
| `passwords.status` | `{}` | `Status` |
| `passwords.setSettings` | `{offerToSave?: boolean, generatorLength?: 8..64, generatorSymbols?: boolean, reauthGraceMinutes?: 1 \| 5 \| 15}` (at least one) | `Status` |
| `passwords.list` | `{}` | `{entries: Entry[]}`, sorted by site then username |
| `passwords.reveal` | `{id: EntryId}` | `{id, password: string, notes: string, history: {password: string, replacedMs: number}[]}` (re-auth) |
| `passwords.copy` | `{id: EntryId, field: 'username' \| 'password'}` | `{ok: true, clearMs: 30000}`; the password needs re-auth. The browser writes the clipboard (excluded from Windows clipboard history and cloud clipboard) and clears it after 30 s if it still holds that text |
| `passwords.add` | `{url: string ≤ 2048, username: string ≤ 1024, password: string 1..1024, notes?: string ≤ 4096}` | `Entry`; 400 not a web address (http/https), 409 a login for this origin and username exists |
| `passwords.update` | `{id: EntryId, username?: string ≤ 1024, password?: string 1..1024, notes?: string ≤ 4096}` | `Entry` (re-auth). A new username replaces the entry by a new one (new `id`, sync rule: origin and username are fixed per entry); 409 that username exists for the origin |
| `passwords.delete` | `{id: EntryId}` | `{ok: true}`; the entry becomes a tombstone (kept 90 days so the deletion syncs) |
| `passwords.undoDelete` | `{id: EntryId}` | `Entry`; within 60 s of `delete` (the settings page shows an Undo toast); 410 too late |
| `passwords.listNever` | `{}` | `{origins: string[]}` (sites the user chose "Never for this site" on) |
| `passwords.removeNever` | `{origin: string ≤ 2048}` | `{origins: string[]}` |
| `passwords.import` | `{}` | opens the OS file dialog (CSV) and imports it: `{added, updated, skipped, failed: number, format: CsvFormat}`; `{cancelled: true}` if the dialog was closed. Files over 8 MB: 413. Settings › Passwords also has "Import from another browser", a guide for exporting the CSV from Chrome, Edge or Firefox before this command (Veyra never reads another browser's password store) |
| `passwords.export` | `{}` | re-auth, then the OS save dialog: `{ok: true, count: number}`, `{cancelled: true}` |
| `passwords.clearAll` | `{}` | `{deleted: number}`: every saved password becomes a tombstone (clear browsing data, HIS-003). The "never save" list stays |
| `passwords.forTab` | `{tabId: number}` | `TabPasswords` (sidebar only) |
| `passwords.fill` | `{tabId: number, id: EntryId}` | `{ok: true}`: fills that one login into the frame of the tab whose login field was focused last; on an identifier step (`step: 'identifier'`) the username only, the password follows on the password step (see "Identifier-first sign-ins"); 409 no login field / the frame's origin no longer matches the entry; 404 unknown entry (sidebar only) |
| `passwords.generate` | `{length?: 8..64, symbols?: boolean}` (defaults: the settings) | `{password: string}` |
| `passwords.fillGenerated` | `{tabId: number, password: string 8..128 printable ASCII}` | `{ok: true}`: puts it into the focused new-password field and its confirmation field; 409 no new-password field focused (sidebar only) |
| `passwords.copyGenerated` | `{password: string 8..128 printable ASCII}` | `{ok: true, clearMs: 30000}` (clipboard as for `copy`) |

| Event | Data | When |
|---|---|---|
| `passwords.field` | `{tabId: number, field: 'login' \| 'new' \| 'none', accounts: number, filled?: true, preselect?: EntryId}` | a login field (`login`: username or current password; `new`: a new-password field) of a web frame in the tab got focus, or lost it (`none`). `accounts` = how many saved logins `forTab` would list. The sidebar opens the account chooser for `login` with accounts > 0 (without taking focus), except with `filled` (the browser filled the login picked on the identifier step into this password step). `preselect`: as in `TabPasswords` |
| `passwords.changed` | `{}` | the vault changed (local edit, import, sync, clear) |

Types:

- `EntryId`: 32 lowercase hex characters (the sync natural ID).
- `Status = {state: 'ok' | 'locked' | 'keystore' | 'unavailable', count: number, neverCount: number, offerToSave: boolean,
  generatorLength: number, generatorSymbols: boolean, reauth: 'windows' | 'mac' | 'none', reauthUntilMs: number,
  reauthGraceMinutes: 1 | 5 | 15}`.
  `locked`: passwords.db holds entries but the vault key is missing from the OS keystore (profile copied to
  another computer or user); nothing can be read. `keystore`: the OS keystore refused to hand over the vault key
  (macOS Keychain after an update / Deny / locked; DPAPI failure): nothing is created or replaced, the next start tries
  again. `unavailable`: the database cannot be opened (REL-004).
- `Entry = {id: EntryId, origin: string, host: string, username: string, createdMs, modifiedMs, usedMs: number,
  timesUsed: number, hasNotes: boolean, weak: boolean, reused: boolean}` (never the password). `host` is the
  origin's host (port included when not the default); `weak`: a short or common password, or one with low
  estimated strength (no network checks); `reused`: the same password is saved for another site or username.
- `TabPasswords = {tabId, applicable: boolean, origin: string, field: 'login' | 'new' | 'none', step:
  'identifier' | 'password' | '', preselect?: EntryId, accounts: Account[], private: boolean}`. `applicable` is
  false for pages other than http(s). `step`: the sign-in step of the focused login field's form (`identifier`:
  a username-only first step, `password`: a login form). `preselect`: the account picked on this sign-in's
  identifier step, else the one whose username was typed there (same tab, same site, within a few minutes); the
  chooser lists it first and marks it. `Account = {id, username, host, exact: boolean}`: exact-origin logins
  first (`exact`), then same-site ones (`exact: false`: show "from login.example.com" with `host`). Only logins
  the focused frame may receive are listed.
- `CsvFormat = 'chrome' | 'firefox' | 'bitwarden' | '1password' | 'safari' | 'generic'`.

Prefs (per profile): `passwords.offerToSave` (bool, default true), `passwords.generatorLength` (int, default 20),
`passwords.generatorSymbols` (bool, default true). Not on the `settings.set` allow-list: use `setSettings`.

## Renderer messages (not bridge commands)

Process messages between the renderer-side watch (`password_renderer.cc`) and the browser (`passwords_feature.cc`,
via `Feature::OnFrameMessage`). The browser treats everything from a renderer as untrusted: the origin of every
message is the frame's committed URL as the browser knows it (`CefFrame::GetURL` in the browser process), never a
value from the page; strings are length-limited; messages of a cross-site subframe are dropped.

What the watch looks at: focus, click, Enter / Space and submit events that reach the window (only trusted events,
`isTrusted`, for click / key / submit: a page cannot make the watch report by dispatching its own). The element is
the first node of the event's composed path, so fields inside **open shadow roots** (web components) count: their
form is the closest `<form>` across shadow hosts, or the document, and its inputs are collected through open shadow
roots (bounded walk). Closed shadow roots stay invisible. A click counts as a possible sign-in when it is on a
button, link or button-like element, or (once a login field of the document was focused) on any other element such as
a `<div>` used as a button by a script sign-in; never on form fields, nor on controls labelled cancel / close / back /
show / hide / forgot / help, nor links to sign-up or reset pages (`ClickMayCommit`, `core/form_classifier.h`).
Typing alone never reports anything. A "pending" capture becomes a save prompt only if the page then navigates (link,
form, script or reload; not the address bar, a bookmark or back / forward) without coming back to a login form, or if
the password field goes away within 5 s. Password inputs the user cannot see (display:none, visibility:hidden,
opacity 0, aria-hidden="true") do not make a login form (Google's email page keeps such an input for password
managers); hidden or read-only inputs marked `autocomplete="username"` are read as the username at capture (the
copy Google keeps on its password page) and never filled.

### Identifier-first sign-ins (Google, Microsoft, Apple, Amazon)

Page 1 asks only for the email or phone, page 2 (a script transition or a real navigation, same site) only for the
password. A form is an identifier step (`step: 'identifier'`, `FormKind::kUsernameOnly`) when it has no password
input the user can see and a username input: marked `autocomplete="username"` / `"webauthn"`, or the form's only
visible editable text-like input when it is type=email, autocomplete email / tel, has username / email / phone
hints, or the form has a Next / Continue button (`core/form_classifier.h`).

- Capture: a trusted click, Enter or submit on the identifier step reports `veyra.pwd.capture` with the username
  alone; the browser keeps it for 5 minutes for that tab (one per tab, the newest wins) with the frame's origin. A
  password captured later in the same tab on the same site (same scheme and registrable domain, PSL) without a
  username (no username field, or an empty hidden one) gets it: "Save password for you@gmail.com on
  accounts.google.com?". Never from another tab or another site (`FrameAllowed`).
- Fill: focusing the identifier field opens the chooser as for any login field (`step: 'identifier'`); a pick sends
  `veyra.pwd.fill` with the **username only** (the password string is empty: a page without a visible password
  field never receives one). The browser remembers that pick for the tab for 3 minutes; when a password field of
  the **same origin** (exact) in that tab then gets focus (page 2, also after a navigation), that login is filled
  once without a second pick (it was picked for this sign-in), after the same checks as `passwords.fill` (the frame
  is the focused one, its origin unchanged and allowed for the entry; cross-site frames never report). On a
  same-site page of another origin the chooser opens with that account preselected instead. Typing another
  identifier on page 1 drops the pick.
- A login saved without a username (before Veyra knew the identifier) and used again with a known identifier and
  the same password: "Update the saved password for accounts.google.com with username you@gmail.com?" ->
  Update gives it the username. Origin and username are fixed per entry (the sync natural ID), so a new entry
  replaces it (password, notes, history, dates and use count kept; the old one becomes a tombstone), as
  `passwords.update` with a new username (Settings -> Passwords -> Edit -> Username) does. A login without a
  username whose password is already saved for that origin under a username is not offered again.

### Messages

| Message | Direction | Args |
|---|---|---|
| `veyra.pwd.forms` | renderer to browser | `[bool has_password_field, bool deep]` after the document loaded (`deep` false: light DOM only), and in answer to `veyra.pwd.scan` (`deep` true: open shadow roots too) |
| `veyra.pwd.focus` | renderer to browser | `[string field: 'login' \| 'new' \| 'none', string step: 'identifier' \| 'password' \| '']` |
| `veyra.pwd.capture` | renderer to browser | `[string kind: 'submit' \| 'pending' \| 'gone', string username, string password, string new_password, string 'shadow' \| '']` (`shadow`: the fields were in an open shadow root) |
| `veyra.pwd.fill` | browser to renderer | `[string username, string password]`, only after the user picked the login in Veyra's UI (on that page, or on the identifier step before it); the password is empty for an identifier step. Never written into a hidden or read-only username input |
| `veyra.pwd.generated` | browser to renderer | `[string password]`, after the user chose the generated password |
| `veyra.pwd.scan` | browser to renderer | `[]`: after a sign-in in a shadow root navigated to a page of the same origin with no light-DOM password field, look through open shadow roots (600 ms later) and answer with `veyra.pwd.forms` (a login form found = the sign-in failed, no prompt) |
