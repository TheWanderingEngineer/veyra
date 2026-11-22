# search bridge

Search engines, address-bar keywords and remote search suggestions of a profile. Code: `app/features/search/`
(engine catalog, storage and validation in `core/search_engines.h`; suggestion privacy rules, request URL and reply
parsing in `core/suggest.h`; the fetch in `suggest_fetcher.h`). Keyword resolution at Enter is in
`app/core/url_input.h` (authoritative; the sidebar only shows the chip). Requirements: OMN-003, OMN-005, OMN-006,
OMN-007, OMN-010 (sidebar only), INC-005.

| Command | Args | Reply | Callers |
|---|---|---|---|
| `search.keywords` | `{}` | `{keywords: Keyword[]}` | sidebar |
| `search.suggest` | `{text: string 1..512 bytes, keyword?: string ≤ 64}` | `{items: string[], status, engine}` | sidebar |
| `search.getEngines` | `{}` | `Settings` | sidebar, `veyra://settings` |
| `search.setDefault` | `{id: string ≤ 64}` (an engine id) | `Settings` | sidebar, `veyra://settings` |
| `search.setKeyword` | `{id, keyword: "" \| keyword}` (built-in or custom engine) | `Settings` | sidebar, `veyra://settings` |
| `search.addEngine` | `{name, keyword?, url, suggestUrl?}` (strings ≤ 4096 bytes) | `{engine: Engine}` | sidebar, `veyra://settings` |
| `search.updateEngine` | `{id, name, keyword?, url, suggestUrl?}` (custom engines only) | `{engine: Engine}` | sidebar, `veyra://settings` |
| `search.removeEngine` | `{id}` (custom engines only) | `Settings` | sidebar, `veyra://settings` |
| `search.setSuggest` | `{enabled?: boolean, private?: boolean}` (at least one) | `Settings` | sidebar, `veyra://settings` |

| Event | Data | When |
|---|---|---|
| `search.changed` | `{}` | after any change of a `search.*` pref (default engine, engines, keywords, suggestion switches) |

Types:

- `Engine = {id, name, keyword, url, suggestUrl, builtin, siteSearch, isDefault}`. `url` / `suggestUrl` contain
  `{q}` (built-in) or `%s` (custom) where the encoded query goes; `suggestUrl` is `""` when the engine has no
  suggestion endpoint. Built-in ids: `brave`, `duckduckgo`, `startpage`, `ecosia`, `kagi`, `google`, `bing`
  (general), `youtube`, `wikipedia`, `github` (`siteSearch: true`). Custom ids: `custom-<n>`.
- `Settings = {defaultId, engines: Engine[], suggest: {enabled, private}, maxCustom: 50}`. `engines`: built-ins
  in settings order, then custom engines.
- `Keyword = {keyword, name, search: boolean, source: "engine:<id>" | "bookmark:<id>"}`: every keyword of the
  profile in matching order (engines first; on a shared word the engine wins). `search: false` is a plain bookmark
  keyword (typing it alone opens the bookmark; no chip).
- `search.suggest` `status`: `ok` (items may be empty), `cancelled` (a newer request of the same window replaced
  it), `error`, `timeout`, or why nothing was sent: `disabled`, `private`, `no-endpoint`, `empty`, `too-long`,
  `navigation`, `local`, `no-engine`. `engine` is the engine's name.

## Keywords (OMN-006)

Default keywords: `b` Brave Search, `d` DuckDuckGo, `sp` Startpage, `eco` Ecosia, `kagi` Kagi, `g` Google, `bing`
Bing, `yt` YouTube, `w` Wikipedia, `gh` GitHub. Every engine's keyword can be changed or removed
(`search.setKeyword`; built-in overrides are stored in `search.keywords`); custom engines and bookmarks
(`bookmarks.setKeyword`, [bookmarks.md](bookmarks.md)) can have one.

