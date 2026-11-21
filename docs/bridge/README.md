# Feature bridge commands and events

The sidebar's core protocol is in `ui/BRIDGE.md`. Every feature documents its own commands and events in
`docs/bridge/<feature>.md`, using the format below. Architecture: `docs/adr/0010-feature-plugins-and-internal-pages.md`.

## Rules

- Envelope: `{"v":1,"cmd":"<feature>.<command>","args":{...}}`, same as the core protocol.
- Replies are JSON. A command that returns nothing replies `{"ok":true}`; errors use the router's failure
  path with an HTTP-like code (400 bad args, 403 not allowed for this page, 404 unknown, 500 storage error).
- Validate every argument in C++ (types, lengths, ranges). Pages and the sidebar validate every reply.
- Events: `{"event":"<feature>.<what>","data":{...}}`, sent to the sidebar of every window and to every
  internal page that called `events.subscribe`. Keep events small ("history.changed" with no payload is
  fine: the page asks again).
- Callers: the sidebar (`veyra://ui/`) may call everything. Each internal page may call only what its
  feature allows for that host; list it in the doc.
- UI side: the sidebar uses `call()` / `onFeatureEvent()` from `ui/src/lib/store.svelte.ts`; internal pages
  use `connectPage()` from `ui/src/lib/page-bridge.ts`.

## Template

```md
# <feature> bridge

| Command | Args | Reply | Callers |
|---|---|---|---|
| `history.search` | `{query: string ≤ 512, before?: number (ms), limit?: 1..200}` | `{items: Visit[]}` | sidebar, `veyra://history` |

| Event | Data | When |
|---|---|---|
| `history.changed` | `{}` | after any write |

Types: `Visit = {url: string, title: string, lastVisit: number (ms since epoch), visitCount: number}`
```
