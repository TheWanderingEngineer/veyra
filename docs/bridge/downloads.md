# downloads bridge

Feature: `app/features/downloads/` (DL-001..DL-006, DL-010, INC-006). The feature is the `CefDownloadHandler` of every
window (`Feature::GetDownloadHandler`). Callers: the sidebar (`veyra://ui/`) may call everything;
`veyra://downloads/` may call every `downloads.*` command; `veyra://settings/` may call `downloads.list`,
`downloads.clearFinished` and `downloads.clearRange`.

| Command | Args | Reply | Callers |
|---|---|---|---|
| `downloads.list` | `{limit?: 1..1000}` (default 1000) | `{items: Download[]}`, newest first | sidebar, downloads, settings |
| `downloads.pause` | `{id}` | `{ok:true}`; 409 if not running in this session | sidebar, downloads |
| `downloads.resume` | `{id}` | `{ok:true}`; paused, or interrupted and still known to Chromium; else 409 | sidebar, downloads |
| `downloads.cancel` | `{id}` | `{ok:true}`; 409 if not running in this session | sidebar, downloads |
| `downloads.retry` | `{id}` | `{ok:true}`: downloads `url` again as a new item and removes this one; 409 while running, or for a private download whose window is gone | sidebar, downloads |
| `downloads.open` | `{id, confirmDangerous?: boolean}` | `{ok:true}`; 409 not complete; **428 if `danger` is not `"safe"` and `confirmDangerous` is not true**; 410 file missing | sidebar, downloads |
| `downloads.showInFolder` | `{id}` | `{ok:true}`: file selected in Explorer/Finder, or its folder if the file is gone; 410 if neither exists | sidebar, downloads |
| `downloads.remove` | `{id}` | `{ok:true}`: removed from the list (a running download is cancelled first; a held one is discarded); the file stays on disk | sidebar, downloads |
| `downloads.keep` | `{id}` | `{ok:true}`: a held download (DL-010) is saved through the normal path (the save dialog too when `downloads.askWhere` is on); 409 if not held | sidebar, downloads |
| `downloads.discard` | `{id}` | `{ok:true}`: a held download is cancelled (Chromium deletes its temporary file) and removed from the list; 409 if not held. `downloads.cancel` on a held item does the same | sidebar, downloads |
| `downloads.clearFinished` | `{}` | `{ok:true}`: removes every finished (complete, cancelled, interrupted) item | sidebar, downloads, settings |
| `downloads.clearRange` | `{from, to}` (ms, `from <= to`) | `{ok:true}`: like clearFinished, for items started in `[from, to]` (clear browsing data, HIS-003) | sidebar, downloads, settings |

`id` is a positive integer from `Download.id`. Unknown ids, and private items asked for from a normal window,
get 404.

| Event | Data | When |
|---|---|---|
| `downloads.changed` | `{items: Download[], removed?: number[], privateChanged?: true}` | item created, state change, path chosen, progress (at most ~4/s per item, trailing update guaranteed), removals |

- `items` never contains private-window downloads: for those the event only carries `privateChanged: true`, and
  a UI in a private window calls `downloads.list` again (only callers in a private window see private items).
- `fileExists` is never part of an event; keep the last value from `downloads.list`.
- `fileKind` (DL-008) is never part of an event either: `downloads.list` reads the first 64 bytes of each finished
  file once (cached per item and path) and the UI keeps the value while the item's path stays the same.

Types:

```ts
Download = {
  id: number,                 // Veyra's id, stable across restarts
  url: string,                // final download URL
  fileName: string,
  path: string,               // full target path ("" until chosen)
  mime: string,
  totalBytes: number,         // -1 if unknown
  receivedBytes: number,
  speed: number,              // bytes/s (0 when not running)
  state: 'in_progress' | 'paused' | 'complete' | 'cancelled' | 'interrupted',
  danger: 'safe' | 'archive' | 'dangerous',   // DL-004, app/features/downloads/core/danger.h
  startTime: number,          // ms since epoch
  endTime: number,            // 0 while active
  private: boolean,           // private window (INC-006): memory only
  live: boolean,              // pause/resume/cancel possible in this session
  // interrupted only; '' = Veyra quit. virus: the antivirus removed it (Windows: Defender, reason 7); blocked:
  // policy (11); security: the security check failed (12); removed: every byte arrived, then the file was gone or
  // locked before Chromium finished it (Windows Defender removes a detected file as Chromium closes it, so Chromium
  // only sees FILE_FAILED; stored as Veyra's reason 1007). The UI offers no Retry / Resume for those four.
  error: '' | 'network' | 'file' | 'server' | 'shutdown' | 'crash' | 'virus' | 'blocked' | 'security' | 'removed',
  // DL-010: why it waits for Keep / Discard (state stays 'in_progress', path ''), '' when not held.
  held: '' | 'shell-file' | 'disguised' | 'insecure' | 'data-url' | 'foreign-blob' | 'no-gesture',
  fileExists?: boolean,       // downloads.list, complete items only
  // DL-008 category (app/features/downloads/core/file_kind.h); the UI uses fileKind when present, else kind.
  kind: Kind,                 // from the file name and MIME type (every item)
  fileKind?: Kind,            // downloads.list only, complete files on disk: from their first bytes (signature)
}
Kind = 'documents' | 'images' | 'video' | 'audio' | 'archives' | 'apps' | 'code' | 'other'
```

