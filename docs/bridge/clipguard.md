# clipguard bridge (SAFE-004)

Clipboard command warning (ADR-0018, `app/features/clipguard/`): when a web page puts a command on the clipboard
(the ClickFix trick of fake "verify you are human" pages), Veyra shows a notice on that page's tab; a clearly
harmful, hidden command is removed from the clipboard first. Prefs (per profile): `clipguard.enabled` (bool,
default true; the clipboard is watched only while it is on) and `clipguard.allowedSites` (string, one host per
line, at most 200: sites whose install commands are not warned about; hidden commands are always removed).

| Command | Args | Reply | Callers |
|---|---|---|---|
| `clipguard.get` | `{}` | `Status` | sidebar, `veyra://settings` |
| `clipguard.set` | `{enabled: boolean}` | `Status` | sidebar, `veyra://settings` |
| `clipguard.removeSite` | `{site: string ≤ 300}` | `Status` (the site, normalized, is taken off the list; unknown sites are ignored) | sidebar, `veyra://settings` |

`Status = {enabled: boolean, allowedSites: string[]}`

| Event | Data | When |
|---|---|---|
| `clipguard.changed` | `{}` | either pref changed (Settings, the notice's "Don't warn on this site", another window) |

What counts (`core/command_check.h`, unit tests in `tests/unit/clipguard_test.cc`):

- Only copies made inside Veyra count (on Windows the clipboard owner is Veyra's process; on macOS Veyra is the
  active app), and only when the most recently active Veyra window's last focused page is the active tab's page
  at http, https or file (never the sidebar or another internal page). Veyra's own writes (Put it back, Clear
  clipboard, ClipShare) are not checked.
- The first 8 KB of the text is read. `dangerous`: a shell, launcher or download-and-run together with a hallmark
  of these attacks (cmd variables called as commands, `^` carets, `%VAR:~n,m%`, `-enc`/`FromBase64String`, hidden
  windows with a download, `mshta`/`rundll32`/`regsvr32`/`msiexec`/`certutil`/`bitsadmin`/`forfiles`/
  `conhost --headless` with a remote target, addresses written as one number, a download to the temp folder run
  from there, fake "I am not a robot" comments; on macOS `base64 -d | bash`, `curl | osascript`, `xattr -c`, a
  download to `/tmp` made executable and run). `command`: a plain install command (`curl ... | sh`,
  `irm ... | iex`, `powershell -c` with a download). Everything else, prose about commands and long documents:
  nothing.
- `dangerous`: the clipboard is emptied, red notice with "Leave this site" (back, or the new tab page) and "Put it
  back" (the exact text again, as Veyra's own write). `command`: amber notice with "Clear clipboard" (only while
  the page's copy is still there) and "Don't warn on this site" (not in private windows). A page in full screen
  leaves it first and cannot enter it again while the notice shows. The notice names the site's host only. Logs
  hold the level, reason codes and tab id, never the text or the address.
- ClipShare (SYNC clipboard sharing, `docs/bridge/clipshare.md`) never shares text rated `dangerous`.

Test builds (`VEYRA_TEST_HOOKS`, `tests/clipguard/`):

| Command | Args | Reply | Callers |
|---|---|---|---|
| `clipguard.testState` | `{clear?: true}` (empties the system clipboard first, as a Veyra write) | `Status` + `{watching: boolean, seen: number (copies checked), lastLevel: "none"\|"command"\|"dangerous"\|"", lastAction: "none"\|"warn"\|"clear_warn"\|"", lastSkip: ""\|"not_page_focus"\|"not_web_page"\|"allowed_site", lastReasons: string (comma-separated codes), lastTabId: number, clipboard: string (the clipboard's text)}` | sidebar only |

`window.noticeTest` also reports the notice's `style` (`"calm"`, `"warning"`, `"danger"`) and `tabId` (0 for
window-wide notices). `window.focusTest` `{target: "ui" | "page"}` → `{focused: browser id}` replays CEF's
`OnGotFocus` for the sidebar or the active tab's page: a test window behind the owner's other apps gets no focus
event for the sidebar (CEF sends it for Chrome-style tab browsers either way), so the e2e does not depend on which
app is in front.
