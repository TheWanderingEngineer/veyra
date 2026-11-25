# ADR-0012: Custom window frame (title area, caption buttons, Snap Layouts)

- **Status:** Proposed, implemented for Windows (2026-11-22) and macOS (2026-11-26, see "macOS" below) and waiting
  for the developer's acceptance.
- **Deciders:** developer (owner)
- **Related requirements:** WIN-002, WIN-003, OSW-001, OSW-002, VT-004, UI-006, PLT-007
- **Related ADRs:** ADR-0001 (WebUI sidebar), ADR-0002 (tabs as native child windows)

## Context

WIN-002 asks for no OS title bar: Veyra's own top area with native caption buttons (right on Windows, traffic lights
left on macOS). WIN-003/OSW-002 require Windows 11 Snap Layouts when hovering the maximize button, which only works
when the window answers `WM_NCHITTEST` with `HTMAXBUTTON` over it, and Aero Snap drag-to-edge. The window must keep
the Windows 11 rounded corners, shadow, resize borders, system menu and min/max animations. Constraints from
ADR-0002: tabs are native child HWNDs (nothing drawn by Views or HTML can cover them), and the sidebar is an Alloy
`BrowserView` in an Alloy CEF Views window.

## Options

### A — CEF frameless window (`CefWindowDelegate::IsFrameless`) + `SetDraggableRegions`
CEF's frameless Views window has its own caption-less frame view: draggable regions become `HTCAPTION`, edges
become resize codes. It has no notion of caption buttons (no `HTMAXBUTTON`, so no Snap Layouts), Windows 11
shadow/rounded corners depend on Chromium's frameless code path, and HTML caption buttons would have to live in the
sidebar (left), not above the page.

### B — Keep the native frame, subclass the HWND (chosen for Windows)
The CEF window keeps `WS_OVERLAPPEDWINDOW`, so DWM still provides corners, shadow, border, Aero Snap, Snap Layouts
and animations. A window-procedure subclass (`app/platform/win/window_frame_win.cc`):
- `WM_NCCALCSIZE`: lets Windows compute the standard frame, then moves the client top back to the window top (the
  caption disappears; on Windows 10/11 the top edge has no invisible border). A maximized window keeps a top inset of
  the frame thickness (it hangs over the monitor edge); an auto-hide taskbar edge keeps one free pixel.
- `WM_NCHITTEST`: the system frame for left/right/bottom; inside the client area a top resize band (frame
  thickness, none when maximized/full screen), then the window code decides: caption buttons (`HTMINBUTTON`,
  `HTMAXBUTTON`, `HTCLOSE`), drag areas (`HTCAPTION`: the title strip and the sidebar's `-webkit-app-region: drag`
  regions, received through `CefDragHandler::OnDraggableRegionsChanged` for the sidebar document only), else
  `HTCLIENT`.
- Non-client mouse messages over the caption buttons are handled in the subclass (hover/press state, click on
  release) and never reach `DefWindowProc`, which would paint classic buttons. Caption drags, double-click and the
  top band go to `DefWindowProc` (system move/size loop, Aero Snap). Right-click on a drag area shows the system
  menu (`TrackPopupMenu` + `WM_SYSCOMMAND`).
- `DWMWA_USE_IMMERSIVE_DARK_MODE` follows the theme (border, system menu, Snap flyout).

The title strip (32 DIP) above the page and its three 46 × 32 DIP buttons are Views (`CefPanel` + `CefLabelButton`),
painted by the window code in the sidebar's colors. Glyphs are drawn as bitmaps per scale factor
(`window::DrawCaptionGlyph`): Views replaces private-use code points (Segoe Fluent Icons) with U+FFFD.

### C — Caption buttons as a native owner-drawn child HWND
Possible, but needs its own DPI handling and painting, and hit-test routing through `HTTRANSPARENT`; no benefit
over B since the strip area belongs to the top-level window anyway.

## Decision (proposed)

**Option B on Windows.** macOS uses option A's documented path instead (`IsFrameless` + `WithStandardWindowButtons`
+ `GetTitlebarHeight`: traffic lights over Veyra's own top row; the sidebar leaves `SystemButtonsInset()` free at its
top-left through the `layout` event's `inset`). The decision is behind `app/platform/window_frame.h`
(`UseFramelessCefWindow`, `DrawsOwnCaptionButtons`).

**macOS (2026-11-26).** CEF's own frameless drag handling is not relied on: `app/platform/mac/window_frame_mac.mm`
installs an `NSEvent` local monitor for left mouse-down events that asks the same `FrameHitTest` (strip, sidebar drag
regions) and hands caption presses to `-[NSWindow performWindowDragWithEvent:]` (the system's move: tiling, Spaces),
consuming them; a double click runs the user's `AppleActionOnDoubleClick` (zoom, minimize, nothing). The titlebar is
44 DIP so the lights' centers sit 22 DIP down, level with the sidebar's buttons; `SystemButtonsInset()` is measured
from the live zoom button (AppKit's positions differ between macOS versions: 20/43/66 pt on macOS 26). The sidebar's
nav row is two rows on macOS (title bar row with the lights' corner and the tools, then Back / Forward / Reload):
the lights plus eight buttons do not fit 264 px. Full screen is AppKit's (green button) or Veyra's (Ctrl+Cmd+F,
sidebar hidden); `inset` is 0 in full screen. The native tab container is a sibling above the Views content view,
not a child: Chromium's `BridgedContentView` hit-tests foreign subviews as itself.

All geometry the frame and the native tab container use is **client-relative**, scaled by the window's own display
(`VeyraWindow::ClientRectPx`): Chromium's screen-wide DIP space can map a rectangle to another monitor's scale (seen
with `--force-device-scale-factor` and two monitors, where `CefDisplay::ConvertScreenRectToPixels` put the caption
buttons ~385 px off).

## Consequences

- Chromium's own `WM_NCHITTEST`/`WM_NCCALCSIZE` handling is bypassed for this window; everything else (full screen,
  `WM_DPICHANGED`, activation, `WM_SYSCOMMAND`) still reaches Chromium. Full screen (no `WS_THICKFRAME`) is left to
  Chromium entirely.
- The strip costs 32 DIP above the page, about what the OS caption cost (≈ 31 DIP at 100 %), so VT-004's "reclaimed
  title bar" is only partly met: the toolbar is in the sidebar and the caption is Veyra's, but there is still a strip
  (it shows the page title and is a drag area).
- Verified automatically (`--veyra-window-test`, `tests/window/window_e2e.ps1`, also at 125 % / 150 % forced scale):
  hit codes for buttons, strip, sidebar drag region, top band, borders, tab list and page (routed like a real mouse
  message: deepest child window first); maximize/restore/minimize/close through synthetic clicks sent to the
  window's own HWND; double-click maximize/restore. **Not** verified automatically (needs a real mouse; no global
  input in tests): the Snap Layouts flyout appearing, Aero Snap drag-to-edge, Snap Groups, the system menu, the
  rounded corners and shadow on screen.
- Re-verify on every CEF major upgrade: Chromium may change how it handles non-client messages for native-frame
  Views windows.
