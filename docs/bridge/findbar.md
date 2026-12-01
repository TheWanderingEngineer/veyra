# findbar bridge (find in page on Alloy-style tabs)

The find bar of Alloy-style tabs (PG-002; macOS, where Chromium's find bar exists only for Chrome-style tabs,
`docs/KNOWN_GAPS.md` #14) is `veyra://findbar/`, shown only in its overlay at the top right of a window's page
area (`app/core/find_bar.h`; overlay-only like the palette: tabs never load it). One bar (one Alloy browser in the
window's request context) per window, created on the first Cmd+F and kept, hidden, while closed. It is handled
by the core, not by a feature. Windows (Chrome-style tabs) keeps Chromium's own find bar.

The browser owns every tab's find state (`app/core/find_in_page.h`: the text, open or closed, the running
search's count and active match) and runs the searches (`CefBrowserHost::Find`, case-insensitive). The page shows
the active tab's state and reports what the user does. Esc is handled by the browser (it closes the bar even
before the page has loaded); every other key the page does not use (Cmd+F, Cmd+G, Cmd+Shift+G, Cmd+W, Cmd+L, ...)
goes to the window's shortcuts, as from a tab.

## Commands the find bar page may call

| Command | Args | Reply | Notes |
|---|---|---|---|
| `events.subscribe` | `{}` (persistent) | `findbar.state` events | Called once the page is loaded; the bar appears only after this (no empty flash) |
| `findbar.find` | `{tab: integer, text: string, forward?: boolean (true), step?: boolean (false)}` | `{ok: true}` | `text` differs from the tab's: a new search from the top (typing; empty text stops finding and clears the highlights). Same text with `step`: the next (`forward`) or previous match (Enter / Shift+Enter, the arrow buttons). Ignored (`{ok: true}`) when `tab` is not the active tab or its bar is closed (a late message). Text is cut to 1000 bytes, control characters become spaces |
| `findbar.close` | `{tab: integer}` | `{ok: true}` | Closes the active tab's bar (the close button); the search stops with the active match left selected (Chrome's Esc) and the keys go back to the page |

Nothing else (`404`); the page cannot call feature commands. Only the main frame of `veyra://findbar/` may call
(`403` otherwise).

## Events

`findbar.state` (`{event: "findbar.state", data}`), sent when the bar is shown for a tab, on every result and when
its contents change:

| Field | Type | Meaning |
|---|---|---|
| `seq` | integer | Increases with every event; the page ignores older ones |
| `tab` | integer | The tab shown; echoed in `findbar.find` / `findbar.close` |
| `text` | string | The tab's search text. Replaces the field's text unless the user is typing in it (same tab, field focused, no `focus`) |
| `counter` | string | `"3/12"`, `"0/0"` (nothing matches), or `""` (no text, no result yet, or a new page loaded) |
| `warn` | boolean | Nothing matches: the counter's warning tint |
| `focus` | boolean | Cmd+F: put the keys in the field and select its text |
| `theme` | `"system" \| "light" \| "dark"` | The window profile's theme |
| `finish`, `params` | string, `{[param]: 0..100}` | The finish (THM-013) |
| `private` | boolean | A private window's bar (the tint; the page is also served with it) |
| `mac` | boolean | Shortcut hints in the tooltips |
