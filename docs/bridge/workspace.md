# Workspace tabs (WRK-001..006): bridge contract

Kanban board, Canvas, Mind map, Dashboard and Pomodoro are internal tab pages, one host each:
`veyra://kanban/`, `veyra://canvas/`, `veyra://mindmap/`, `veyra://dashboard/`, `veyra://pomodoro/`
(`ui/<host>.html`, `ui/src/pages/<host>/`). Every tab is one **document**: its URL is
`veyra://<kind>/?id=<docId>`, so a tab can be pinned, renamed, moved, restored with the session, reopened after
closing and kept in history like any page. The sidebar's right-click menu ("Workspace" section, plus "New browser
tab" on top and Vault/Stash under "Utilities") creates a new document and opens it in a new tab.

Code: `app/features/workspace/` (feature + store, `core/` pure parts unit tested), client `ui/src/lib/workspace.ts`.
Storage: `workspace.db` per profile (SQLite, same health/backup rules as the other databases): one row per
document. Local only (no sync yet).

Browser side of every workspace host (`app/core/internal_pages.h` `kWorkspaceHosts`, `app/core/ui_scheme.cc`):

- The strict CSP (`kWorkspaceCsp`, the same as `cspFor` in `ui/vite.config.ts`): change both together if a page
  needs more (for example `blob:` images).
- A host whose `ui/<host>.html` is not in the bundle serves the themed error page (`error.html`, its Retry is
  `nav.reload`, allowed for these hosts) instead of failing: Dashboard before its page exists.
- One bridge query may be up to 9 MiB for these hosts (64 KiB for every other page), so a whole document fits.
- History records `veyra://<kind>/?id=<16 hex>` addresses with the page's `<title>` (`IsWorkspaceDocUrl`); history
  sync never uploads them (the documents are local). From a page, `nav.go` may open such an address (history
  entries); no other `veyra://` address.
- A page may reload itself with `location.reload()` (any internal page: a navigation from the page to its own
  address) or `nav.reload`; both keep events working (the new page subscribes again). Any other navigation a page
  starts to a `veyra://` address is refused and leaves the page as it was, still subscribed (before 2026-12-08 the
  refusal, which also hit `location.reload()`, silently ended the page's event subscription).
- Sleeping tabs (MEM-001): a workspace tab sleeps like any internal page (it reloads its document when it wakes),
  except while it is busy (`workspace.busy`) or has an alarm (`workspace.alarm`): then the sleep is refused with
  the outcome `busy-page`.

## Types

```ts
type Kind = 'kanban' | 'canvas' | 'mindmap' | 'dashboard' | 'pomodoro';
interface DocMeta { id: string; kind: Kind; title: string; createdMs: number; modifiedMs: number; rev: number }
interface Doc extends DocMeta { data: unknown }  // data: the page's own JSON value (object), opaque to the browser
```

- `id`: 16 random lowercase hex chars made by the browser.
- `title`: the document's name (1..120 characters after trimming; longer ones are cut, control characters dropped;
  default "Kanban board", "Canvas", "Mind map", "Dashboard", "Pomodoro"). The tab shows the page's `<title>`, which
  the page sets from `title`. Renaming the tab (tab menu → Rename) only renames the tab, like any page; the page's
  own title field renames the document.
