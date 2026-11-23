# bookmarks bridge

Feature: `app/features/bookmarks/` (storage in `<profile>/Veyra/bookmarks.db`, see `core/bookmark_store.h`).
Callers: the sidebar may call everything; `veyra://bookmarks/` (the manager) may call every `bookmarks.*`
command; `veyra://newtab/` may call only `bookmarks.tree` and `bookmarks.children`, and only for the bookmarks bar
or folders inside it (403 otherwise; `bookmarks.tree` defaults to `root: 1` there).

Ids are positive integers (`1` = Bookmarks bar, `2` = Other bookmarks, `3` = Mobile bookmarks). Unknown keys are
ignored; every listed key is type- and range-checked (400 on failure). Errors: 400 bad args, 403 not allowed for
this page, 404 unknown/deleted node, 409 not allowed (roots, a folder into its own subtree, deeper than 64 levels),
500 storage error.

## Commands

| Command | Args | Reply | Callers |
|---|---|---|---|
| `bookmarks.tree` | `{root?: id, foldersOnly?: bool, depth?: 0..64}` | `{roots: TreeNode[]}` | sidebar, `veyra://bookmarks`, `veyra://newtab` (bar only) |
| `bookmarks.children` | `{id: id}` (a folder) | `{folder: Node, items: Node[], path: Node[]}` | sidebar, `veyra://bookmarks`, `veyra://newtab` (bar only) |
| `bookmarks.lookup` | `{url: string ≤ 8192}` | `{bookmarked: bool, bookmarkable: bool, url?: string, items: Node[]}` | sidebar, `veyra://bookmarks` |
| `bookmarks.search` | `{query: string ≤ 512, limit?: 1..500 (100)}` | `{items: Node[]}` | sidebar, `veyra://bookmarks` |
| `bookmarks.deleted` | `{}` | `{items: Node[], retentionDays: 30}` | sidebar, `veyra://bookmarks` |
| `bookmarks.add` | `{type?: "url" \| "folder", parentId?: id (default folder\*), index?: -1..1e6, title?: string ≤ 4096, url?: string ≤ 8192}` | `{id: number}` | sidebar, `veyra://bookmarks` |
| `bookmarks.update` | `{id: id, title?: string ≤ 4096, url?: string ≤ 8192}` (at least one) | `{ok: true}` | sidebar, `veyra://bookmarks` |
| `bookmarks.move` | `{ids: id[1..1000], parentId: id, index?: -1..1e6}` | `{ok: true}` | sidebar, `veyra://bookmarks` |
| `bookmarks.remove` | `{ids: id[1..1000]}` | `{removed: number[]}` | sidebar, `veyra://bookmarks` |
| `bookmarks.restore` | `{ids: id[1..1000]}` | `{restored: {id: number, parentId: number}[]}` | sidebar, `veyra://bookmarks` |
| `bookmarks.purge` | `{ids: id[1..1000]}` | `{purged: number}` | sidebar, `veyra://bookmarks` |
| `bookmarks.sort` | `{id: id, by?: "title" \| "url" \| "newest" \| "oldest"}` | `{ok: true}` | sidebar, `veyra://bookmarks` |
| `bookmarks.open` | `{ids: id[1..100], where?: "tab" \| "background" \| "current" \| "window"}` | `{ok: true}` | sidebar, `veyra://bookmarks` |
| `bookmarks.keywords` | `{}` | `{items: {id: number, keyword: string}[]}` (live bookmarks, by keyword) | sidebar, `veyra://bookmarks` |
| `bookmarks.setKeyword` | `{id: id (a bookmark), keyword: string ≤ 64}` (`""` removes it) | `{ok: true}`; 400 invalid keyword or a folder, 409 another bookmark has it | sidebar, `veyra://bookmarks` |

Keywords (OMN-006, schema v2 table `keywords`): typed in the address bar, a bookmark keyword opens the bookmark
(`news`), or searches when the bookmark's URL contains `%s` (`mdn flexbox` with
`https://developer.mozilla.org/search?q=%s`). Same rules as engine keywords ([search.md](search.md)): normalized to
lowercase, `a-z 0-9 . - _`, 1..32, never a local host name or a number. One bookmark per keyword (deleted bookmarks
keep theirs until purged, so Restore brings it back). Engine keywords win over bookmark keywords on the same word.
The feature hands the keywords of live bookmarks to the address bar (`FeatureHost::SetSearchKeywords("bookmarks")`)
at start and after every change. The manager edits the keyword in the bookmark's edit dialog.

Details:

- `bookmarks.tree`: without `root`, the three roots in order. `foldersOnly` leaves bookmarks out (folder pickers);
  `childCount` still counts them. `depth` 0 = whole tree, 1 = the root(s) and their children only.
- `bookmarks.children`: `path` lists the folder's ancestors from the root down (breadcrumbs), without the folder.
- `bookmarks.lookup`: the URL is canonicalized (as the address bar shows it) and matched exactly. `bookmarkable`
  is false for URLs that can never be bookmarked (about:, chrome:, data:, javascript:, ...); `items` lists every
  live bookmark with that URL (a URL may be bookmarked in several folders).
- `bookmarks.search`: every whitespace-separated word must appear in the title or URL (ASCII case-insensitive,
  `%`/`_` literal). Folders match by title. Roots and deleted nodes never match.
