# history bridge

Feature: `app/features/history/` (store: `core/history_store.h`, database `<profile>/Veyra/history.db`).
Every argument is validated in C++; a bad argument fails with code 400 and a short message, a storage
failure with 500. Strings are UTF-8; times are milliseconds since the Unix epoch (UTC). Unknown extra
keys are ignored.

| Command | Args | Reply | Callers |
|---|---|---|---|
| `history.suggest` | `{text: string ≤ 512 bytes, limit?: 1..20 (default 8)}` | `{items: Suggestion[], inline: Inline \| null}` | sidebar |
| `history.search` | `{query?: string ≤ 512 (default "": everything), before?: number 0..1e15, beforeId?: integer ≥ 0, limit?: 1..200 (default 100)}` | `{items: Visit[], next: Cursor \| null}` | sidebar, `veyra://history` |
| `history.topSites` | `{limit: 1..24}` (required) | `{items: TopSite[]}` | sidebar, `veyra://newtab` |
| `history.delete` | `{url: string 1..8192}` | `{ok: true}` | sidebar, `veyra://history` |
| `history.deleteVisits` | `{ids: integer[] (1..500 items, each ≥ 1)}` | `{ok: true}` | sidebar, `veyra://history` |
| `history.deleteRange` | `{from: number 0..1e15, to: number 0..1e15, hostLists?: boolean}`, `from ≤ to`, both inclusive; `hostLists: true` (the time-range dialogs) also clears Chromium's host lists at the next start and the certificate-warning exceptions now (PRIV-022, [settings.md](settings.md) "Clear browsing data") | `{ok: true}` | sidebar, `veyra://history`, `veyra://settings` |
| `history.deleteHost` | `{host: string}` (host or URL; normalized, see below) | `{ok: true}` | sidebar, `veyra://history` |
| `history.clearAll` | `{}` (also clears Chromium's host lists at the next start and the certificate-warning exceptions now (PRIV-022, [settings.md](settings.md) "Clear browsing data")) | `{ok: true}` | sidebar, `veyra://history`, `veyra://settings` |
| `history.getSettings` | `{}` | `{retentionDays: number, excludedHosts: string[]}` | sidebar, `veyra://history`, `veyra://settings` |
| `history.setRetention` | `{days: 0..36500}` (0 = keep forever) | `{ok: true}` (prunes right away) | sidebar, `veyra://settings` |
| `history.addExcludedHost` | `{host: string}` | `{ok: true}` | sidebar, `veyra://history`, `veyra://settings` |
| `history.removeExcludedHost` | `{host: string}` | `{ok: true}` | sidebar, `veyra://history`, `veyra://settings` |

| Event | Data | When |
|---|---|---|
| `history.changed` | `{}` | after any write (visit recorded, title changed, delete, settings); bursts are coalesced to one event per 250 ms |

Types:

- `Suggestion = {url: string, title: string, visitCount: number, typedCount: number, lastVisit: number}`, best
  first. `title` may be empty (show the URL).
- `Inline = {completion: string, url: string}`: inline autocomplete (OMN-002). `completion` is the text to append
  to what the user typed (`"hub.com"` for `"git"`); `url` is what Enter opens (the site root
  `https://github.com/` when the input has no `/`, else the full URL). `null` when there is nothing to complete,
  when the input contains a space, or ends with whitespace. When present, `items[0]` is the row the completion
  came from (with a host-only completion its URL may be a deeper page of that site than `inline.url`).
- `Visit = {id: number, url: string, title: string, time: number}`, newest first. `id` identifies the visit for
  `history.deleteVisits`.
- `Cursor = {before: number, beforeId: number}`: pass both back to get the next page. `before` alone means
  "strictly older than this time".
- `TopSite = {url: string, title: string, visitCount: number}`: the most frecent URLs visited in the last 90 days,
  one per host (`www.` folded), best first.

Notes:

- **Matching.** `suggest` matches the typed text as a prefix of the URL without scheme and `www.`, and (for input
  of 3+ characters or several words) every word as a prefix of a word in the title or URL (FTS5,
  accent-insensitive). `search` uses the word matching only. FTS syntax in the input has no effect.
- **Ranking (frecency).** `(visitCount + 2 × typedCount) × recency`, recency 100 / 70 / 50 / 30 / 10 for a last
  visit within 4 / 14 / 31 / 90 days / older. URL-prefix matches count 4× (3× when the input has a `/`), site
  roots another 1.5×.
- **Hosts** (`deleteHost`, `addExcludedHost`, `removeExcludedHost`) accept `example.com`, `Example.COM.`,
  `localhost:3000` or a full URL; the host part is lowercased. Invalid input (spaces, quotes, ...) fails with 400.
  Deleting or excluding a host includes its subdomains (`example.com` covers `www.example.com`, not
  `badexample.com`).
- **What is recorded.** Committed main-frame `http:`, `https:` and `file:` URLs, except reloads, URLs with embedded
  credentials, URLs over 8 KB and excluded hosts. `veyra:`, `about:`, `chrome:`, `devtools:`, `data:`, `blob:`,
  `chrome-extension:` and every other scheme are never recorded. Titles come from the tab's title updates.
- **Retention.** Visits older than `retentionDays` (default 365) are pruned at startup, every 6 hours and when the
  setting changes (HIS-004).
- **Deletes** overwrite the removed rows on disk (`secure_delete`) and truncate the WAL.
- Opening an entry from `veyra://history` uses the core page commands `nav.go {text: url}` (same tab) and
  `tabs.new {url, background?}`.
- Ctrl+H (Cmd+Y on macOS, where Cmd+H hides the app) opens `veyra://history/` in a new foreground tab.