- `data`: at most 8 MiB of JSON (serialized). The page owns the schema and its versioning (`data.v`). Kanban:
  `v: 2` adds `cards[id].open` (the card's checklist is expanded on the board); a `v: 1` board reads with every
  checklist closed and is written back as `v: 2` (`ui/src/pages/kanban/board.ts`, `schema.ts`).
- `rev`: increases by one on every successful save (and on delete and restore). A save names the `rev` it was
  based on.

## Commands

From the five workspace hosts (all below except `workspace.menu`/`setMenu`) and from the sidebar `veyra://ui/`
(every command).

| Command | Args | Reply |
|---|---|---|
| `workspace.open` | `{kind: Kind, background?: boolean}` | `{id}`: creates a document and opens it in a new tab after the active one (from a page: after the page's tab) |
| `workspace.create` | `{kind: Kind, title?: string, data?: object}` | `DocMeta` (does not open a tab) |
| `workspace.get` | `{id}` | `Doc` |
| `workspace.save` | `{id, rev: number, data?: object, title?: string, instance?: string}` | `{rev}` (the new rev) |
| `workspace.list` | `{kind?: Kind, deleted?: boolean}` | `{docs: DocMeta[]}` (newest modified first, at most 500). With `deleted: true` the "recently deleted" documents instead (WRK-007): deleted less than 30 days ago (still restorable), newest deleted first, each with `deletedMs` |
| `workspace.delete` | `{id, instance?}` | `{ok: true}` (moves it to the "recently deleted" state for 30 days; `workspace.restore {id}` brings it back; after 30 days the daily purge removes it) |
| `workspace.restore` | `{id, instance?}` | `{ok: true}` |
| `workspace.duplicate` | `{id}` | `DocMeta` (title + " copy", cut to 120 characters) |
| `workspace.busy` | `{busy: boolean}` | `{ok: true}`: while true the calling tab is not put to sleep. `autosaver()` in `ui/src/lib/workspace.ts` sets it while a change is unsaved |
| `workspace.alarm` | `{at: number, tick?: boolean}` | `{ok: true}`: one browser-side alarm per tab at `at` (wall-clock ms, at most 24 h ahead; `0` cancels). The `workspace.alarm` event arrives then; with `tick` a `workspace.tick` event every second until it does. The tab does not sleep while one is set. Navigating or closing the tab cancels it |
| `workspace.openDoc` | `{id, restore?: boolean}` | `{tab: "existing" \| "new"}` (sidebar only; WRK-007, the menu's Recent and Recently deleted): brings the document to the front, its open tab if there is one (not in a private window), else a new tab after the window's active tab. With `restore` a deleted document is restored first; 404 when it is deleted (without `restore`) or unknown |
| `workspace.menu` | `{}` | `{items: string}`: the sidebar menu's order and hidden items (sidebar only) |
| `workspace.setMenu` | `{items: string}` | `{items}` normalized (sidebar only) |

`items`: the IDs `kanban, canvas, mindmap, dashboard, pomodoro, vault, stash` in menu order, comma-separated, a
hidden one prefixed with `!`; unknown or repeated IDs are dropped and missing ones added at the end (shown). It is
the pref `appearance.workspaceMenu`, which syncs with the other `appearance.*` prefs.

Errors: 400 bad args (unknown kind, bad id, data not an object, too large, a title that is empty after trimming),
404 unknown id (`get`: the message is `deleted` when the document is in "recently deleted", so the page can offer
Restore; `isRestorable(e)` in the client), 409 `save` with a `rev` that is not the current one (the reply message
is the current rev; the page reloads the document and re-applies or asks), 403 command not allowed for this host,
500 storage error.

## Events

| Event | Data | To | When |
|---|---|---|---|
| `workspace.changed` | `{id, rev, kind, by: string, deleted: boolean}` | every workspace page and the sidebar | a document was saved, renamed, deleted or restored. `by` is the saving page's random instance id (`workspace.save` arg `instance`, optional), so a page ignores its own echo and reloads when the same document changed in another tab |
| `workspace.tick` | `{now, at}` | the one tab | every second while its alarm with `tick` runs |
| `workspace.alarm` | `{at, now}` | the one tab | its alarm time came (at most a few ms late, also when the tab is hidden or in a background window) |

## Page rules (all five)

- Missing or unknown `id` in the URL: the page shows a small "This board was deleted" state with "Restore" (when
  restorable) and "New board", never a blank page.
- Saves are debounced (about 400 ms after the last change, and on `visibilitychange`/`pagehide`), never lose a
  change on close, and show nothing while saving (a quiet "Saved" only after an error recovered).
- Undo/redo inside the page (Ctrl/Cmd+Z, Ctrl/Cmd+Shift+Z / Ctrl+Y) for the page's own edits.
- Theme: the pages use the shared design tokens (`ui/src/styles/`), follow the theme, finish and color palette
  (THM-013/014) live, honor reduced motion, work with the keyboard and screen readers, RTL text.
- The page's `<title>` is the document title. The tab icon is the kind's line icon in the accent color:
  `setKindFavicon(kind)` from `ui/src/lib/workspaceFavicon.ts` (a PNG data URL; the browser only takes http(s) and
  `data:image` icons, so files in `ui/public/` would not reach the tab). The same icons draw the sidebar menu
  (`ui/src/lib/workspaceIcons.ts`).
- Strict CSP like every page (`connect-src 'none'`): anything from the web goes through the browser (Dashboard:
  `dashboard.fetch`, `dashboard.open` and `dashboard.notify`: [dashboard.md](dashboard.md)).

## Pomodoro from the browser (start, pause, skip an open timer)

There is no separate command: the timer is its document. From `veyra://ui/` (the sidebar, the Quick Wheel):

1. `workspace.list({kind: 'pomodoro'})` (or a known id), then `workspace.get({id})`.
2. `applyAction(parseData(doc.data), action, Date.now())` from `ui/src/pages/pomodoro/model.ts` (import it lazily:
   the sidebar bundle is at its budget). `action` is `toggle`, `start`, `pause`, `skip` or `reset`. `start` while
   running, `pause` while not running, and `skip`/`reset` while idle change nothing (the same object comes back, so
   compare to skip the save); an unknown action changes nothing.
3. `workspace.save({id, rev: doc.rev, data})`; on 409 get it again and repeat from 2.

An open Pomodoro tab gets `workspace.changed`, takes the new state and moves (or cancels) its alarm. Nothing rings
when no Pomodoro tab is open: the page rings the end of a phase, and when it opens later it moves past the phases
that ended meanwhile without a sound. Unit test: `ui/tests/pomodoro.test.mjs` ("actions from outside the page").

**What the browser itself does (the Quick Wheel's Focus / Skip, `app/features/workspace/core/pomodoro_remote.h`).**
The page owns the transition; the browser only picks the timer and hands it the action:

- The timer: the most recently used Pomodoro that has an open tab (an awake tab before a sleeping one), else the
  most recently used Pomodoro. The workspace feature keeps every Pomodoro's `run.state` / `run.phase` in memory
  (read again after each change of a Pomodoro), so the wheel labels its slots without I/O: Focus reads "Start
  focus", "Start break", "Pause" or "Resume"; Skip can run only while a phase runs or is paused. Both are dimmed
  when there is no Pomodoro (and in private windows).
- An awake tab of it: the event **`workspace.control {action}`** to that tab (background or not). The page applies it
  like its own button (`toggle`/`start`/`pause` through its main button, with the start sound; `skip`/`reset`
  through `applyAction`) and saves; before its document is loaded it keeps the action for after loading.
- No awake tab: the document opens in a background tab at
  `veyra://pomodoro/?id=<id>&run=<start|pause|skip|reset>&at=<ms>` (a toggle becomes start or pause from the known
  state). The page applies `run` once, only within 30 s of `at` (a restored or reloaded address never repeats it),
  and takes it out of its address (`history.replaceState`). A sleeping tab of that timer stays as it is.