- `bookmarks.add`: `type` defaults to `"url"`. URLs typed without a scheme get `https://`; after
  canonicalization only http, https, file, ftp and `veyra://<internal page>/` URLs are accepted (never
  javascript:, data:, blob:, the sidebar). An empty title becomes the URL (bookmarks) or "New folder" (folders).
  `index` -1 or past the end appends.
- `bookmarks.update`: `url` only for bookmarks; same URL rules as `add`. Roots: 409.
- `bookmarks.move`: moves the ids as one block, in the given order, so that the block starts where the child
  currently at `index` is (index counted **before** the move; -1 or past the end appends). Ids inside another moved
  folder move with it. Any invalid id fails the whole call and nothing changes.
- `bookmarks.remove`: moves nodes (with their subtrees) to Recently deleted, kept 30 days. `removed` = the ids
  that became entries (ids inside another removed folder are left out): pass them to `bookmarks.restore` to undo.
- `bookmarks.restore`: puts entries back at their old parent and index; if that folder is gone or deleted, at the
  end of Other bookmarks (`parentId` in the reply says where).
- `bookmarks.deleted`: also purges entries older than 30 days first. `childCount` of a deleted folder counts the
  children deleted with it.
- `bookmarks.purge`: permanently deletes Recently deleted entries (only entries; live ids give 404). The GUIDs
  are kept as tombstones for sync (90 days).
- `bookmarks.sort`: `title` = folders first, then by name; `url` = folders first (by name), then by URL;
  `newest` / `oldest` = by creation time. Reorders the folder's direct children only.
- `bookmarks.open`: opens bookmarks (folders and deleted ids are skipped; 404 if nothing is left). `tab` (default):
  the first in a foreground tab, the rest in background tabs; `current`: exactly one id, in the calling tab (the
  sidebar: the active tab); `window`: all in one new window. Internal pages (`veyra://history/`) open too.

\* Default folder (`bookmarks.add` without `parentId`, Ctrl/Cmd+D): the Bookmarks bar (1) while the bookmarks bar
is shown (pref `bookmarks.showBar`, TB-004), else Other bookmarks (2).

## Sidebar: Favorites (BMK-001, BMK-007)

The sidebar calls bookmarks "favorites" (roots: Favorites bar, Other favorites); the data and commands are the ones
above. The star (`src/components/bookmarks/BookmarkStar.svelte`) adds the page (`bookmarks.add` without `parentId`)
and opens its editor (`bookmarks.update`, `.move`, `.remove`). Its Favorites popover (`FavoritesPopover.svelte`, opened
by a right-click on the star, the editor's list button, or a click where the page cannot be a favorite) uses
`bookmarks.tree {depth: 1}`, `.children`, `.search`, `.open`, `.remove` / `.restore` (Undo), and `settings.getAll` /
`settings.set {key: "bookmarks.showBar"}` for its "Show favorites bar" switch. No new commands.

## Bookmarks bar (TB-004)

The windows show the Bookmarks bar folder (id 1) in a native bar above the page while the per-profile pref
`bookmarks.showBar` is on (default off). It is toggled by Ctrl/Cmd+Shift+B, the command palette's "Show or hide
bookmarks bar" (window command `bookmarksBar.toggle`) and the settings page (`settings.set` with
`{key: "bookmarks.showBar", value: bool}`). The feature hands the folder's live contents to the windows after start
and after every write (`FeatureHost::SetBookmarksBar`; at most 8 folder levels, 500 entries per folder, 5000 in
all); no bridge command or event is involved. The bar's Delete runs `bookmarks.remove` on behalf of the window
(sidebar rights); Edit opens `veyra://bookmarks/#<folder id>`.

## Events

| Event | Data | When |
|---|---|---|
| `bookmarks.changed` | `{}` | after any successful write (also after Ctrl+D added a bookmark and after expired entries were purged) |
| `bookmarks.editRequested` | `{id: number, created: bool}` | Ctrl+D: the active page was bookmarked in the default folder\* (`created`), or was already bookmarked (nothing changed); the sidebar shows the bookmark editor for `id` |

## Shortcuts

- Ctrl/Cmd+D: bookmark the active tab in the default folder\*; if its URL is already bookmarked, nothing is written.
  Either way `bookmarks.editRequested` is broadcast. Pages that can never be bookmarked are ignored.
- Ctrl/Cmd+Shift+O: opens `veyra://bookmarks/` in a new foreground tab.
- Ctrl/Cmd+Shift+B: shows or hides the bookmarks bar (window command `bookmarksBar.toggle`).

## Types

```ts
type Node = {
  id: number;
  guid: string;          // Stable RFC 4122 v4 GUID (roots: fixed GUIDs, same on every device)
  parentId: number;      // 0 for roots. Deleted entries: the folder they were deleted from
  index: number;         // Position in the parent (deleted entries: position before delete)
  type: 'url' | 'folder';
  title: string;
  url?: string;          // Bookmarks only
  created: number;       // ms since epoch
  modified: number;      // ms since epoch (title/url edits, moves)
  deleted?: number;      // ms since epoch, Recently deleted entries only
  root?: 'bar' | 'other' | 'mobile';
  childCount?: number;   // Folders only: live children
};
type TreeNode = Node & { children?: TreeNode[] };  // children on folders (cut off by `depth`/`foldersOnly`)
```
