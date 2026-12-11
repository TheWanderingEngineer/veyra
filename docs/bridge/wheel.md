# Quick Wheel bridge (UI-060)

Hold the right mouse button on a page and a ring of actions opens at the pointer; move toward one and let go (or
click it, in click mode). A quick right-click still shows the normal context menu.

Code: `app/features/wheel/` (model `core/wheel_model.h`, gesture math `core/wheel_gesture.h`, overlay
`wheel_overlay.h`, platform parts `wheel_platform.h` / `wheel_win.cc` / `wheel_mac.mm`, settings `wheel_feature.cc`),
the window side `app/core/veyra_window_wheel.cc`, the ring page `ui/wheel.html` + `ui/src/pages/wheel/`, the settings
section `ui/src/pages/settings/QuickWheelSection.svelte` + `wheelApi.ts`.

## How it opens

| Platform | Hold detection | Normal menu |
|---|---|---|
| Windows | A `WH_GETMESSAGE` hook on the UI thread (Veyra's own windows only) sees right presses on a tab's page. Held still (6 DIPs) for the hold time, it posts a right release to that window, so Chromium raises the context menu for the press now; `RunContextMenu` takes the hold and opens the wheel instead (`callback->Cancel()`). The user's real release is the wheel's (the overlay holds the mouse capture). | Released or moved before the hold time: nothing changes. |
| macOS | The menu comes on the press. `RunContextMenu` waits up to the hold time in an event tracking loop (`NSEventTrackingRunLoopMode`) for the release or a move; held still, the wheel opens. While open, an `NSEvent` local monitor follows the pointer. `VeyraApplication sendEvent:` is not touched. Trackpad: also two fingers resting without a press (below). | The menu shows at the release, or at the hold time when moved. |

**When the wheel never opens (the safe rule):** a text field (its edit menu stays), a press with another button held
(text selection, drags, a video's own control drags), a pointer that moved more than 6 DIPs before the hold time (a
page's right drag), a page that cancels `contextmenu` (it keeps its own behaviour; on Windows it sees the right
release at the hold time instead of at the real release), the wheel switched off, the sidebar and other Veyra UI, or
fewer than 2 actions that can run there. Each of these shows (or not) the normal menu exactly as without Veyra.

## macOS trackpad: two fingers resting (no press)

Rest two fingers on the trackpad without pressing, for the hold time: the wheel opens at the pointer. Slide the
fingers toward an action (the selection follows their movement; the ring does not move the pointer) and lift them to
run it; lifting in the middle cancels. In click mode lifting keeps the ring open: move the pointer to an action and
click or tap. Setting `wheel.fingers` ("Trackpad: hold two fingers", on by default; Settings shows it on the Mac only;
synced, Windows ignores it).

Code: `core/finger_hold.h` (the rule, CEF-free, `tests/unit/wheel_finger_test.cc`), `wheel_mac.mm` (`InstallFingers`:
one local `NSEvent` monitor of Veyra's own scroll / magnify / rotate / swipe / smart zoom / button / key events),
`veyra_window_wheel.cc` (`FingerHooks`: where it may arm, `OpenWheelByFingers`), `wheel_overlay.h`
(`OpenRequest::fingers`, `FingersMoved`, `FingersLifted`).

**The signal is the trackpad's scroll stream** (`NSEvent.phase` / `momentumPhase`), which every app gets without
opting in to raw touches: two fingers touching send a scroll event with phase *may begin*; moving them sends *began*
/ *changed*; lifting sends *ended* (after a scroll) or *cancelled* (never moved); a flick goes on with momentum
events.

| Step | What happens |
|---|---|
| *may begin* | Arms if: Veyra is the active app and the event's window is key; no mouse button is down; the view under the pointer is inside a tab's page (never the sidebar, popovers or other Veyra UI); that window has no page in full screen; `wheel.enabled` and `wheel.fingers` are on; no ring is open; no momentum event in the last 150 ms (fingers that stop a flick) and no key in the last 600 ms (fingers resting while typing). The event itself always passes (it stops a flick in the page). |
| *began* or more than 1.5 points of *changed* before the hold time | A scroll: left alone for the rest of the contact. |
| *ended* / *cancelled* before the hold time | Nothing (a two-finger tap, a short touch). |
| A press, a key, a pinch, rotate, swipe or smart zoom | The gesture ends (a two-finger click is a right press: its own menu or mouse hold). |
| Hold time reached | The overlay page was woken 160 ms before. The window asks the page what is under the pointer (`core/wheel_hit_test.h`: one DevTools `Runtime.evaluate` of a bounded script in the main frame, no event reaches the page; 3-8 ms) and opens the ring of that context (link, image, video, selected text under the pointer, Veyra page, page). A text field: no ring. If the fingers moved or lifted meanwhile, nothing opens. |
| Ring open | *began* / *changed* deltas move a virtual pointer from the ring's centre (finger direction, whatever "natural scrolling" says; clamped to 96 DIPs so turning is quick) and are swallowed: the page does not scroll. The same selector as the mouse (angle, dead zone 24 DIPs, 6° hysteresis). |
| *ended* / *cancelled* | The lift: runs the selection (centre: nothing) or, in click mode, keeps the ring. The end event passes (the page's scroll sequence closes); the momentum after it is swallowed (until it ends, at most 2.5 s). |
| A press or a key while open | Closes it, runs nothing; the press and Esc are swallowed, other keys pass; the rest of that touch never scrolls the page. |

Every event is decided at once (no waiting, no page round trip in the monitor): a scroll that is not taken reaches
the page with no added delay (the e2e measures the monitor: tens of µs per event).

Test command `wheel.testFingers {type, x, y, dx?, dy?}` (with `--veyra-wheel-test`): `down` (*may begin*), `move`
(*began* / *changed* by the finger movement dx, dy), `up` (*ended* / *cancelled*), `flick` / `flickEnd` (momentum).
They are NSEvents made from CGEvents and posted to Veyra's own event queue (never to the system); in test builds the
made event carries Veyra's window through an undocumented event field and a CoreGraphics SPI, so AppKit dispatches
it to the page like a real one. `wheel.testState` adds `fingers` (the recognizer's state), `fingersEvents`,
`fingersMaxUs`.

## The overlay

`veyra://wheel/` (overlay-only: tabs refuse it) is rendered off-screen by a transparent Alloy browser of the global
context (60 fps, `background_color` 0) and shown in a per-pixel transparent, non-activating window owned by the
browser window (Windows: layered `WS_POPUP` + `UpdateLayeredWindow`; macOS: a non-opaque `NSPanel` child window).
It is created 2.5 s after the first window opens and stays (hidden) between openings, so an opening places the
window, unhides the browser and runs one script. The page has no bridge: the browser calls
`veyraWheel.open(state)` / `select(i)` / `close(chosen)` / `replace(state)` and reads its console lines
(`VEYRA_WHEEL ready|shown <ms>|closed|frames ...`). The selection is computed in the browser
(`wheel_gesture.h Selector`: angle, centre dead zone, 6° hysteresis); the page draws the eased highlight.

`state`: `{wedges: [{id, label, icon}], outer, inner, surface, labels, compact, theme, finish, fx: {<param>: 0..100,
<palette attr>: "#rrggbb"}, private, click, perf, selected}`.

## Settings commands (from `veyra://settings`)

| Command | Args | Reply |
|---|---|---|
| `wheel.get` | — | the state below |
| `wheel.set` | any of `enabled` (bool), `holdMs` (250, 500, 700, 1000, 1500, 2000), `activation` (`"release"`, `"click"`), `labels` (bool), `size` (`"comfortable"`, `"compact"`), `sync` (bool), `fingers` (bool, the Mac trackpad gesture) | the state; `400` for a bad value (nothing changes) |
| `wheel.setActions` | `{context, actions: [{id, on}]}`: the context's list in ring order | the state; `400` for an unknown context, an action of another context, or fewer than 2 / more than 8 enabled |
| `wheel.reset` | `{context}` or `{all: true}` (every wheel setting but this device's sync switch) | the state |

State: `{enabled, holdMs, activation, labels, size, sync, fingers, holdChoices: [ms], contexts: {<context>: {actions: [{id,
on, label, icon}], defaults: [id]}}}`. Contexts: `page`, `link`, `image`, `selection`, `video`, `veyra`.

Event `wheel.changed` (same data) after any change, also from sync.

Prefs: `wheel.enabled`, `wheel.holdMs`, `wheel.activation`, `wheel.labels`, `wheel.size`, `wheel.fingers`, `wheel.actions.<context>`
(comma-separated ids in ring order, `!` = off; read leniently: unknown and repeated ids dropped, missing ones added
off, at most 8 on), all synced with the settings collection (`settings_sync.cc`) unless this device's `wheel.sync`
(never synced) is off.

## Default rings (clockwise from the top)

The context comes from Chromium's context menu data, first match wins: link, selected text, image, video, a
`veyra://` page, page. (A link wins over selected text: macOS selects the link under a right press.)

| Context | Up | | Right | | Down | | Left | |
|---|---|---|---|---|---|---|---|---|
| page | New tab | Screenshot | Vault | Send | Stash | Reopen | Back | Command |
| link | Open in new tab | Background tab | Vault | Send | Stash | Copy link | Back | Private window |
| image | Open image | Copy image | Vault | Save image | Stash | Copy address | Back | Command |
| selection | Search | Translate | Vault (quote note) | New tab | Stash | Copy | Back | Command |
| video | Pop out (PiP) | Speed | Vault | Send | Stash | Link at time (YouTube) | Back | Mute tab |
| veyra | New tab | Reopen | Open Vault | Downloads | Open Stash | History | Back | Command |

**Pomodoro (Focus, Skip; any context, not in the default rings).** They act on the most recently used Pomodoro with
an open tab, else the most recently used Pomodoro, without bringing its tab forward: Focus reads "Start focus",
"Start break", "Pause" or "Resume"; Skip can run while a phase runs or is paused; both are dimmed when there is no
Pomodoro. The page applies the action itself (docs/bridge/workspace.md "Pomodoro from the browser"); with no tab
open the timer opens in a background tab. Reported as `pomodoro=toggle` / `pomodoro=skip`.

**Slots never move (muscle memory).** The ring always has the context's configured number of slots (8 by default),
slot i at i × 360 / count degrees clockwise from the top. An action that cannot run in the moment keeps its slot,
drawn dimmed (no plate, faded icon and label) and never selectable: pointing at it highlights nothing, releasing or
clicking there runs nothing (`wheel::RingSlots`, `WedgeView::enabled`, state `wedges[i].off`). Cannot run: Back
without history, Vault / Stash in private windows, Send with no other device, Link at time off YouTube, Copy image
for an image without pixels. The ring opens when at least one slot can run. Vault / Stash while not signed in to
Veyra Sync stay available: running one opens the Vault page / the Stash panel, which offer the sign-in. Send with
several devices opens a second ring of device names (click to choose).

## Test commands (`--veyra-wheel-test`, test builds only, from the sidebar)

`wheel.testSetup`, `wheel.testState` (overlay state, menus, menu requests, decision trace, close reason, tabs),
`wheel.testTabPoint {x, y}`, `wheel.testMouse {type: down|move|up|ldown|lup|click|drag, x, y, toX?, toY?}` (posted to
Veyra's own window; `click` and `drag` queue the press with its release / move, as real input arrives),
`wheel.testFingers {type, x, y, dx?, dy?}` (Mac trackpad, above), `wheel.testCancel`, `wheel.testPerf {on}`, `wheel.testFrame` (the overlay's last frame as a base64 PNG: the e2e draws
it over a DevTools capture of the page for its screenshots, no screen capture). In test mode the normal menu is counted
and cancelled, and copies are recorded instead of written to the clipboard. `tests/wheel/wheel_e2e.ps1`,
`tests/wheel/wheel_e2e_mac.sh`.
