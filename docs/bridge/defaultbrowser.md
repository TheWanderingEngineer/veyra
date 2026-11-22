# defaultbrowser bridge

Settings → Default browser (ONB-002), feature `app/features/defaultbrowser/`. Windows 11 does not allow apps to make
themselves the default browser: "Make default" opens Settings → Apps → Default apps on Veyra's page
(`ms-settings:defaultapps?registeredAppUser=Veyra`), where the user confirms. Nothing is changed silently, and Veyra
never asks on its own (no prompt at startup); the first-run flow (ONB-001, not built yet) will offer the same button
once as its last step.

| Command | Args | Reply | Callers |
|---|---|---|---|
| `defaultbrowser.getState` | `{}` | `State` | sidebar, `veyra://settings` |
| `defaultbrowser.openSettings` | `{}` | `{ok: true}`; 409 if this copy is not registered with Windows, 500 if Settings could not be opened | sidebar, `veyra://settings` |

No events: the settings page asks again whenever it gets the focus back (after the user returns from Windows
Settings).

Types:

- `State = {supported: boolean, installed: boolean, registered: boolean, state: "default" | "partial" | "other",
  isDefault: boolean}`.
  - `supported`: Windows (macOS: `false` until Launch Services is wired up).
  - `installed`: this browser runs from an installed copy (`<root>\app\<version>\veyra.exe` next to
    `<root>\install.state`). Build folders and portable copies are `false`: the page explains that the installer is
    needed, because Windows can only offer a registered program.
  - `registered`: `HKCU\Software\RegisteredApplications\Veyra` exists and the `VeyraHTML` open command starts this
    install's launcher (not another copy's).
  - `state`: from the user's choice for `http` and `https`
    (`HKCU\Software\Microsoft\Windows\Shell\Associations\UrlAssociations\<scheme>\UserChoiceLatest`, else
    `...\UserChoice`, value `ProgId`): both `VeyraHTML` → `default`, one of them → `partial`, else `other`.

Test-only switches (read-only, `tests/defaultbrowser/defaultbrowser_e2e.ps1`): `--veyra-shell-root=<Software\...>`
checks the registration under another HKCU root, `--veyra-shell-assoc-root=<Software\...>` reads fake UserChoice
keys, `--veyra-defaultbrowser-dry-run` makes `openSettings` log instead of opening Settings.

## Registry entries the installer writes (OSW-009, ONB-003)

All per user under `HKCU\Software` (no admin rights, PLT-006); `<exe>` = `%LOCALAPPDATA%\Programs\Veyra\veyra.exe`
(the launcher). Built by `app/services/shell/shell_registration.cc` (unit tested value by value), written by the
installer (`app/launcher/installer_win.cc`), removed by the uninstaller.

| Key | Values |
|---|---|
| `Classes\VeyraHTML` (owned) | default `Veyra HTML Document`; `AppUserModelID` = `Veyra.Browser` |
| `Classes\VeyraHTML\Application` | `ApplicationName` `Veyra`, `ApplicationIcon` `<exe>,0`, `ApplicationDescription` `Veyra - The web, quietly.`, `ApplicationCompany` `Veyra`, `AppUserModelID` `Veyra.Browser` |
| `Classes\VeyraHTML\DefaultIcon` | default `<exe>,0` |
| `Classes\VeyraHTML\shell\open\command` | default `"<exe>" --single-argument %1` |
| `Clients\StartMenuInternet\Veyra` (owned) | default `Veyra` |
| `...\Veyra\Capabilities` | `ApplicationName`, `ApplicationIcon`, `ApplicationDescription` (as above) |
| `...\Capabilities\URLAssociations` | `http`, `https` = `VeyraHTML` (no `mailto:` or other protocols) |
| `...\Capabilities\FileAssociations` | `.htm`, `.html`, `.pdf`, `.shtml`, `.svg`, `.webp`, `.xht`, `.xhtml` = `VeyraHTML` |
| `...\Capabilities\StartMenu` | `StartMenuInternet` = `Veyra` |
| `...\Veyra\DefaultIcon` | default `<exe>,0` |
| `...\Veyra\shell\open\command` | default `"<exe>"` |
| `RegisteredApplications` (shared) | `Veyra` = `Software\Clients\StartMenuInternet\Veyra\Capabilities` |
| `Classes\<ext>\OpenWithProgids` (shared, each extension above) | `VeyraHTML` = empty string ("Open with" → Veyra) |

Uninstall removes the two owned keys with everything below them, only Veyra's values in the shared keys, then the
`Classes\<ext>\OpenWithProgids` and `Classes\<ext>` keys if they are left completely empty; and only if the
registered open command points at the install being removed. `--single-argument` makes Chromium (and the launcher)
take the rest of the command line as one URL or path, so a link can never inject a switch.

Where the registration goes: `HKCU\Software` for a normal install; `--veyra-shell-root=<Software\...>` (tests:
`Software\VeyraTest\Shell\...`); nothing at all for an install with `--veyra-install-root` and without
`--veyra-shell-root` (e.g. `tests/update/update_e2e.ps1`), so a test install never becomes the user's browser.

The Start-menu shortcut carries `System.AppUserModel.ID` = `Veyra.Browser`, which an installed browser also sets on
its process (test user data folders get `Veyra.Browser.Data<hash>`), so windows group under the shortcut and toasts
(OSW-006) can name Veyra. Build folders keep Windows' default identity.
