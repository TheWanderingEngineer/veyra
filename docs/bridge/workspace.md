# Workspace tabs (WS-001..006): bridge contract

Kanban board, Canvas, Mind map, Dashboard and Pomodoro are internal tab pages, one host each:
`veyra://kanban/`, `veyra://canvas/`, `veyra://mindmap/`, `veyra://dashboard/`, `veyra://pomodoro/`
(`ui/<host>.html`, `ui/src/pages/<host>/`). Every tab is one **document**: its URL is
`veyra://<kind>/?id=<docId>`, so a tab can be pinned, renamed, moved, restored with the session, reopened after
closing and kept in history like any page. The sidebar's right-click menu ("Workspace" section, plus "New browser
tab" on top and Vault/Stash under "Utilities") creates a new document and opens it in a new tab.

Code: `app/features/workspace/` (feature + store, `core/` pure parts unit tested), client `ui/src/lib/workspace.ts`.
Storage: `workspace.db` per profile (SQLite, same health/backup rules as the other databases): one row per
document. Local only (no sync yet).

## Types

```ts
type Kind = 'kanban' | 'canvas' | 'mindmap' | 'dashboard' | 'pomodoro';
interface DocMeta { id: string; kind: Kind; title: string; createdMs: number; modifiedMs: number; rev: number }
interface Doc extends DocMeta { data: unknown }  // data: the page's own JSON value (object), opaque to the browser
```

- `id`: 16 random lowercase hex chars made by the browser.
- `title`: the document's name (1..120 chars after trimming; default "Kanban board", "Canvas", "Mind map",
  "Dashboard", "Pomodoro"). The tab shows the page's `<title>`, which the page sets from `title`. Renaming the
  tab (tab menu → Rename) only renames the tab, like any page; the page's own title field renames the document.
- `data`: at most 8 MiB of JSON (serialized). The page owns the schema and its versioning (`data.v`).
- `rev`: increases by one on every successful save. A save names the `rev` it was based on.

## Commands (only from the five workspace hosts; `workspace.open` also from the sidebar `veyra://ui/`)

| Command | Args | Reply |
|---|---|---|
| `workspace.open` | `{kind: Kind, background?: boolean}` | `{id}`: creates a document and opens it in a new tab after the active one |
| `workspace.create` | `{kind: Kind, title?: string, data?: object}` | `DocMeta` (does not open a tab) |
| `workspace.get` | `{id}` | `Doc` |
| `workspace.save` | `{id, rev: number, data?: object, title?: string}` | `{rev}` (the new rev) |
| `workspace.list` | `{kind?: Kind}` | `{docs: DocMeta[]}` (newest modified first, at most 500) |
| `workspace.delete` | `{id}` | `{ok: true}` (moves it to the "recently deleted" state for 30 days; `workspace.restore {id}` brings it back) |
| `workspace.restore` | `{id}` | `{ok: true}` |
| `workspace.duplicate` | `{id}` | `DocMeta` (title + " copy") |

Errors: 400 bad args (unknown kind, bad id, data not an object, too large), 404 unknown id, 409 `save` with a `rev`
that is not the current one (the reply message is the current rev; the page reloads the document and re-applies or
asks), 403 command not allowed for this host, 500 storage error.

## Events (to every workspace page and the sidebar)

| Event | Data | When |
|---|---|---|
| `workspace.changed` | `{id, rev, kind, by: string}` | a document was saved, renamed, deleted or restored. `by` is the saving page's random instance id (`workspace.save` arg `instance`, optional), so a page ignores its own echo and reloads when the same document changed in another tab |

## Page rules (all five)

- Missing or unknown `id` in the URL: the page shows a small "This board was deleted" state with "Restore" (when
  restorable) and "New board", never a blank page.
- Saves are debounced (about 400 ms after the last change, and on `visibilitychange`/`pagehide`), never lose a
  change on close, and show nothing while saving (a quiet "Saved" only after an error recovered).
- Undo/redo inside the page (Ctrl/Cmd+Z, Ctrl/Cmd+Shift+Z / Ctrl+Y) for the page's own edits.
- Theme: the pages use the shared design tokens (`ui/src/styles/`), follow the theme, finish and color palette
  (THM-013/014) live, honor reduced motion, work with the keyboard and screen readers, RTL text.
- The page's `<title>` is the document title; the favicon is the kind's icon (`ui/public/`).
- Strict CSP like every page (`connect-src 'none'`): anything from the web goes through the browser (Dashboard:
  `dashboard.*` commands in its own section below, added by the dashboard work).
