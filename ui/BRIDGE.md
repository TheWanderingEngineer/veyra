# Sidebar bridge contract (protocol v1)

The contract between the sidebar page (`veyra://ui/index.html`) and the browser process. The page side
is implemented in `src/lib/bridge.ts`, `src/lib/protocol.ts` and `src/lib/types.ts`; the development
mock in `src/lib/mock.ts` behaves the way the native side is expected to.

Requirements this serves: ARC-003 (UI separated from web content), ARC-004 (`veyra://` scheme),
ARC-005 (typed, versioned, validated bridge), ARC-006 (commands map onto the command registry).

## 1. Transport

CEF message router (`CefMessageRouterBrowserSide` / `CefMessageRouterRendererSide`) with the
**default config**: JS functions `window.cefQuery` and `window.cefQueryCancel`.

```ts
window.cefQuery({
  request: string,                         // JSON envelope, see 2
  persistent?: boolean,                    // true only for events.subscribe
  onSuccess(response: string): void,
  onFailure(errorCode: number, errorMessage: string): void,
}): number                                 // query id
```

- Install the renderer-side router **only for frames whose origin is `veyra://ui`**, so web content never gets `cefQuery`.
  The browser-side handler must also check `frame->GetURL()` / origin on every query and reject anything else (ARC-005).
- The page checks for `window.cefQuery` once, at startup. If it is missing, the page loads the mock from a separate
  chunk (`assets/mock-*.js`). Inside CEF that chunk is never requested.

## 2. Request envelope

```json
{"v":1,"cmd":"<name>","args":{}}
```

- `v` is the protocol version. Reject any other value with `onFailure`.
- `args` is always an object (may be `{}`).
- Success: call `onSuccess('{"ok":true}')`. The page treats any other success payload as a failure.
- Failure: call `onFailure(code, message)`. The page logs it and waits for the next state snapshot. It does not retry.
  Suggested codes: `400` malformed or invalid args, `403` wrong origin, `404` unknown tab id, `409` not possible now
  (for example back with no history), `500` internal.

## 3. Commands (page to browser)

