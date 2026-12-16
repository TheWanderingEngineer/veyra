# gestures (trackpad, macOS)

Two-finger swipe between pages (OSM-002). No bridge commands in normal builds. Decision logic (CEF- and AppKit-free,
unit tested in `tests/unit/gestures_test.cc`): `app/features/gestures/core/swipe_model.{h,cc}`; AppKit side:
`app/features/gestures/gestures_mac.mm`. End to end: `tests/mac/gestures_e2e_mac.sh`.

- **Where.** Only over the active tab's page (the event's window and point are hit-tested against the page view),
  never the sidebar or other panels (the spaces' sidebar swipe is separate). Only when macOS's "Swipe between pages"
  (Trackpad › More Gestures) is on: `NSEvent.isSwipeTrackingFromScrollEventsEnabled`.
- **When it is a swipe.** A local event monitor follows each trackpad scroll gesture (phases may-begin … ended). The
  direction locks after 12 points of movement; it is a swipe only if clearly sideways (|dx| > 1.6 |dy|), there is
  history that way (content moving toward its left edge = Back: fingers right with natural scrolling, left without,
  as in Chrome and Safari; the other way Forward) and the page cannot use the movement. Until then every
  event goes to the page as usual.
- **Asking the page.** Once per gesture, only after the direction locked sideways with history that way (a vertical
  scroll never asks): `Runtime.evaluate` through the in-process DevTools protocol (`devtools::Call`, a few ms) of a
  small probe at the finger position: any element on the path from the point up that can scroll that way, the root's
  own horizontal scroll, a non-passive `wheel` / `mousewheel` listener, or an iframe / embed (unknown content) all
  leave the gesture to the page. No answer (busy or crashed page) also leaves it to the page.
- **The arrow.** A round badge comes in from the page's left (Back) or right (Forward) edge and follows the fingers;
  it fills with the system accent color once letting go would navigate: past 40 % of 240 points, or a flick
  (> 1.2 points/ms) past 15 %. Letting go earlier slides it away; the flick's momentum events after a swipe are
  swallowed (the page does not scroll from them). Letting go past the threshold runs `nav.back` / `nav.forward` in
  that tab's window.
- **Cost.** Only scroll events are looked at; no timer and no work between gestures; the probe runs at most once per
  sideways gesture.
- **Pinch to zoom and smart zoom** (two-finger double tap) are Chromium's own handling of magnify events and are not
  touched. **Quick Wheel's two-finger rest** (`docs/bridge/wheel.md`) is its own monitor: a rest opens the ring
  before any movement, a swipe is movement, so they do not meet.

Test hook (test builds only): `gestures.test` (sidebar) `{swipe: dx, dy?, steps?: 12, gapMs?: 16, y?: 200, force?:
bool}` posts a swipe (scroll events with phases made from CGEvents, posted to Veyra's own queue) over the active page
of the caller's window; `force` swipes even with the system setting off. Replies `{swipes, navigations, last:
'back' | 'forward' | '', enabled, state}`.

Windows: no swipe navigation (precision touchpads send a plain horizontal wheel to the page; see KNOWN_GAPS).
