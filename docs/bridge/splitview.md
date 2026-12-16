# splitview bridge (split view and link preview)

WS-001. Two pieces of the core (not a feature), in `app/core/veyra_window_split.cc` and
`app/core/veyra_window_preview.cc`:

- **Split view**: two tabs of a window side by side (or one above the other), each a real page in its own tab
  browser. A pair is two tabs next to each other in the list (the higher one is the left / top pane), in the same
  group, never pinned (`app/core/tabs/split_pairs.h`). Whenever the active tab is in a pair, the window shows both:
  the active tab is the **focused pane** (a thin accent ring), so the address field, reload, back / forward, find,
  zoom, Shields and devtools act on it. A click into the other pane makes that tab active. The divider (8 DIP)
  drags (each pane at least 320 DIP wide, 200 DIP tall), a double-click on it goes back to halves; the ratio is
  saved with the session (schema v13: `snapshot_tabs.split`, `split_ratio`, `split_vertical`). Closing, pinning or
  moving one tab of a pair away ends the pair; moving one row moves both; dragging one row above the other swaps
  the panes. A page's own full screen fills the window; Esc brings the pair back.
- **Link preview**: a link opened in a floating card over the page area (75 % of its width, 86 % of its height,
  centred), a real browser of the window's profile (Shields, same cookies), with a header: site, title, "Open as
  tab", "Open in split view", Close. Esc, Ctrl/Cmd+W, a click on the dimmed page or Close end it. Its pop-ups and
  new-tab links become normal tabs (a foreground one ends the preview). How a link opens in it: the setting
  `tabs.linkPreview` (Settings -> Tabs -> Links): `shift` (default; Chromium's Shift+click "new window"), `alt`
  (Alt / Option+click), `longpress` (the mouse held still on a link for 500 ms), `off` (Shift+click opens a new
  window again). Alt+click and the long press are seen by a small watch in the tab's renderer
  (`app/core/link_preview_renderer.cc`, http(s) top frames, trusted events only). Both browsers of the preview are
  created when it opens and closed when it closes.

## Ways in

| Where | What |
|---|---|
| Tab list | Drag a tab out of the list onto the left or right part of the page area (a drop zone shows; `split.dragOver` / `split.dragEnd`) |
| Tab menu | "Open in split view", "Split with…" (the other tabs), and for a pair "Swap panes", "Show top and bottom" / "Show side by side", "Separate split view" |
| Commands (palette, shortcuts) | `split.toggle` "Split view" (Ctrl+Shift+. / Cmd+Shift+.), `split.swap`, `split.focusOther`, `split.orientation` |
| Page context menu | "Open link in split view" (next to "Open link in new tab") |
| Link preview | "Open in split view" |

## Sidebar commands (`veyra://ui/`, core bridge)

| Command | Args | Reply | Notes |
|---|---|---|---|
| `split.open` | `{id, with?}` | `{ok}` | `with`: those two as a pair (`id` focused). Without: `id` next to the tab on screen (or the most recent one); for the tab on screen, the most recent other tab, else a new tab page with the address field focused |
| `split.separate` | `{id}` | `{ok}` | Ends `id`'s pair; the focused pane stays on screen |
| `split.swap` | `{id}` | `{ok}` | The panes change places (the ratio mirrors) |
| `split.orientation` | `{id, vertical: boolean}` | `{ok}` | Top and bottom (`true`) or side by side |
| `split.setRatio` | `{id, ratio: 0..1000}` | `{ok}` | The first pane's share in permille, clamped so both panes keep their minimum size |
| `split.state` | `{}` | `{pairs: [{first, second, vertical}]}` | The window's pairs (the tab list asks once at start; then `split.state` events) |
| `split.dragOver` | `{id, x, y}` | `{ok, zone: "left" \| "right" \| "none"}` | A tab dragged from the list: the pointer in the sidebar page's coordinates (CSS px; `x` -1: back over the list). Shows the drop zone over the page area |
| `split.dragEnd` | `{id, drop: boolean}` | `{ok}` | The drag ended; `drop` over a zone opens the pair (dragged tab on that side, focused) |
| `split.colors` | `{accent: "#rrggbb"}` | `{ok}` | The theme's accent for the focused pane's ring (`400` if not a colour) |
| `linkPreview.close` | `{}` | `{ok}` | Closes the window's link preview (animated) |

Malformed arguments: `400`; unknown tabs: `404`.

## Sidebar events

`split.state` (`{pairs: [{first, second, vertical}]}`): sent when the window's pairs change. The tab list marks the
two rows of a pair (`data-split="first" | "second"`, `ui/src/lib/splitMarks.ts`, `ui/src/styles/split.css`): they
read as one joined item. The tab state (`state.tabs[]`) also carries `split: "first" | "second"` and
`splitVertical: true` for tabs of a pair (the sidebar's parser ignores them; tests read them).

## The link preview's card (`veyra://preview/`)

Overlay only (like the find bar: tabs never load it), an Alloy browser with its own message router
(`app/core/link_preview.h`) laid over the window's whole page area. It draws a picture of the page as it was when
the preview opened (dimmed), the card, its header and the open / close animations (transform and opacity only;
none with reduced motion). The previewed page is a second browser the browser process places over the card's body
once the card has arrived.

| Command | Args | Reply | Notes |
|---|---|---|---|
| `events.subscribe` | `{}` (persistent) | `preview.state` events | The card shows once the page subscribed and the picture is ready |
| `preview.revealed` | `{radius?: number}` | `{ok}` | The card has arrived: the page shows over its body, its bottom corners rounded by `radius` (CSS px, 0..32) |
| `preview.close` | `{}` | `{ok}` | Esc, a click outside the card, Close |
| `preview.closed` | `{}` | `{ok}` | The card has left: both browsers close (after 450 ms anyway) |
| `preview.openTab` | `{}` | `{ok}` | The page's address in a new tab below the opener (the page loads again there) |
| `preview.openSplit` | `{}` | `{ok}` | The same, in a split view with the opener |

Only the main frame of `veyra://preview/` may call (`403`); anything else `404`, after the preview closed `410`.

`preview.state`: `{seq, phase: "loading" | "opening" | "open" | "closing", url, site, title, loading, snapshot
("data:image/jpeg;base64,..." or ""), card: {x, y, width, height, header} (CSS px), canSplit, theme, finish, params,
private}`.

## Test hooks (`VEYRA_TEST_HOOKS` builds only)

`split.stateTest` (pairs, which tab windows are visible and where), `split.dividerTest {pos | reset}`,
`split.clickTest {pane, backdrop?}` (input posted to a pane's own window), `linkPreview.openTest {url, opener?}`,
`linkPreview.closeTest {animate}`, `linkPreview.actionTest {action: "tab" | "split"}`, `linkPreview.stateTest`
(phase, address, the card's and page's windows, live preview browsers of the process). Used by
`tests/splitview/`.
