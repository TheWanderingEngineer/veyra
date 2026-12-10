# Dashboard (WRK-005): bridge contract and data

The Dashboard is a workspace tab page (`veyra://dashboard/?id=<docId>`, `ui/dashboard.html`,
`ui/src/pages/dashboard/`; the document rules are in [workspace.md](workspace.md)): a grid of widgets with an
editable name. Its document's `data` is `DashData` (below). The page has no network of its own (strict CSP,
`connect-src 'none'`): everything from the web goes through `dashboard.fetch`, done by the browser
(`app/features/dashboard/`, the pure rules in `core/dashboard_fetch.*`, unit tested in
`tests/unit/dashboard_fetch_test.cc`).

## Privacy

- Requests go **only** to addresses the user typed into a widget (a page to watch, a feed, a JSON address, quick
  links' sites for their icons, a feed item's picture) or to the fixed services of three widgets:
  Weather `api.open-meteo.com` (and `geocoding-api.open-meteo.com` while searching a place), Currencies
  `api.frankfurter.dev`, Crypto `api.coinbase.com`. A dashboard with none of these widgets makes no request. The
  picker, the widget's settings and the starter layouts name these services before anything is added.
- No cookies, no stored credentials (`UR_FLAG_ALLOW_STORED_CREDENTIALS` is never set): a site's `Set-Cookie` is
  dropped and nothing is sent; no HTTP cache (`UR_FLAG_DISABLE_CACHE`). Shields' filter lists apply (each address,
  every redirect hop, checked as a third-party request at the Shields level of the profile); a blocked address
  never leaves the browser.
- The browser fetches the HTML of a watched page **without running it**; the page reads it with `DOMParser`
  (scripts never run, nothing it links is loaded). Prices are display only: Veyra never trades or connects wallets.
- Private windows: `dashboard.notify` is refused; documents are the profile's (workspace.md).

## Commands (only from `veyra://dashboard/`)

The sidebar and every other page get `403` for all three.

| Command | Args | Reply |
|---|---|---|
| `dashboard.fetch` | `{url: string, kind: 'text' \| 'json' \| 'feed' \| 'image'}` | `{status, url, type, body, fetchedMs, nextMs, cached}` |
| `dashboard.open` | `{url: string, background?: boolean}` | `{ok: true}`: opens an http(s) address in a new tab (after the dashboard's); background with Ctrl/Cmd or the middle button |
| `dashboard.notify` | `{widget: string, title: string, text: string}` | `{ok: true}`: a line in the window's notice bar "Dashboard · <title>: <text>" with **Show** (activates the dashboard's tab) |

`dashboard.fetch`:

