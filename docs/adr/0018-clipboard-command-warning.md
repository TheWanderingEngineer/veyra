# ADR-0018: Clipboard command warning (ClickFix)

- **Status:** Proposed (implemented 2026-12-14 on a helper branch; owner to accept)
- **Date:** 2026-12-14 (created)
- **Deciders:** developer (owner)
- **Related requirements:** SAFE-004, SAFE-001, SYNC clipboard sharing (clipshare), UI-041
- **Related ADRs:** [ADR-0016](0016-local-safe-browsing-lists.md) (dangerous sites from local lists: same "on the
  computer only" rule); [ADR-0010](0010-feature-plugins-and-internal-pages.md) (feature plug-ins)

## Context

On 2026-12-14 the owner mistyped neverssl.com as neverssl.co. The page was a fake Cloudflare "Human Verification":
a click put a `cmd` one-liner on the clipboard (variables called as commands, `%SystemRoot:~-1,1%` to spell a
character, `curl` from an address written as a single number into `%tmp%`, then run) and told the user to paste it
into Win+R. This "ClickFix" trick is now one of the most common ways malware is installed, and it bypasses every
download check: the user runs the command themselves. A browser is the only place that sees both who wrote the
text (a web page) and what it is, before the user pastes it.

Constraints: the clipboard text and the page address must never leave the computer or reach a log; false alarms
must be rare (developers copy install commands from real sites every day, and code, prose and passwords are copied
all the time); the check must cost nothing noticeable; it must work for Chrome-style tabs (the default) and Alloy
tabs; and it must not change the clipboard behind the user's back except for clearly harmful text.

## Options

| Option | Verdict |
|---|---|
| Hook the renderer's clipboard writes (Blink `ClipboardHost` / `navigator.clipboard` and `execCommand('copy')`) | no: needs a Chromium patch or a renderer-side hook; the custom CEF build is pinned and shared by every release |
| A content script that wraps `navigator.clipboard.writeText` / listens to `copy` | no: pages can see and get around it (iframes, `execCommand`, a copy before the script runs), and it is a page-visible marker (PRIV fingerprinting) |
| **Watch the OS clipboard from the browser process; blame the page that had the focus** | **chosen**: no Chromium change, nothing page-visible; Windows already has the watch (ClipShare's `AddClipboardFormatListener` with the owner process), macOS polls `changeCount` |
| Block clipboard writes from pages without a user gesture | no: ClickFix pages do get a gesture (the user clicks "Verify"); Chromium already requires one |
| Send the text to an online classifier | no: the text may be anything the user copies; never leaves the computer |

## Decision

1. **Watch** (`app/features/clipshare/clip_platform.h`): the platform watch gets several listeners
   (`AddWatcher`/`RemoveWatcher`, one OS watch shared by ClipShare and the guard) plus `ReadText`, `Clear`. A change is
   Veyra's when Veyra's process owns the clipboard (Windows) or Veyra is the active app (macOS, 500 ms poll); Veyra's
   own writes (Put it back, Clear clipboard, ClipShare) are known by their sequence number and are never checked. The
   guard's listener exists only while the setting is on.
2. **Attribution** (`VeyraWindow` is now the `CefFocusHandler` of every browser it creates): `OnGotFocus` records the
   last focused browser of each window (fired by CEF for Chrome-style and Alloy browsers alike; `OnSetFocus` /
   `OnTakeFocus` keep their defaults, so focus behaviour is unchanged). A copy counts only when the most recently
   active Veyra window belongs to the profile, its last focused browser is the **active tab's page** (never the
   sidebar or another UI browser) and the page is http, https or file. Moved tabs report to their current window.
3. **Classifier** (`app/features/clipguard/core/command_check.{h,cc}`, CEF-free, unit tested; hand-written scanners,
   no `std::regex`): the first 8 KB, lowercased, invisible characters and odd spaces normalized, split into commands.
   - `dangerous`: a shell, launcher or download-and-run **together with** a hallmark of these attacks: cmd variables
     called as commands, `^`/`` ` ``/`""` obfuscation, `%VAR:~n,m%`, `-enc`, `FromBase64String`, PowerShell string
     tricks, hidden windows with a download, `mshta`/`rundll32`/`regsvr32`/`msiexec` with a remote target, `certutil
     -urlcache`, `bitsadmin /transfer`, `conhost --headless`, `forfiles /c`, WebDAV/`finger`, addresses written as one
     number (decimal/hex/octal) or a raw public IP with a download that runs, a download to `%tmp%`/`$env:TEMP` run
     from there, fake "I am not a robot / verification" comments; macOS `base64 -d | bash`, `curl | osascript`,
     `xattr -c`, a download to `/tmp` made executable and run.
   - `command`: a plain install command: a download piped into a shell (`curl … | sh`, `irm … | iex`) or a
     PowerShell/shell `-c` with a download from a named https host.
   - nothing: everything else, including package-manager commands (`npm`, `pip`, `winget`, `brew install`, `git`,
     `docker`), code, prose that mentions commands, and long documents (more than 20 command lines; there only a line that is dangerous on its own still counts, since pasted into a terminal every line runs).
4. **What happens** (`app/features/clipguard/clipguard_feature.cc`): `dangerous` empties the clipboard and shows a
   **red** notice (white text) on that tab: "Veyra removed a hidden command that <host> put on your clipboard. …
   never paste a command from a website into Win+R, Run, Terminal or PowerShell" (macOS: Terminal), with "Leave this
   site" (back, else the new tab page) and "Put it back" (the exact text, as Veyra's own write). `command` shows an
   **amber** notice and leaves the clipboard alone: "Clear clipboard" (only while the page's copy is still there) and
   "Don't warn on this site" (not in private windows). The notice bar gained severity styles and a second line; a
   page in full screen is taken out of it first and cannot re-enter full screen while the warning shows. The notice
   names the host only. The log holds the level, reason codes and tab id, never the text or the address.
5. **Setting:** per profile, `clipguard.enabled` (default on) and `clipguard.allowedSites` (install commands only;
   hidden commands are removed on every site), Settings → Privacy and security → Clipboard commands.
6. **ClipShare** never shares text rated `dangerous` to other devices.

## Validation

| # | Check | Method | Target | Result | Date / platform |
|---|---|---|---|---|---|
| 1 | Classifier vectors | `tests/unit/clipguard_test.cc` (owner's sample, ~45 attack samples Windows + macOS, 16 real installers, ~30 harmless texts, prose, long documents, invisible characters) | all pass | 11 ClipGuard + 13 ClipShare tests pass | 2026-12-14, Windows dev build |
| 2 | End to end | `tests/clipguard/clipguard_e2e.ps1` / `_mac.sh` | all pass | see `docs/STATUS.md` SAFE-004 | 2026-12-14, Windows |

## Consequences

- No new network endpoint; nothing leaves the computer.
- Attribution is "the page that had the focus", not "the page that wrote": a page that copies while another Veyra UI
  with its own CEF client has the focus (the find bar, the command palette window, an extension popup) is blamed
  on the last focused page, and an extension writing to the clipboard from the background while a page has the
  focus would be blamed on that page. A copy made by another app is never checked (Windows: owner process; macOS:
  Veyra must be the active app, so a copy by another app within the 500 ms poll window while Veyra is in front
  could be blamed on the page).
- The classifier is heuristic. New obfuscation tricks will need new rules; false alarms on real installers would be
  amber (no change to the clipboard) and can be silenced per site.
- macOS polls every 500 ms (as ClipShare already did): a page's copy is seen up to half a second later.