| `cmd` | `args` | Effect | Validation the native side must do |
|---|---|---|---|
| `ui.ready` | `{}` | Page is mounted and subscribed. Push a full `state` snapshot now. | none |
| `ui.focus` | `{"field"?: boolean}` | The sidebar was pressed or one of its fields got the focus: give it the OS keyboard focus (a tab's native window may hold it). `field: true`: a tab's name field opened (TAB-014); until `field: false` (or a sidebar reload, or typing into a page) the keys stay in the sidebar when a tab is activated, a lazy tab's browser is created or its first load ends (a double-click on another tab's title activates it first). `field: false` only clears that. | `field` boolean if present |
| `nav.go` | `{"text": string, "search"?: boolean}` | Navigate the active tab. `text` is the **raw** address-field text. The native side decides URL vs. search (OMN-001, OMN-005, OMN-015), applies keywords first (`yt cats`, OMN-006, docs/bridge/search.md) and the URL policy (blocked schemes such as `javascript:`, `file:` rules). `search: true` (a picked search suggestion): always a default-engine search, even for URL-like text. | string, not blank, length cap (suggest 32 KiB; Chromium's URL limit is 2 MiB) |
| `nav.back` | `{}` | Back in the active tab. | `canGoBack` |
| `nav.forward` | `{}` | Forward in the active tab. | `canGoForward` |
| `nav.history` | `{"forward"?: boolean}` | PG-001, the Back / Forward history menus (right-click, context menu key or a 500 ms hold on the button). Replies `{"entries": [{"offset": int, "url": string, "display": string, "title": string, "favicon": string \| null}], "sleeping": boolean}`: the active tab's pages in that direction, nearest first (`offset` -1, -2, ... or 1, 2, ...), at most 15. `url` is the entry's real URL (send it back with `nav.goToOffset`), `display` what to show (the failed URL for Veyra's error pages), `favicon` a PNG data URL the tab saw for that page this run, or null. A sleeping or lazily restored tab has no history: `entries` is empty and `sleeping` true. | `forward` boolean if present, else `400` |
| `nav.goToOffset` | `{"offset": int, "url": string}` | Jumps to that entry: one step with Back/Forward, several with `history.go(N)` in the page; if that starts nothing within 600 ms (script off, page replaced `history`), DevTools `Page.navigateToHistoryEntry` (Chromium's GoToIndex) as a last resort, since CEF never detaches its DevTools client and Chromium then skips the page-not-responding notice. `url` is compared cut to 8192 characters. The entry at current + `offset` must still show `url`; if the history moved since the menu opened, the nearest entry showing `url` in the same direction is used. | `offset` non-zero integer, \|offset\| ≤ 1000, `url` 1..8192 chars, else `400`; no browser (sleeping tab): `409`; no such entry any more: `409` |
| `nav.reload` | `{}` | Reload the active tab. | active tab exists |
| `nav.stop` | `{}` | Stop loading the active tab. | active tab exists |
| `tabs.new` | `{"url"?: string, "search"?: boolean}` | Open a new tab at the end (TAB-010 later) and activate it. Without `url`: new tab page, then send `focusAddress`. | `url` is a string if present; same URL policy as `nav.go` |
| `tabs.activate` | `{"id": number}` | Activate the tab. | id belongs to **this window** |
| `tabs.close` | `{"id": number}` | Close the tab. If it was active (TAB-019): a tab a link opened goes back to its opener (TAB-015), else the tab used before it shows (setting `tabs.afterClose` "recent", the default; "next": the right neighbour, else the left one). Closing another tab leaves the active one. TAB-001 (0.3.2): the last tab never closes the window: a new tab page takes its place (pinned tabs count as tabs); on the only tab, a fresh new tab page, it does nothing. Every close path does the same (Ctrl/Cmd+W, the row's X, a middle click, the menus, "Close other tabs", "Delete group"). | id belongs to this window |
| `tabs.zoom` | `{"delta": 1 \| -1}` or `{"reset": true}` | Main menu zoom (UI-050): one Chrome zoom step in/out on the active tab (`CefBrowserHost::Zoom`, 25 % ... 500 %), or back to the default level. Ctrl+= / Ctrl+- / Ctrl+0 are handled by the Chrome-style tab itself. | `delta` is exactly 1 or -1, or `reset` is `true`; else `400` |
| `tabs.print` | `{}` | Print the active tab (Chrome print preview, `CefBrowserHost::Print`). | active tab exists, else `409` |
| `tabs.find` | `{}` | Open Chrome's find bar in the active tab (`ExecuteChromeCommand(IDC_FIND)`; Ctrl+F does the same inside the tab). | Chrome-style tab that can execute `IDC_FIND`, else `409` (Alloy fallback tabs have no find bar) |
| `window.new` | `{}` | Open a new normal window with a new tab page (WIN-001). Same as Ctrl/Cmd+N. | none |
| `window.newPrivate` | `{}` | Open a new private window (INC-001). Same as Ctrl/Cmd+Shift+N. | none |
| `app.quit` | `{}` | Close every window through the normal close path (unload handlers, session save); the app exits after the last one. Main menu "Exit". | none |
| `extensions.open` | `{"id": string}` | Open the extension's action popup, anchored next to the sidebar (EXT-003, EXT-009). The page only sends it for items with `hasPopup: true`. | id is 32 chars `a-p`, installed, enabled, has a popup; else `404`/`409`. Always `409` in a private window (extensions are off there, INC-004). |
| `extensions.manage` | `{"id"?: string}` | Open `chrome://extensions` in a new tab and activate it (then push `state`); with the id of an installed extension, its details page `chrome://extensions/?id=<id>` (EXT-011). | none |
| `extensions.options` | `{"id": string}` | The extension button's menu (EXT-011): open the extension's options page in a new tab. | `404` unknown id; `409` no options page or a private window |
| `extensions.siteAccess` | `{"id": string}` | Replies `{access: "none"\|"click"\|"specific"\|"all", host: string, canSite: bool, onSite: bool, canRemove: bool}` for the active tab's site (`host` is `""` off http(s) pages), from Chromium's `developerPrivate` API in a hidden `chrome://extensions` page (`app/core/extension_agent.h`). | `404`; `409` private window or no extension management (macOS); `502` no answer |
| `extensions.setSiteAccess` | `{"id": string, "access": "click"\|"site"\|"all"}` | Set the extension's host access (on click / on the active tab's site / on all sites), as Chromium's own menu does. The open page sees the change after a reload. | `400` other access; `404`; `409` (as above, or `site` on a page that is not a website); `502` |
| `extensions.remove` | `{"id": string}` | Uninstall through `chrome.management.uninstall`: Chromium's own "Remove ...?" dialog asks first. Replies `{removed: bool}` (`false`: cancelled); the button goes away at once and a rescan does not bring it back. | `404`; `409`; `502` |
| `extensions.refresh` | `{}` | Rescan installed extensions and push an `extensions` event (4.3). The page sends it once, right after `ui.ready`. | none |
| `commands.run` | `{"id": string, "record"?: boolean}` | Run a command of the command registry (ARC-006) in this window, e.g. from the main menu: the same code as its keyboard shortcut and its palette entry. Replies `{"ok":true,"ran":bool}` (`ran: false` when it could not act). Ids: [`docs/bridge/palette.md`](../docs/bridge/palette.md). `record: true` (the address bar, OMN-011) makes it a recent command. `commands.list` (the registry with the keys in effect) and `commands.openSettings {section}`: [`docs/bridge/commands.md`](../docs/bridge/commands.md). | id is a registered command, else `404` |
| `palette.open` | `{"mode"?: "all" \| "tabs" \| "keys"}` | Open the command palette (KEY-003) over this window: `tabs` = tab search (TAB-009), `keys` = keyboard shortcut list (KEY-007). Same as Ctrl/Cmd+Shift+P (and Ctrl/Cmd+Shift+A for `tabs`); again with the same mode closes it. Main menu "Command palette". | `mode` one of the three if present, else `400` |

Every command should go through the single command registry (ARC-006), so the keyboard shortcut,
the menu and the sidebar run the same code.

**Drops onto the sidebar (DND-001).** Plain text dropped onto the sidebar (outside its text fields) is sent as
`tabs.new {"url": <text>}` (`src/lib/sidebarBasics.ts`, part of the lazy PanelChrome chunk): the native side treats
it like address-field text (a URL opens, anything else searches with the profile's engine). Links and files need no
command: the page leaves their drops alone, Chromium navigates the drop target to them, and the native side opens
that URL in a new tab instead (`OnOpenURLFromTab` of the sidebar browser, accepted only within two minutes after a
drag entered the sidebar, `CefDragHandler::OnDragEnter`; http(s), ftp and file URLs only).

### 3.2 Tab panel and title area (VT-002, WIN-002, OSW-001)

| `cmd` | `args` | Effect | Validation |
|---|---|---|---|
| `sidebar.setWidth` | `{"width": integer, "commit"?: boolean}` | Expanded tab panel width in DIP while dragging its right edge (sent at most once per frame); `commit: true` on release also stores it for the profile (`window.sidebarWidth`; never from a private window). A collapsed panel keeps its rail width until expanded. Then `layout`. | `width` an integer 200..480, `commit` a boolean if present; else `400` |
| `sidebar.setCollapsed` | `{"collapsed": boolean}` | Collapse to the 52 DIP icon rail / expand (`window.sidebarCollapsed`, per profile). Also shows a sidebar hidden with Ctrl+Shift+E. Same as `commands.run {id: "tabPanel.toggle"}`. Then `layout`. | boolean, else `400` |
| `sidebar.peek` | `{"open": boolean, "focus"?: boolean}` | Collapsed panel only: show it at full width or back to the rail. The page and the title strip move next to the open panel (0.2.9: nothing of the page lies under it; the page window always gets exactly the area next to the panel); only a peek opened by a rail menu (`sidebar.popup`) covers the page (Windows; on macOS the page moves beside the panel then too), which keeps its rail place and size until the menu closes. `focus: true` also focuses the address field (`focusAddress`). The page opens it on hover when `expandOnHover` is set, and closes it when the pointer leaves or the focus moves to the page. Ctrl+L opens it too. A menu opened from the rail opens it too (`sidebar.popup`); while one is open, `open: false` waits for it to close. Then `layout`. | booleans, else `400`; `open: true` while not collapsed: `409` |
| `sidebar.autoHideHold` | `{"on": boolean}` | VT-006: the sidebar got (`true`) or lost the keyboard focus (a text field, a dialog, anything reached with the keyboard; sent by the lazy `PanelChrome`). While held, the auto-hiding panel stays in; `true` while it is out brings it in. Typing into a page clears it. | boolean, else `400` |
| `sidebar.popup` | `{"open": boolean}` | A sidebar menu, popover or dropdown is open (`true`) or none is any more (`false`); sent by `ui/src/lib/dismiss.ts`, which every menu registers with. While open, the native side watches for presses outside the sidebar (Windows: a thread-local `WH_GETMESSAGE` hook, read-only, installed only while something is open): in the page, on the title strip or window frame, on the bookmarks bar, in another Veyra window (not in popups the window owns, such as an extension popup or a `<select>` list); also the window losing activation, moving or resizing, and Esc while the page has the keys (the Esc is consumed). Any of these sends one `sidebar.dismiss` (section 4.5) and stops watching until the next `open: true`. The press itself reaches its target as usual. VT-002: `open: true` while the panel is collapsed to the icon rail also opens it over the page (as `sidebar.peek`; the rail has no room for a menu), and `open: false` brings the rail back 150 ms later unless another menu opened meanwhile; a `sidebar.peek {open: false}` that arrives while a menu is open waits for it to close. Each change sends `layout`. | boolean, else `400` |
| `sidebar.autoHideTest` | `{"pointer"?: [x, y] client DIP or null, "pressed"?: boolean, "show"?: boolean}` | Test builds only (`VEYRA_TEST_HOOKS`; `tests/tabs/tabs3_cdp.mjs`): VT-006 without OS input: `pointer` replaces the real pointer for the edge watch (`null`: the real one again; the window then counts as active), `pressed` the button state, `show` slides the panel in or out. Replies `{on, active, shown, sliding, progress, width, fullWidth, overlay, hold, edge, revealMs, lingerMs, scale, sidebar, area, page: [x, y, w, h] client px, clientDip}`. | release builds: unknown command |
| `sidebar.layoutTest` | `{"width"?: integer 600..4000}` | Test builds only (`VEYRA_TEST_HOOKS`; `tests/window/layout_e2e*`): `{scale, collapsed, peek, overPage, sidebar, strip, area, page: [x, y, w, h] client px, clientDip, windowDip}`, where the panel, the title strip, the tab area and the active page's own window are. `width` first resizes a normal window (DIP). | release builds: unknown command |
| `frame.colors` | `{"background": "#rrggbb", "text": "#rrggbb"}` | The sidebar's computed body background and text colors (after theme, private tint and profile tint). The native title strip and caption buttons above the page use them; the page sends them once after connecting and on every change of `<html>` attributes or the OS color scheme. | both `#rrggbb`, else `400` |

### 3.1 Tab strip commands (TAB-001, TAB-002, TAB-005, TAB-006, PIN-001, GRP-001..005)

Sidebar only (an internal page gets `404`). Each one is a `VeyraWindow` operation (`app/core/veyra_window_tabs.cc`,
the same methods keyboard shortcuts and the command palette call) on the CEF-free strip model
(`app/core/tabs/tab_strip_model.h`), then pushes a new `state`. Ids: a tab `id` / group `id` of **this window**
(an integer, else `400`; unknown in this window: `404`, except where `400` is listed). `ids`: 1..500 tab ids, all of
this window. `index`: an integer ≥ 0, the tab's (or the group's first tab's) **final position among all tabs of the
window, pinned ones included**, counted in the list without the moved tabs; it is clamped: pinned tabs stay among
the pinned tabs, other tabs after them, and a group is never split (a position inside another group moves to the
end of that group, or for `groups.move` to its nearer edge). `GroupColor` = `"grey" | "blue" | "red" | "yellow" |
"green" | "pink" | "purple" | "cyan" | "orange"` (design tokens `--group-<color>` in `src/styles/tokens.css`) or a custom
color `"#rrggbb"` (hex; upper case is accepted and stored lower case; anything else: `400`). The sidebar keeps a custom
color's hue and caps its chroma but takes its lightness from the theme (`src/lib/groupColor.ts`), so it reads like the
palette (at least 4.5:1 against `--group-on`) in light and dark mode. Saved and restored with the session like a
palette id (`docs/bridge/session.md`).

| `cmd` | `args` | Effect |
|---|---|---|
| `tabs.pin` | `{id, pinned: boolean}` | Pin: leaves its group, goes to the end of the pinned tiles. Unpin: first position after them. |
| `tabs.mute` | `{id, muted: boolean}` | `CefBrowserHost::SetAudioMuted`. A placeholder tab is muted once it loads. `409` if the state did not change. |
| `tabs.reload` | `{id}` | Reloads it; a placeholder (`sleeping`) loads in the background. |
| `tabs.rename` | `{id, name: string ≤ 1024 bytes}` | TAB-014: gives the tab a name shown instead of its page title (`tabs[].title`, the window title and taskbar, the command palette's tab list, recently closed, the saved session). Control characters removed (newlines and tabs become spaces), trimmed, cut at 100 characters; `""` goes back to the page title. Kept across navigation, sleep, pin/unpin, group changes, moves to another window and restarts (private windows: until the window closes). History and new bookmarks keep the page's own title. Unknown tab: `404`; `name` missing or not a string: `400`. |
| `tabs.duplicate` | `{id}` | Opens the same URL right below it (same group; pinned for a pinned tab) and activates it. Back/forward history is not copied (CEF cannot clone it). `409` if not possible. |
| `tabs.newBelow` | `{id}` | New tab page right below it, in its group, activated, then `focusAddress`. |
| `tabs.move` | `{id, index, group?: id \| 0 \| null, pinned?: boolean}` | Drag and drop: `pinned` first pins/unpins, then the tab moves to `index` as a member of `group` (absent/0/null: none; an unknown group: `404`; ignored for pinned tabs). |
| `tabs.closeOthers` | `{id}` | Closes every other tab except pinned ones (PIN-001). |
| `tabs.closeBelow` | `{id}` | Closes the tabs after it, except pinned ones. |
| `tabs.sleep` | `{id}` | MEM-004: puts the tab to sleep (its browser closes; a dimmed placeholder that reloads when activated, `docs/bridge/memory.md`). An active tab first hands over to its neighbour. Audible media does not stop it; a live capture or call, an edited form field or a beforeunload listener after typing does (it stays awake). `409` if it cannot sleep (already a placeholder, or the window's only tab). |
| `tabs.keepAwake` | `{id, on: boolean}` | MEM-009: "Never sleep this tab" (the tab menu's toggle). The automatic sleeping (memory saver, the timer, memory pressure) and "Sleep other tabs" leave the tab awake; an explicit "Sleep tab" still sleeps it. Saved with the session (schema v11, pinned tabs too) and kept by Undo. Replies `{"ok": true}`; then `state`. | `400` bad args, `404` unknown tab |
| `tabs.sleepOthers` | `{id}` | MEM-004: activates the tab and puts every other tab of the window to sleep except pinned tabs, tabs that never sleep (MEM-009) and never-sleep sites, with the automatic rules' page check (media, capture, unsaved input stay awake). Replies `{"ok": true, "count": number}` (tabs asked). |
| `tabs.closeDuplicates` | `{id}` | For every URL (without `#fragment`) open more than once, closes all but one: this tab if it has that URL, else the active tab, else a pinned one, else the first. Pinned tabs are never closed. |
| `tabs.moveToNewWindow` | `{ids}` | Moves the tabs (strip order, with their groups; a whole group keeps its id, part of a group becomes a copy) into a new window of the same kind (private stays private). On Windows the page keeps running: no reload, same history and form state. `409` if they are all of this window's tabs (or one is being created right now); unknown ids: `400`. |
| `tabs.closeAbove` | `{id}` | TAB-006: closes the tabs before it, except pinned ones. Replies `{"ok": true, "count": number}`. |
| `tabs.closeMany` / `tabs.sleepMany` | `{ids}` | TAB-011, the selected tabs (1..500 ids of this window, else `400`): close them / put them to sleep (an active one hands over to a tab outside the selection first). Reply `{"ok": true, "count": number}`. |
| `tabs.pinMany` / `tabs.muteMany` | `{ids, pinned}` / `{ids, muted}` | TAB-011: pin/unpin, mute/unmute them all (strip order kept). |
| `tabs.moveMany` | `{ids, index, group?, pinned?}` | TAB-011: `tabs.move` for several tabs at once (a drag of the selection): they land together, in strip order, at `index` of the list without them. |
| `tabs.preview` | `{id}` | TAB-008 hover card (use `call()`): `{"ok": true, "id", "cards": boolean (pref tabs.hoverCards), "thumbnails": boolean (pictures on and possible here: Windows only), "thumb": "data:image/jpeg;base64,…" \| null, "seq": number}`. The picture is the tab's last capture (memory only, ≤ 400 × 250 px JPEG); test builds add `stats`. |
| `tabs.thumbHint` | `{}` | The pointer entered the tab list: the tab on screen gets a fresh picture unless it has one from the last 2 s. |
| `tabs.switchToDuplicate` | `{id, other}` | TAB-012 "Switch to it": shows tab `other` (any window of the profile and kind); tab `id` closes if it was opened for the page, else goes back. |
| `tabs.undo` | `{}` | TAB-016: undoes this window's last tab change (the sidebar toast's "Undo", the tab menu's "Undo …"; also the command `tabs.undo`, Ctrl/Cmd+Z: in Veyra's own UI always, in a web page only while the toast shows and no editable element has the focus). Replies `{"ok": true, "undone": boolean}`. Undoable: closing tabs (one, a selection, others / above / below, duplicates, a group), moving, moving to a new window, pin/unpin, group / ungroup / add to / remove from / delete a group. A closed tab comes back in its place, group and pinned state, without its back/forward history (`docs/KNOWN_GAPS.md` #20). Per window, the last 30, this run only. Expired ghost tabs are not undoable. |
| `tabs.undoState` | `{}` | TAB-016 (use `call()`): `{"ok": true, "canUndo": boolean, "label"?: "Undo close tab" …, "text"?: the toast text, "count"?: number, "depth": number}`. The tab menu puts "Undo …" first with it. |
| `tabs.newGhost` | `{}` | TAB-017: a new ghost tab (new tab page, active), as Ctrl/Cmd+Alt+N and the main menu's "New ghost tab". Replies `{"ok": true, "id": number}`; `409` if no tab could open. |
| `tabs.setGhost` | `{id, ghost: boolean, minutes?: number}` | TAB-017: makes a tab a ghost tab ("Make ghost tab") or a normal one ("Keep this tab"); `minutes` is its own time unused before it closes, one of 30, 60, 360, 720, 1440, 4320, 10080, 43200, or `0` / missing: the setting `tabs.ghostDuration` ([`docs/bridge/settings.md`](../docs/bridge/settings.md)). `400` bad args or another number, `404` unknown tab, `409` a tab of a mirrored group (SYNC-018). Ghost tabs are never synced (open tabs, mirrored groups), sent (`synctabs.send` replies `403`), written to history or kept in recently closed; they close quietly when unused for their time (checked every minute and at startup: a restored ghost past its time is dropped before it loads). Unused: not the active tab of a focused window and no sound. |
| `tabs.focusMode` | `{on?: boolean}` | WIN-007: focus mode on/off (toggles without `on`). Per window, never saved. Replies `{"ok": true, "on": boolean}`. Also the command `window.focusMode` (Ctrl/Cmd+Shift+F). |
| `groups.create` | `{ids, title?: string ≤ 1024 bytes, color?: GroupColor}` | New group from the tabs (unpinned first), contiguous where the first of them was. Title: control characters removed, trimmed, cut at 128 bytes; may be empty. No color: the first one no group of this window uses. Replies `{"ok": true, "id": number}` (use `call()`). |
| `groups.update` | `{id, title?, color?, collapsed?: boolean}` | Rename, recolor, collapse/expand. Collapsing the group of the active tab activates the nearest tab outside it (a new tab page after the group if there is none); activating a hidden tab (tab search, Ctrl+Tab) expands its group. |
| `groups.addTabs` | `{id, ids}` | Appends the tabs (unpinned first) to the group. |
| `groups.removeTabs` | `{ids}` | Each tab leaves its group and goes right after it, keeping their order. |
| `groups.move` | `{id, index}` | Moves the whole group. |
| `groups.ungroup` | `{id}` | Deletes the group; its tabs stay where they are. |
| `groups.close` | `{id}` | Closes its tabs (all tabs of the window: the window closes). |
| `groups.newTab` | `{id}` | New tab page at the end of the group (expanded), activated, then `focusAddress`. |
| `groups.moveToNewWindow` | `{id}` | `tabs.moveToNewWindow` with the group's tabs; `409` if it holds every tab. |

UI side (`src/components/TabList.svelte`): pinned tabs are an icon grid at the top, then the "New tab" row
(`tabs.new`; a button, not a tree item: Tab reaches it, Up/Down step onto it from the last tile or the first row; a
drop on it is a drop above the first row; by default it stays at the top while the list scrolls, on the window's
background with a hairline under it while rows pass under it: `appearance.stickyNewTab`), then the other tabs; groups are blocks: a header row
and its tabs share a tint of the group color, a rail on the left and one rounded outline
(`src/components/GroupHead.svelte`, a lazy chunk loaded with the first group). The header shows the collapse chevron,
the name (an unnamed group shows its tab count; size and weight from `appearance.groupTitleSize` /
`appearance.groupTitleWeight`, [`docs/bridge/settings.md`](../docs/bridge/settings.md)), the count in the group color, a speaker while a collapsed group plays
sound, and on hover or focus "New tab in group" (`groups.newTab`) and the group menu; a click on it collapses/expands
the group. The list is an ARIA tree: tiles, rows and headers are `treeitem`s with `aria-level` (a group's tabs: level
2 with `aria-posinset` / `aria-setsize`); Right/Left expand/collapse a header (Right on an expanded one goes to its
first tab, Left on a group's tab to its header), F2 renames a group in place (Enter or leaving the field keeps the
name, Esc cancels). The group menu's editor has the name field and the color picker
(`src/components/GroupColorPicker.svelte`): the palette and a custom color (hue and intensity sliders, or a hex
value); hovering or focusing a swatch, or moving a slider, previews the color on the group's block, choosing sends
`groups.update {color}`. The group menu's "Delete group" sends `groups.close`; for more than three tabs, or when the
group holds every tab of the window, the menu asks first (focus on "Cancel"). Drag and drop (`src/lib/tabDrag.ts`) and the tab / group menu
(`src/components/TabMenu.svelte`) are one lazy chunk (`src/lib/tabExtras.ts`); while a tab is dragged, the block of
the group it would join lights up. Drop rules:
dropping on the pinned grid pins, dropping a tile in the list unpins; between two tabs of a group, or right under an
expanded group's header, a tab joins that group; right after a group's last tab it stays in the group only if it
was in it. The menu entries come from `src/components/tabMenuModel.ts`: a pinned tab gets its own, shorter menu (no
"New tab below", group entries or bulk closes), and entries that would do nothing are disabled. "Add to favorites" /
"Remove from favorites" in the tab menu looks the page up with `bookmarks.lookup` and calls `bookmarks.add {url, title}`
or `bookmarks.remove` (Undo: `bookmarks.restore`; [`docs/bridge/bookmarks.md`](../docs/bridge/bookmarks.md));
"Copy link" uses the async clipboard API (falls back to `execCommand('copy')`).

Reject unknown `cmd` values and wrongly typed args. Ignoring extra unknown fields inside `args` is allowed.

## 4. Events (browser to page)

The page sends this once, right after load and **before** `ui.ready`:

```js
cefQuery({ request: '{"v":1,"cmd":"events.subscribe","args":{}}', persistent: true, onSuccess, onFailure })
```

Keep the callback and call `onSuccess(json)` once per event. Never call `onSuccess('{"ok":true}')` on this query.
If the subscription must end, call `onFailure`. The page then logs an error and receives no more updates; it does not
resubscribe in v1, so reload the page if the subscription is ever lost.
`CefMessageRouterBrowserSide::Handler::OnQueryCanceled` fires when the page unloads or reloads; drop the callback then.

### 4.1 `state`: full snapshot, sent on every change

```json
{
  "event": "state",
  "data": {
    "tabs": [
      {"id": 3, "title": "Content-Security-Policy - HTTP | MDN", "url": "https://developer.mozilla.org/en-US/docs/Web/HTTP/Headers/Content-Security-Policy", "loading": false, "favicon": "data:image/png;base64,iVBORw0...", "pinned": false, "group": 12, "audible": false, "muted": false, "sleeping": false}
    ],
    "groups": [{"id": 12, "title": "Docs", "color": "blue", "collapsed": false}],
    "activeId": 3,
    "nav": {"canGoBack": true, "canGoForward": false, "loading": false, "url": "https://developer.mozilla.org/en-US/docs/Web/HTTP/Headers/Content-Security-Policy", "secure": true},
    "private": false,
    "profile": {"id": 1, "name": "Personal", "color": "indigo", "avatar": ""},
    "profileCount": 2
  }
}
```

| Field | Meaning |
|---|---|
| `tabs` | Tabs of **this window**, in display order. |
| `tabs[].id` | Stable for the tab's lifetime, unique in the window, a safe integer. Never reuse an id within a session. The UI uses it as the list key, so a reused id would reuse a row. |
| `tabs[].title` | What to show for the tab: its name if the user renamed it (`tabs.rename`, TAB-014), else the page title. While a new page loads, send what Chromium shows (usually the URL or host). Empty string makes the UI fall back to the host, then `New Tab`. |
| `tabs[].renamed` | Optional, default `false` (TAB-014): `title` is a name the user gave the tab. The row's tooltip says so ("Renamed · page: …") and the tab menu offers "Reset name". |
| `tabs[].pageTitle` | Optional, default `title`: the page's own title (differs from `title` for a renamed tab, and for a shortened one: `short`). The name field's placeholder; new bookmarks use it; the row's tooltip and the hover card show it in full. |
| `tabs[].short` | Optional, default `false` (TAB-018): `title` is a shorter form of the page title (on-device rules: counters, site and search-page names, separators; Arabic/RTL too), made while the setting `tabs.shortTitles` is on (default). Never for a renamed tab. |
| `tabs[].ghost` | Optional, default `0` (TAB-017): a ghost tab: when it closes if it stays unused (wall clock, ms since 1970; the hover card says "closes in …"). `0`: a normal tab. The row gets a quiet mark (dashed outline round the icon; `aria-description="Ghost tab"`), added by the lazy `PanelChrome`. |
| `tabs[].keepAwake` | Optional, default `false` (MEM-009): "Never sleep this tab" is on. The row gets a small accent dot on its icon (`data-awake`, lazy `styles/awake.css`, `aria-description` "Never sleeps"), added by the lazy `PanelChrome`. |
| `tabs[].ghostMinutes` | Optional, with `ghost` (TAB-017): the tab's own duration in minutes, `0`: the setting's. The tab menu's "Close after…" marks it. |
| `tabs[].url` | The tab's visible URL, used for the letter placeholder and tooltip. |
| `tabs[].loading` | Shows the spinner in place of the favicon. |
| `tabs[].favicon` | `data:image/...` URL (PNG, ICO, SVG, WebP, ...), or `null`. Anything else is ignored. CSP allows `img-src 'self' data:` only, so the favicon bytes must be inlined. Keep them small (16 or 32 px). Send `null` until it is available. |
| `tabs[].pinned` | Optional, default `false` (anything but `true`). Pinned tabs (PIN-001) come first in `tabs` and show as icon tiles at the top of the list (VT-003). |
| `tabs[].group` | Optional: the tab's `groups[].id`, or `null`. A tab of a group that is not in `groups` shows ungrouped. The tabs of a group are contiguous. |
| `tabs[].audible` | Optional, default `false` (TAB-005): the tab plays sound, or did in the last 2 s (so a short pause does not flicker). Shows a speaker button; a click mutes the tab (`tabs.mute`) without switching to it. Native side: a media element in any of the tab's frames (cross-site frames included) plays, is not muted and has a volume above 0, as reported by a renderer-side watch (`app/core/veyra_window_audio.cc`; CEF 158 has no audible state for Chrome-style tabs). Not seen: Web Audio, media never attached to a document, media inside shadow roots (`docs/KNOWN_GAPS.md` #9). Muting does not change it. |
| `tabs[].muted` | Optional, default `false` (TAB-005): shows a muted speaker button that unmutes (`tabs.mute`), whether or not the tab plays sound. |
| `tabs[].sleeping` | Optional, default `false`: a placeholder without a browser: restored and not activated yet (MEM-006; title and favicon from the saved session), or put to sleep (MEM-001, `docs/bridge/memory.md`; title, favicon and URL kept). Shown dimmed; it loads when activated. |
| `tabs[].favicon` (where it comes from) | The native side downloads the page's icon (`CefDisplayHandler::OnFaviconURLChange` → `CefBrowserHost::DownloadImage`, favicon mode: no cookies, at most 16 DIP, http(s)/data: icon URLs only; `/favicon.ico` for http(s) pages without one) and sends it re-encoded as a PNG data URL of at most 5 KB (32 px when available). |
| `tabs[].thumb` | Optional, default `0` (TAB-008): the number of the tab's hover card picture; it changes when a new one is taken (or dropped), so the sidebar fetches it again with `tabs.preview`. `0`: none. |
| `groups` | Optional, default `[]` (GRP-001): this window's groups in strip order, `{"id": number > 0, "title": string, "color": GroupColor (3.1: a palette id or "#rrggbb"; an unknown id shows grey), "collapsed": boolean, "mirrored"?: true}` (`mirrored`: a mirrored tab group, SYNC-018, [`docs/bridge/sharedgroups.md`](../docs/bridge/sharedgroups.md)). A malformed entry is left out (its tabs show ungrouped). A collapsed group shows its header with the tab count; its tabs are hidden. |
| `activeId` | Active tab id, or `null`. An id not present in `tabs` is treated as `null`. The active tab is never inside a collapsed group. |
| `nav.url` | Text for the address field: the active tab's **visible** URL, including a pending navigation (Chromium `GetVisibleURL`). Send `""` for the new tab page so the placeholder shows. Display formatting such as IDN spoof checks (OMN-008) should happen here on the native side; the UI shows the string as given, emphasizing the host for http(s). |
| `nav.secure` | `true` when the connection is secure (valid certificate, no mixed content). Shows the lock. For `http:` URLs the UI shows a "Not secure" info icon; for other schemes a neutral info icon. |
| `nav.canGoBack` / `canGoForward` / `loading` | Button states. `loading` swaps reload for stop. |
| `private` | Optional, default `false`. `true` for a private window (INC-001, INC-003): the page sets `<html data-private>`, which applies the private tint from `src/styles/private.css` over any theme (THM-010), shows a "Private window" label and hides the extension buttons (INC-004). Constant for a window's lifetime. |
| `profile` | Optional (PRF-003): the window's profile, `{"id": number, "name": string, "color": ColorId, "avatar": string}` (types in [`docs/bridge/profiles.md`](../docs/bridge/profiles.md)); `avatar` is `""` (initials) or one emoji. Shown as the avatar button in the footer, which opens the profile switcher. Absent: no profile button. If present, every field is required with the right type, else the snapshot is dropped; an unknown `color` id shows as indigo. Private windows send the profile they were opened from. Send a new snapshot when the profile is renamed, recolored or gets a new avatar. |
| `profileCount` | Optional, default `1`: number of profiles (a non-negative integer, else the snapshot is dropped). While it is greater than 1 the page sets `<html data-profile-color="<id>">`, which gives the sidebar background a subtle tint of the profile color (`src/styles/profiles.css`); the private tint always wins over it. Send a new snapshot when a profile is added or deleted. |

Rules:
- Send a full snapshot. The UI replaces its state wholesale and never merges.
- Snapshots are validated strictly. A snapshot with a missing or wrongly typed field, or a duplicate tab id, is
  **dropped as a whole** (a warning is logged in the page console). Extra fields are ignored, so fields can be added
  in a backward-compatible way.
- Coalesce bursts: at most one snapshot per frame (about 16 ms) is plenty. Title and loading changes during page
  load can be noisy.

### 4.4 `layout`: tab panel layout, sent after subscribing and on every change

```json
{"event": "layout", "data": {"collapsed": false, "peek": false, "expandOnHover": false, "width": 264, "inset": 0}}
```

| Field | Meaning |
|---|---|
| `collapsed` | The panel is collapsed to the icon rail (VT-002). |
| `peek` | Collapsed, but shown at full width over the page right now. The page shows its rail layout (`<html data-rail>`, `src/styles/rail.css`) while `collapsed && !peek`. |
| `expandOnHover` | Hovering the rail opens it (command `tabPanel.toggleExpandOnHover`, per-profile pref). |
| `width` | Expanded width in DIP (200..480), for the resize handle. |
| `inset` | DIP the OS window buttons need at the sidebar's top-left (macOS traffic lights; 0 on Windows). |
| `autoHide` | Optional, default `false` (VT-006): the auto-hiding panel (setting `appearance.autoHideSidebar`). The panel is a 1 DIP edge; the browser process watches the pointer (over the page too) and slides the panel in over the page when it rests at the window's left edge, and out after the hide delay. `collapsed` is `false` meanwhile (it always comes in whole). The page sets `<html data-autohide>` (lazy `src/styles/autohide.css`: the content keeps `width` and moves in with the edge). |
| `autoHideShown` | Optional, with `autoHide`: the panel is in or sliding in. |
| `zen` | Optional, default `false` (WIN-007): focus mode. The panel is a thin edge (6 DIP) unless `peek`; the page sets `<html data-zen>` (lazy `src/styles/zen.css`) and hovering the edge opens it over the page. |

Every other field is required with the right type, else the event is dropped.

Feature event `tabs.duplicate` (TAB-012): `{"id": the tab just opened, "other": the tab already showing the page,
"title": string, "otherWindow": boolean}`. The sidebar shows "Already open in another tab" with "Switch to it"
(`tabs.switchToDuplicate`) and "Keep both" (`src/components/DupNotice.svelte`). Sent only while the sidebar can show
it; otherwise the window's notice bar says it. Pages compare without `#fragment`, scheme/host case, default port and
one trailing slash; http(s) and file only; never across private and normal windows or profiles. Pref
`tabs.duplicateNotice`.

### 4.2 `focusAddress`

```json
{"event":"focusAddress","data":{}}
```

Focus the sidebar view and send this, and the page focuses the address field and selects its text. Send it for
Ctrl/Cmd+L, Alt+D and F6 when the web content has focus, and after `tabs.new` without a URL.
**Also give the sidebar's CEF browser view keyboard focus**: the page can only focus elements inside its own view.

### 4.5 `sidebar.dismiss`: close every open menu

```json
{"event":"sidebar.dismiss","data":{"reason":"press"}}
```

Sent once after `sidebar.popup {open: true}` when the user pressed outside the sidebar or the window lost
activation, moved or got Esc in the page (`reason`: `press`, `deactivate`, `bounds`, `escape`; informational). The
page closes every registered menu (`ui/src/lib/dismiss.ts`); the native side has stopped watching already, so no
`{open: false}` is needed. Delivered like a feature event (a dotted name).

### 4.6 `tabs.undo`: the undo toast (TAB-016)

```json
{"event":"tabs.undo","data":{"canUndo":true,"kind":"close","count":2,"label":"Undo close 2 tabs","text":"2 tabs closed","seq":7,"toast":true,"toastMs":8000}}
```

Sent to the window's sidebar after each undoable tab change (`toast: true`) and after an undo (`toast: false`;
`canUndo` / `label` then describe the next step, if any). `toast: true` shows the one undo toast (key `tabs.undo`: an existing one is updated, never
stacked) with `text` and an "Undo" button (`tabs.undo`) for `toastMs` (1000..30000, else 8000); `toast: false`
dismisses it. Handled by the lazy `PanelChrome` (`ui/src/lib/tabsPlus2.ts`). A feature event (a dotted name).

### 4.3 `extensions`: installed extensions, sent on every change

```json
{
  "event": "extensions",
  "data": {
    "items": [
      {"id": "nngceckbapebfimnlniiiahkandclblb", "name": "Bitwarden", "icon": "data:image/png;base64,iVBORw0...", "hasPopup": true, "enabled": true}
    ]
  }
}
```

| Field | Meaning |
|---|---|
| `items` | All installed extensions, in the order the buttons should appear. The page shows one button per item with `enabled: true`, then a fixed "Extensions" button that sends `extensions.manage`. Empty list: only that button. |
| `items[].id` | Chromium extension id: exactly 32 characters `a`-`p`. Unique within the list. |
| `items[].name` | Display name, used for the tooltip and the ARIA label ("Bitwarden extension"). |
| `items[].icon` | The action icon as a `data:image/png;base64,...` URL (CSP allows `data:` images only), or `null` for a letter placeholder. Send 32 px (shown at 16 px). |
| `items[].hasPopup` | `false`: the button is still shown, de-emphasized, tooltip "<name> (no popup)", and clicking does nothing (no command is sent). |
| `items[].hasOptions` | Optional (`false` if missing): the extension has an options page; its button's menu then shows "Options" (EXT-011). |
| `items[].enabled` | Disabled extensions are not shown. |

Rules:
- Send it after `events.subscribe` (at the latest in reply to `extensions.refresh`) and whenever the list changes
  (install, uninstall, enable/disable, icon or popup change). Always the full list; the page replaces it wholesale.
- Validated strictly like `state`: any item with a missing or wrongly typed field, a malformed id or a duplicate id
  drops the **whole** event (the previous list stays). Every field is required (`icon` must be present, `null` if none).
  Extra unknown fields are ignored.

## 5. Startup sequence

1. The native side creates the sidebar view and loads `veyra://ui/index.html`.
2. Page: `events.subscribe` (persistent), then `ui.ready`.
3. Native: replies `{"ok":true}` to `ui.ready` and pushes a `state` snapshot.
   Until the first snapshot arrives the page shows placeholder rows.
4. Page: `extensions.refresh`. Native: replies `{"ok":true}` and pushes an `extensions` event.
   Until then only the "Extensions" (manage) button is shown.

The message router processes queries from one frame in order, so the subscription is registered before `ui.ready` arrives.

## 6. What the native side must also do

- **Serve `veyra://ui/`** from bundled resources (ARC-004). Register the scheme as standard + secure
  (+ CORS-enabled; the built `<script type="module" crossorigin>` is fetched in CORS mode from the same origin).
  Serve correct MIME types: `text/html`, `text/javascript` (module scripts refuse other types), `text/css`,
  `image/svg+xml`. Map `veyra://ui/` to `index.html`.
- **Send the CSP as a response header too.** The page carries the CSP in a `<meta>` tag, but browsers ignore
  `frame-ancestors` there and log a console error about it. The header (same value, see `vite.config.ts`) makes
  `frame-ancestors 'none'` effective.
- **Keyboard shortcuts belong to the native side** (`CefKeyboardHandler::OnPreKeyEvent`, through the command
  registry). The page itself only handles Ctrl/Cmd+L and Alt+D while it has focus, and the in-list keys
  (Up/Down/Home/End/Enter/Space/Delete). Intercept reload keys (F5, Ctrl+R) for the sidebar view, or they reload the
  sidebar instead of the page.
- The page suppresses the context menu except in the address field. You can also strip the sidebar's menu with
  `CefContextMenuHandler`.
- Block navigation away from `veyra://ui/` in the sidebar view (`OnBeforeBrowse`), block popups from it, and
  disable drag-and-drop of files onto it.
- The page runs no timers when idle (PERF-014); the CSS spinner animates only while a tab is loading.

## 7. Private windows (INC-001..INC-003)

- The sidebar learns that its window is private from `state.private` (4.1). The sidebar itself always runs in the
  normal profile; only the window's tabs use the private in-memory profile.
- **Internal pages** (`veyra://newtab/`, ...) opened in a private window are served by scheme handlers registered on
  the private request context. Those handlers add a `data-private` attribute to the page's `<html>` tag, so a page
  knows it is private before any script runs: `document.documentElement.hasAttribute('data-private')`. To get the
  tint, a page imports `src/styles/private.css` (the new tab page loads it lazily, with its private explainer).
  Web content cannot reach internal pages, so a site cannot forge the attribute.
- Feature commands called from a private window carry `BridgeRequest::is_private` (`app/features/feature.h`); for
  example `session.lastSession` answers `available: false` and `session.recentlyClosed` an empty list there.

## 8. Profiles (PRF-001..003, PRF-007)

- Contract: [`docs/bridge/profiles.md`](../docs/bridge/profiles.md) (`profiles.*` commands, `profiles.changed` event).
  The sidebar calls them with `call()` / `onFeatureEvent()`; the window's own profile comes from `state.profile` and
  `state.profileCount` (4.1).
- Footer: the avatar button opens the profile switcher (lazy chunk): `profiles.list` on open and on every
  `profiles.changed`; a click on another profile sends `profiles.open`; "Add profile" sends
  `profiles.create {open: true}`; "Manage profiles" sends `tabs.new {url: "veyra://settings/#profiles"}`. The main
  menu has the same "Manage profiles" entry.
- `veyra://settings/#profiles` scrolls to the Profiles section (rename, color, avatar, reorder, open, delete, add,
  startup picker switch). `veyra://profiles/` is the startup profile picker page (`ui/profiles.html`).

## 9. Passwords (PWD-002..PWD-006)

- Contract: [`docs/bridge/passwords.md`](../docs/bridge/passwords.md) (`passwords.*` commands, `passwords.field` and
  `passwords.changed` events; the renderer messages of the login form watch are listed there too).
- Navigation row: the key button (`src/components/passwords/PasswordButton.svelte`, eager and tiny; the popover and
  its logic are lazy chunks) shows for http(s) pages, with the number of saved logins for the page. On a
  `passwords.field` event for the active tab with `field: "login"` and `accounts > 0` the account chooser opens
  without taking focus; a click on a login sends `passwords.fill {tabId, id}`: only then does the browser read that
  one password and send it to the frame whose login field was focused last (the field may be inside an open shadow
  root of that frame; never another frame). For a new-password field the popover
  offers a generated password (`passwords.generate`, `copyGenerated`, `fillGenerated`). "Manage passwords" sends
  `tabs.new {url: "veyra://settings/#passwords"}`.
- The save / update question is the window's notice bar (native), not the sidebar.

## 10. Sync (SYNC-*)

- Contract: [`docs/bridge/sync.md`](../docs/bridge/sync.md) (`sync.*` commands, `sync.changed` and
  `sync.devicesChanged` events). One account per install: every profile's windows see the same account status;
  `status.profiles` lists every local profile with its "Sync this profile" switch and data types.
- `veyra://settings/#sync` is the Sync section (account card, status and Sync now, profiles, devices, account
  actions, metered connections, sync details) with its dialogs (create account, sign in, forgot password, change
  password, add a device / join with a code, delete account, recovery kit, remove a device, rotate keys).
  - Removing a device asks first; with "Also lock the removed device out of future data" it sends
    `sync.rotateKeys {password, removeDeviceId}` (flow `rotate`: progress, then the new recovery kit, confirmed with
    `sync.confirmKit`), otherwise `sync.removeDevice {id}`. "Rotate encryption keys" (and "Finish" while
    `status.rotationPending`) sends `sync.rotateKeys {password}`; the password is `''` for accounts without a username.
  - "Sync on metered connections" (Everything / Everything except history / Nothing) sends
    `sync.setMeteredMode {mode: "all" | "except_history" | "none"}`; the hint uses `status.onMetered` and
    `status.deferred`.
  - "Show sync details" sends `sync.openInternals {}` (the browser opens `veyra://sync-internals/` in a new tab).
    `sync.diagnostics` stays for the e2e scripts.
- `veyra://sync-internals/` (`ui/sync-internals.html`, host `sync-internals`; SYNC-010, SYNC-044): account and
  server, event stream, network, devices, every collection (Reset with an inline confirmation), the log with a kind
  filter (Conflicts) and Export diagnostics (Copy / Save). Commands: `sync.status`, `sync.internals`, `sync.syncNow`,
  `sync.resetCollection {name}`, `sync.exportDiagnostics` (`{json, filename}`), `sync.devices`. It refreshes on
  `sync.changed` / `sync.devicesChanged` and polls `sync.internals` every 3 s while visible. Every reply is validated
  in `src/lib/syncModel.ts` (shared with the settings section; `tests/sync.test.mjs`).
- Private windows: `sync.status` only.
- Tabs from other devices and Send tab to device (SYNC-011, SYNC-012): [`docs/bridge/synctabs.md`](../docs/bridge/synctabs.md).
  All of it is lazy (sidebar budget): `PanelChrome.svelte` starts `src/components/synctabs/host.ts`, which learns the
  window's id from `synctabs.received` and mounts `IncomingTab.svelte` (a card above the footer: "Tab from <device>",
  Open / Dismiss, a queue) in the profile's active window, and `SyncedTabsPanel.svelte` (a sheet over the sidebar:
  devices, windows, groups, tabs, search, Open all) for the `synctabs.show` event of this window or the main menu's
  "Tabs from other devices" (a `veyra:synced-tabs` DOM event). It also mounts `SidebarSynced.svelte` (other devices' tabs under this window's
  tabs, foldable per device, at most 8 tabs each until "Show N more", hidden in the rail) into `TabList.svelte`'s
  `[data-synctabs-slot]` once `synctabs.list` has some to show; folding and "Hide from sidebar" go through
  `synctabs.setSidebar`, and the section reloads on `synctabs.changed`. The tab menu has "Send to device…" (a device list view)
  while the account has another device; the command palette lists "Send tab to <device>"; the page context menu has
  "Send page to device ›" (native). Private windows: none of it (403).
- Mirrored tab groups (SYNC-018): [`docs/bridge/sharedgroups.md`](../docs/bridge/sharedgroups.md). `GroupHead.svelte` shows the
  mirror mark of a `mirrored` group and `TabMenu.svelte` the "Mirror on all devices" / "Stop mirroring…" / "Add to new
  mirrored group" items; both use the lazy `src/components/sharedgroups/mirror.svelte.ts` (status from
  `sharedgroups.status`, kept current by `sharedgroups.changed`). Private windows: none of it.
- Pinned tabs sync (SYNC-050): [`docs/bridge/pinnedtabs.md`](../docs/bridge/pinnedtabs.md). No UI of its own (pinned
  tabs from other devices arrive in the `tabs` state as ordinary pinned tabs); the Settings → Sync switch "Pinned
  tabs" (and "Ambient mixes", AMB-011) is a type in `pages/settings/syncApi.ts`.
- Clipboard command warning (SAFE-004): [`docs/bridge/clipguard.md`](../docs/bridge/clipguard.md). No sidebar UI: the
  warning is a native notice bar (red or amber, `NoticeStyle`); the Settings → Privacy and security row "Clipboard
  commands" is `pages/settings/ClipGuardCard.svelte` + `clipguardApi.ts` (`clipguard.get` / `set` / `removeSite`,
  kept current by `clipguard.changed`).
- Split view and link preview (WS-001): [`docs/bridge/splitview.md`](../docs/bridge/splitview.md) (`split.*`
  commands, the `split.state` call and event, the link preview's `veyra://preview/` page and `preview.*` commands).
  The tab list's joined rows come from `split.state` (lazy `lib/splitMarks.ts`), not from `state.tabs`.
