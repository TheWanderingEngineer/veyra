# readinglist bridge

Reading list (RL-001..003) and reader view (PG-006). Feature: `app/features/readinglist/readinglist_feature.cc` (one
per profile); store `readinglist.db` in the profile folder (`core/reading_list_store.*`); sync adapter
`app/features/sync/collections/core/readinglist_sync.*` (collection `readinglist_<sync id>`, SYNC_PROTOCOL 13 / 13.1).

Callers: the sidebar (everything), `veyra://reader` (the reader commands below), `veyra://newtab` and
`veyra://palette` (`list`, `open`; the new tab's widget also `showPanel`). **Private windows**: the reader works (`prefs`, `setPrefs`, `article` with a token,
`openLink`, `exit`, `toggleReader`, `tabState`); everything that reads or writes the list answers 403 there, and no
offline copy is ever made from a private tab. URLs, titles and article text are never logged.

Commands (Win/Mac shortcuts): `readinglist.add` "Add page to reading list" (Ctrl/Cmd+Shift+D), `readinglist.show`
"Reading list" (Ctrl/Cmd+Shift+L), `readinglist.reader` "Reader view" (F9 / Cmd+Alt+R). The page context menu has
"Add page to reading list", "Add link to reading list" and "Open in reader view" (normal windows only).

| Command | Args | Reply | Notes |
|---|---|---|---|
| `readinglist.list` | `{}` | `{items: Item[]}` | newest first |
| `readinglist.add` | `{tabId: int}` or `{url: string ≤ 4096, title?: string}` | `Item & {created: bool}`; 400 / 403 private tab | a tab: its title, site, excerpt, reading time and lead image are read from the page, and an offline copy is kept; a URL: only what is given (the rest is filled in when it is opened). Adding again keeps the item (`created: false`) |
| `readinglist.remove` | `{id}` | `{ok: true}` | writes a tombstone (synced); the offline copy goes |
| `readinglist.setRead` | `{id, read: bool}` | `{ok: true}` | |
| `readinglist.setProgress` | `{id, permille: 0..1000}` | `{ok: true}` | moves under 5 ‰ are not stored; sends no `changed` event |
| `readinglist.setInfo` | `{id, title?, site?, excerpt?, leadImage?, minutes?, lang?, dir?}` | `{ok: true}` | the reader's better extraction; empty fields keep the old value |
| `readinglist.open` | `{id, reader?: bool, disposition?: 'current' \| 'background' \| 'tab'}` | `{ok: true}`; 404 | `reader` with an offline copy: `veyra://reader/?id=<id>`; without one: the page opens, its copy is kept on load, then the tab switches to the reader |
| `readinglist.toggleReader` | `{tabId}` | `{ok: true}`; 400 not a web page / 409 page not ready | web page → its reader view; reader view → back to the page |
| `readinglist.tabState` | `{tabId}` | `TabState` | |
| `readinglist.article` | `{t: token}` or `{id}` | `Article`; 404 expired / unknown | reader page only |
| `readinglist.saveReader` | `{t}` | `Item & {created}`; 404 | "Save" in a live-page reader (not private) |
| `readinglist.openLink` | `{url: http(s), disposition?: 'current' \| 'tab' \| 'background' \| 'window'}` | `{ok: true}`; 400 | links in the article |
| `readinglist.exit` | `{}` | `{ok: true}`; 404 | the calling reader tab goes back to the page |
| `readinglist.showPanel` | `{}` | `{ok: true}` | the new tab widget's "Show all": sends `readinglist.showPanel` `{open: true}` to the calling window |
| `readinglist.prefs` | `{}` | `Prefs` | |
| `readinglist.setPrefs` | any part of `Prefs` | `Prefs` | out-of-range values are clamped or ignored; broadcasts `readinglist.prefs` |

| Event | Data | When |
|---|---|---|
| `readinglist.changed` | `{}` | the list changed (here or from sync) |
| `readinglist.tab` | `TabState` | a tab of that window loaded, was activated or its saved / readerable state changed |
| `readinglist.added` | `Item & {created, windowId}` | saved from that window's context menu, shortcut or tab menu: the sidebar shows a toast |
| `readinglist.showPanel` | `{open?: bool}` | `readinglist.show`: that window's sidebar opens or closes the sheet; with `open` (command `readinglist.showPanel`) it only opens it |
| `readinglist.prefs` | `Prefs` | reader look changed: every open reader follows |

Types:

```ts
type Item = { id: string;            // 32 hex: SHA-256("readinglist:" + normalized URL), first 16 bytes
              url: string; title: string; site: string; excerpt: string; leadImage: string;
              minutes: number; lang: string; dir: '' | 'ltr' | 'rtl';
              read: boolean; permille: number; addedMs: number; readMs: number;
              offline: boolean };    // an offline copy is kept on this device
type TabState = { tabId: number; windowId: number; reader: boolean; readerable: boolean; minutes: number;
                  canSave: boolean; saved: boolean };
type Article = { url: string; html: string;   // page HTML (token) or the offline copy (id; '' when there is none)
                 title: string; site: string; lang: string; dir: string;
                 private: boolean; offline: boolean; saved: boolean; savedMs?: number; item?: Item };
type Prefs = { theme: 'system' | 'light' | 'sepia' | 'dark'; font: 'serif' | 'sans';
               size: number /* 15..28 px */; width: 0 | 1 | 2; spacing: 0 | 1 | 2; align: 'start' | 'justify' };
```

## Reader view: why `veyra://reader`

The reader is Veyra's own internal page, not something drawn inside the web page:

- **No page scripts.** The article is shown by a trusted page under a strict CSP (`script-src 'self'`,
  `connect-src 'none'`, `img-src 'self' data: https:`, `form-action 'none'`). The site's own scripts, trackers and
  overlays never run, and the site cannot see or change the reader.
- **Readability runs isolated.** The page's HTML (a snapshot taken through CEF `GetSource`, no DevTools) goes to the
  reader page, which parses it with `DOMParser` into an inert document (no scripts run, no resources load), runs
  Mozilla Readability 0.6.0 on it, then copies only allowed elements and attributes into the view.
- **Same page for live pages and offline copies.** `?t=<token>` shows a snapshot of the current tab (held in memory,
  at most 12, also in private windows); `?id=<item>` shows a saved item from its offline copy, so it opens with
  the network off.
- **Normal navigation.** Back leaves the reader; links open like links (Ctrl/middle-click: new tab).

Offline copies: the cleaned article HTML of pages saved from a tab (at most 2 MB each, 200 MB per profile, least
recently opened evicted first), never synced. Images in a copy load from the web when online; offline they are hidden.
