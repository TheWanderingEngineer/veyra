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
login password. A success is remembered for 60 s for the profile (`reauthUntilMs` in `Status`). A cancelled or
failed prompt answers 401 `re-authentication failed`; one already showing answers 409 `re-authentication in
progress`.

| Command | Args | Reply |
|---|---|---|
| `passwords.status` | `{}` | `Status` |
| `passwords.setSettings` | `{offerToSave?: boolean, generatorLength?: 8..64, generatorSymbols?: boolean}` (at least one) | `Status` |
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
| `passwords.fill` | `{tabId: number, id: EntryId}` | `{ok: true}`: fills that one login into the frame of the tab whose login field was focused last; 409 no login field / the frame's origin no longer matches the entry; 404 unknown entry (sidebar only) |
| `passwords.generate` | `{length?: 8..64, symbols?: boolean}` (defaults: the settings) | `{password: string}` |
| `passwords.fillGenerated` | `{tabId: number, password: string 8..128 printable ASCII}` | `{ok: true}`: puts it into the focused new-password field and its confirmation field; 409 no new-password field focused (sidebar only) |
| `passwords.copyGenerated` | `{password: string 8..128 printable ASCII}` | `{ok: true, clearMs: 30000}` (clipboard as for `copy`) |

| Event | Data | When |
|---|---|---|
| `passwords.field` | `{tabId: number, field: 'login' \| 'new' \| 'none', accounts: number}` | a login field (`login`: username or current password; `new`: a new-password field) of a web frame in the tab got focus, or lost it (`none`). `accounts` = how many saved logins `forTab` would list. The sidebar opens the account chooser for `login` with accounts > 0 (without taking focus) |
| `passwords.changed` | `{}` | the vault changed (local edit, import, sync, clear) |

Types:

- `EntryId`: 32 lowercase hex characters (the sync natural ID).
- `Status = {state: 'ok' | 'locked' | 'unavailable', count: number, neverCount: number, offerToSave: boolean,
  generatorLength: number, generatorSymbols: boolean, reauth: 'windows' | 'mac' | 'none', reauthUntilMs: number}`.
  `locked`: passwords.db holds entries but the vault key is missing from the OS keystore (profile copied to
  another computer or user); nothing can be read. `unavailable`: the database cannot be opened (REL-004).
- `Entry = {id: EntryId, origin: string, host: string, username: string, createdMs, modifiedMs, usedMs: number,
  timesUsed: number, hasNotes: boolean, weak: boolean, reused: boolean}` (never the password). `host` is the
  origin's host (port included when not the default); `weak`: a short or common password, or one with low
  estimated strength (no network checks); `reused`: the same password is saved for another site or username.
- `TabPasswords = {tabId, applicable: boolean, origin: string, field: 'login' | 'new' | 'none', accounts:
  Account[], private: boolean}`. `applicable` is false for pages other than http(s). `Account = {id, username,
  host, exact: boolean}`: exact-origin logins first (`exact`), then same-site ones (`exact: false`: show
  "from login.example.com" with `host`). Only logins the focused frame may receive are listed.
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
the password field goes away within 5 s.

| Message | Direction | Args |
|---|---|---|
| `veyra.pwd.forms` | renderer to browser | `[bool has_password_field, bool deep]` after the document loaded (`deep` false: light DOM only), and in answer to `veyra.pwd.scan` (`deep` true: open shadow roots too) |
| `veyra.pwd.focus` | renderer to browser | `[string field: 'login' \| 'new' \| 'none']` |
| `veyra.pwd.capture` | renderer to browser | `[string kind: 'submit' \| 'pending' \| 'gone', string username, string password, string new_password, string 'shadow' \| '']` (`shadow`: the fields were in an open shadow root) |
| `veyra.pwd.fill` | browser to renderer | `[string username, string password]`, only after the user picked the login in Veyra's UI |
| `veyra.pwd.generated` | browser to renderer | `[string password]`, after the user chose the generated password |
| `veyra.pwd.scan` | browser to renderer | `[]`: after a sign-in in a shadow root navigated to a page of the same origin with no light-DOM password field, look through open shadow roots (600 ms later) and answer with `veyra.pwd.forms` (a login form found = the sign-in failed, no prompt) |