## Behaviour

- **Save location (DL-002).** Prefs registered by the feature: `downloads.directory` (string, `""` = the OS
  Downloads folder; relative or unusable folders fall back to it) and `downloads.askWhere` (bool, default false:
  the save dialog opens with the proposed path). `--veyra-download-dir=<dir>` (tests; test builds only) wins over both
  and never shows a dialog. Names are sanitized (no path parts, control or bidi-override characters, reserved names) and
  made unique (`name (1).ext`), also against downloads still being written.
- **Persistence.** `<profile>/Veyra/downloads.db` keeps the newest 1000 items. Items still running at shutdown
  (or after a crash) are stored as `interrupted`. Private-window items are never written and leave the list when
  the last private window closes (running ones are cancelled; finished files stay on disk).
- **Mark-of-the-Web (DL-003).** Chromium in this CEF build writes `Zone.Identifier` itself (`ZoneId=3`,
  `HostUrl`, `ReferrerUrl` when there is one). After completion the feature checks the stream and writes one if it
  is missing; for private downloads it replaces URLs with `HostUrl=about:internet`.
- **Risky downloads (DL-010, `core/download_risk.h`, `core/download_gesture.h`).** Pref `downloads.warnRisky`
  (bool, default true; Settings, Downloads). When on, a few downloads wait before they are saved (Chromium keeps
  writing them to a temporary file in its own download folder) with `held` set, a notice bar ("Discard" / "Keep",
  normal windows) and Keep / Discard in the lists:
  - always: `.library-ms`, `.searchConnector-ms`, `.search-ms`, `.settingcontent-ms`, `.website` (and on Windows
    `.url`, `.lnk`, `.scf`, `.local`, which Chromium already renames to `.download`): Explorer reads them when it
    shows the folder (NTLM leaks) and sites have no reason to send them;
  - programs of this platform (Windows: `.exe .msi .bat .cmd .ps1 .js .vbs .hta .scr .msix .iso .vhd` and more; macOS:
    `.pkg .dmg .command .app .jar` and more) only when: the name is a decoy (`invoice.pdf.exe`, bidi controls, a run
    of blanks), it came over plain `http:` from the internet (not loopback/LAN/Tailscale), from a `data:` URL, from a
    `blob:` URL of another site than the page, or **no user action** is behind it.
  - "User action": Veyra started it (Save as, Retry), the navigation that became the download had Chromium's user
    gesture or came from the browser (address bar, bookmark, a link Veyra opened in a new tab), the user opened the
    page within the last minute (a "your download starts in 5 s" page), or the page has had any user activation
    (`navigator.userActivation.hasBeenActive`, read through DevTools in an isolated world the page cannot
    tamper with). Unknown (no answer within 2 s, no web page) never holds.
  - Never held: "Save ... as", anything with the switch off, and every other type (zip, pdf, docx, images, video, dmg
    on Windows ...).
  - Held items are not stored: a held item still waiting at quit is dropped (Chromium cancels it).
- **Multiple downloads (DL-010).** Chromium's limiter lets a page start one download without user input; the next
  one asks (`MULTIPLE_DOWNLOADS` permission prompt). Veyra answers it with a notice ("<site> wants to download
  several files.", Block / Allow) in normal windows of both tab styles and remembers the answer per site for the
  session only (Chromium's persistent site setting is reset to "ask" right after). Not answered within 2 minutes:
  that download is dropped and the site may ask again.
- **Tab closed while downloading.** CEF stops reporting a download once its tab's browser is gone (for example the
  empty tab of a link Veyra opened in a new tab). The feature then follows the file: complete once Chromium has
  marked it (Mark-of-the-Web / quarantine) and it has its full size; gone: interrupted; no growth for 10 minutes:
  interrupted.
- **Shortcut.** Ctrl+J (macOS: Cmd+Option+L) opens `veyra://downloads/` in a new tab.
- **Taskbar (DL-006, Windows).** Each window shows the combined progress of its running downloads.