Rules (`app/core/url_input.h`, unit tested in `tests/unit/omnibox_keywords_test.cc`):

- `<keyword> <query>` searches with that engine (or a bookmark whose URL contains `%s`): `yt cats`.
- A keyword alone is not a keyword search (`yt` searches the default engine for "yt"); a plain bookmark keyword
  alone opens the bookmark, unless the word is itself a navigation (a host name).
- Keywords are 1..32 characters of `a-z 0-9 . - _` (stored lowercase, matched case-insensitively), never a number
  or IPv4-like word, never `localhost`, `*.localhost`, `*.local`, `*.test`, `*.internal` (OMN-015), and never one of
  the palette prefixes `> @ * # ? /` (KEY-004). Text with a scheme (`https://…`) and anything without whitespace
  after a valid keyword stay ordinary input, so typed URLs, `localhost:3000`, IPs and `.test` hosts always navigate.
- In the sidebar, Tab or Space right after an exact search keyword enters keyword mode: a chip with the engine
  name ("YouTube") before the field, which then holds only the query (placeholder "Search YouTube"). Enter sends
  `nav.go {text: "<keyword> <query>"}`; Backspace at the start of the query leaves keyword mode with the keyword back
  in the field; Escape (twice) resets the field.

## Remote suggestions (OMN-003, OMN-007, INC-005)

Fetched by the browser process (`CefURLRequest` on the profile's request context; for a private window the
private in-memory context), never by the sidebar page itself (its CSP has `connect-src 'none'`).

- Sent only when suggestions are on for the window kind: `search.suggest` (normal windows, default **on**,
  requirements 16.1) or `search.suggestPrivate` (private windows, default **off**), and only for engines with a
  `suggestUrl`.
- Never sent for text that is a navigation (URL, host, `localhost`, IP, `.test`/`.local`/`.internal`, `about:` or
  any `scheme:` word) or that starts with `=` (a calculation answered locally, OMN-010).
- The engine is the keyword's engine in keyword mode, or when the text starts with an engine keyword and a query
  (`yt cats` asks YouTube's engine for "cats" only); a bookmark keyword search asks nobody; otherwise the default
  engine.
- One request per window: each call replaces (cancels) the window's previous one, and waits 150 ms before it is
  sent (debounce). Timeout 3 s. No cookies or stored credentials, no HTTP cache, redirects refused, reply ≤ 64 KB.
- Reply format: OpenSearch suggestions JSON (`["query", ["s1", "s2", …], …]`); at most 6 distinct suggestions,
  each ≤ 256 bytes without control characters.
- Endpoints: [NETWORK_ENDPOINTS.md](../NETWORK_ENDPOINTS.md) R4.

## Settings page

`veyra://settings/#search` (palette command "Manage search engines", id `search.manage`, opens it; the
engine list's heading is `#search-engines` once the lazy section has loaded): default engine, the two suggestion switches, every engine with an editable keyword, and
add/edit/remove for custom engines (name, keyword, search URL with `%s`, optional suggestion URL). Lazy chunk
`ui/src/pages/settings/SearchSection.svelte`.

Validation (`core/search_engines.h`): name 1..64 bytes of UTF-8 without control characters; keyword as above and
not used by another engine; URLs `http://` or `https://` with a host (no `%`, `{` or `@` in it), no whitespace,
≤ 2048 bytes, containing `%s`. At most 50 custom engines. Removing the default engine makes Brave Search the
default again.

Errors: 400 bad arguments / invalid value (message names the field), 403 not allowed for this page, 404 unknown
command, 503 feature not started.

## Private windows (INC-005)

No remote suggestions unless "Search suggestions in private windows" is on. History suggestions read the profile's
history like other browsers (`history.suggest`), but nothing typed or visited in a private window is written: the
history feature records no visits or typed counts for private tabs (INC-001), and Shift+Delete in a private window
deletes from the profile's history like it would in a normal window. Sync and AI do not exist yet; the omnibox
calls neither.