- **Addresses**: `http:` and `https:` only (no `file:`, `veyra:`, `chrome:`, `data:`, `javascript:`, `ftp:`), no
  user name or password in the address, at most 4096 bytes; the fragment is dropped. Local addresses (loopback,
  private and link-local ranges, `.local`, `.lan`, `.internal`, `.home.arpa`, single-label names) may be typed by
  the user (a router's status page), but a **public site may not redirect to a local address** (`403`).
- **Redirects**: followed by the browser, at most 5 (`508` after), each hop checked again (scheme, Shields).
  `url` in the reply is the final address.
- **Answer**: status 200-299 (else `502` "the site answered 404"); at most 2 MiB of text (`413`), 512 KiB for
  pictures; a timeout of 15 s (`504`). `text`, `json`, `feed`: any text type (HTML, XML, JSON, plain), converted to
  UTF-8 (BOM, UTF-16, `charset=` of the header or the document, Latin-1/cp1252; invalid bytes become U+FFFD);
  binary types and bodies that look binary are refused (`415`). `image`: PNG, JPEG, GIF, WebP, ICO, BMP or AVIF by
  their first bytes (never SVG), returned as a `data:` URL in `body`.
- **Reuse**: an answer is reused for 60 s (pictures 1 h): asking again sooner returns the same reply with
  `cached: true`; `nextMs` says when a new request can bring something new. Requests in flight for the same address
  are joined. A cache of 256 answers / 24 MiB in memory, nothing on disk.
- **Rate limit**: at most 30 new requests a minute per dashboard (60 for pictures), else `429` "this dashboard asked
  too often; trying again in N s".
- **Errors**: `400` bad address or kind, `403` Shields / redirect to a local address / not the dashboard page,
  `413` too big, `415` not text / not a picture, `429` rate limit, `502` network error or the site's error status,
  `503` closing, `504` timeout, `508` too many redirects. The message is for people; widgets show it.

`dashboard.notify`: at most 12 an hour per dashboard (`429`); title and text are cut to one line each.

Test switch (test builds only, `VEYRA_TEST_HOOKS`): `--veyra-test-dashboard-fast` reuses answers for 1 s instead of
60 s (the end-to-end test changes its fixture pages between checks).

Other commands the page uses: `workspace.*` (its document, `workspace.alarm`), `meters.sample` (MEM-008, also allowed
for this host) and `readinglist.list` / `readinglist.open` / `readinglist.showPanel` (RL-001, also allowed).

## Document data (`data.v = 1`)

```ts
interface DashData { v: 1; widgets: Widget[] }      // at most 60 widgets
interface Widget {
  id: string;          // [0-9a-z]{1,16}, unique
  type: string;        // a kind below; an unknown kind (a newer Veyra) is kept untouched and shown as "needs a newer version"
  x: number; y: number; w: number; h: number;      // grid cells: 12 columns, rows of 72 px; no overlaps
  title: string;       // the name the user gave it ("" = the kind's name), at most 60 characters
  cfg: object;         // settings and content, per kind (ui/src/pages/dashboard/schema.ts normalizeCfg)
  cache: object;       // what a live widget showed last (at most 64 KB): paints at once, detects changes; never undone
}
```

Every load validates the data (`schema.ts`): unknown fields dropped, sizes within the kind's limits, addresses
http(s) only, overlapping widgets moved below. Kinds and their `cfg`:

| Kind | `cfg` | Web |
|---|---|---|
| `clock` | `tz`, `hour12` auto/12/24, `seconds`, `style` digital/analog, `zones` [{label, tz}] ≤ 8 | — |
| `calendar` | `weekStart` auto/mon/sun/sat | — |
| `countdown` | `label`, `target` "YYYY-MM-DD[THH:MM]" | — |
| `notes` | `html` (a small subset: bold, italic, underline, strike, lists, paragraphs, line breaks; no attributes; ≤ 64 KB) | — |
| `todo` | `items` [{id, text, done}] ≤ 300, `hideDone` | — |
| `links` | `items` [{id, url, title, icon (a small data: picture)}] ≤ 48, `icons` | each site's `/favicon.ico` once |
| `watch` | `url`, `selector`, `mode` text/number/image, `notify` off/change/below/above/contains, `threshold`, `refreshMin` ≥ 1 | the page |
| `feed` | `url` (a feed or a page that names one), `feedUrl` (found), `count`, `images`, `refreshMin` ≥ 5 | the feed (pictures if on) |
| `json` | `url`, `path` ("data.items[0].price"), `prefix`, `suffix`, `decimals`, `refreshMin` ≥ 1 | the address |
| `weather` | `place` {name, region, lat, lon}, `units` metric/imperial, `show` hours/days | Open-Meteo every 30 min |
| `currency` | `base`, `targets` ≤ 8, `amount` | Frankfurter every 2 h |
| `crypto` | `coins` ≤ 8, `fiat`, `refreshMin` | Coinbase spot, every 5 min |
| `meters` | — | — (Veyra's own CPU, memory, network) |
| `readinglist` | `count` | — |

## Refresh rhythm

Live widgets check when the page loads, then every `refreshMin` while the dashboard is **visible**; while hidden at
most every 30 min (Chromium also throttles hidden pages); at once when it becomes visible again if a check is due,
when the network comes back, on the toolbar's Refresh (all of them) and on a widget's own "Refresh now" (that one:
the page's `dash:refresh` DOM event carries the widget id; no id means all). The browser's 60 s reuse and the
rate limit cap what any setting can ask for.

## Removing and arranging (the page, no bridge)

Every card has an options button in its top corner (shown on hover or focus, always on touch screens; the header
row keeps that corner free, so it never covers a title): Settings, Refresh now (live widgets) and Remove. Delete on
the focused button removes the card too. In edit mode each card has a bar with its name, Settings and Remove; arrow
keys move the focused card, Shift+arrows resize it, Delete removes it, Enter opens its settings. Every remove can
be undone from the notice or with Ctrl/Cmd+Z (also after leaving edit mode). The settings sheet has "Remove widget".
`tests/workspace/dashboard_cdp.mjs` checks each path, and its `look` phase walks every visible text on both pages
(light and dark) with `tests/workspace/layout_check.mjs`: no text nearer than 8 px to the side of its background
box, under a control, or over other text.

**Background watching**: when a "Watch a page" widget has a notice rule, the page sets `workspace.alarm` every 15 min:
the alarm keeps the tab awake (it is never put to sleep) and refreshes the widgets, so a price drop can send a
notice while you are elsewhere. Without a notice rule nothing runs in the background.

## Watch a page: choosing the part

The settings load the page through `dashboard.fetch` and show a **cleaned copy** (the page's text and pictures only,
rebuilt from plain elements; no scripts, styles or links run). The part is chosen by **Find text** (type what you
see, e.g. the price), **Pick on the page** (click it in the copy) or a **CSS selector**; Veyra makes a sturdy
selector (stable ids and classes, `:nth-of-type` where siblings look alike, shortened while it stays unique). A
script-built page (prices filled in by JavaScript) may not have the value in its HTML: the settings say so when
nothing is found, and "Live number" with the site's JSON address is the better tool then.
