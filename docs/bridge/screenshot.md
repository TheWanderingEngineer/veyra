# Screenshot tool bridge (PG-007)

"Take screenshot" (command `screenshot.open`, default shortcut **Ctrl+Shift+X / ⇧⌘X**: Ctrl/Cmd+Shift+S is the
Stash's), the Quick Wheel's Screenshot item and the page's context menu ("Take screenshot") open the tool over the
page. The page is frozen first (one `Page.captureScreenshot` of the tab); the overlay shows that picture 1:1, so what
the user selects is what was on the screen. Running the command again closes it (toggle). Esc closes it at every step.

Code: `app/features/screenshot/` (feature `screenshot_feature.cc`, overlay window `screenshot_overlay.{h,cc}`, region
maths and file names `core/screenshot_core.{h,cc}`), the window hook `VeyraWindow::ScreenshotTarget`
(`app/core/veyra_window_screenshot.cc`), saving `DownloadsFeature::SaveGeneratedFile`, the page `ui/screenshot.html`
+ `ui/src/pages/screenshot/` (`shot.ts` is the page's arithmetic).

## How it works

- **Overlay.** A frameless top-level window (Alloy browser view, like the command palette) exactly over the page
  area (screen DIPs), owned by the browser window. Created per capture, destroyed after it: nothing stays in memory
  or runs between captures. One at a time. It covers native tab windows (Windows) and both Mac tab styles. It
  closes when another window is activated (after it had the focus) and when its page's renderer dies.
- **Modes.** *Region*: drag; the size readout shows device pixels. *Visible*: the frozen picture. *Full page*:
  `Page.captureScreenshot` with `captureBeyondViewport` and a clip of the page's CSS content size
  (`Page.getLayoutMetrics`), limited to 16384 px per side and 120 M pixels (`PlanFullPage`: a longer page keeps its
  top part and says so). Fixed headers appear once, at the top. *Element*: the element under the pointer
  (`elementFromPoint`, small inline pieces widened to their block); on screen it is cut from the frozen picture,
  partly off screen it is captured with the same clip mechanism.
- **HiDPI.** The picture is in device pixels; overlay CSS px × (picture width / view width) gives picture pixels,
  rounded outwards. Page zoom maps element rectangles (`zoom = 1.2^level`).
- **Editor.** Crop, redact (pixel blocks of 12 CSS px, unreadable), highlight box, arrow, undo; steps are kept in
  picture pixels and drawn in order; Ctrl/Cmd+Z, +C, +S. Annotations use the theme's accent color.
- **Output.** *Copy*: PNG on the clipboard (`vault::clipboard::WriteImage`). *Save*: PNG or JPEG (92 %) into the
  downloads folder (`downloads.directory`, else the OS Downloads folder; never asks), named
  `Screenshot 2026-12-16 at 10.42 – example.com.png` (unique: `… (1).png`), listed in Veyra's downloads as a
  finished download (private windows: memory only). *Vault*: shown when the Vault is usable (signed in) and the
  window is not private; uploads with `AddNative` like a dropped file. An unedited PNG is sent back by name
  (`original`), not re-encoded. Nothing leaves the computer unless the user chooses Vault.

## Page commands (overlay page only; its own message router, 160 MB limit)

| Command | Args | Reply |
|---|---|---|
| `screenshot.init` | `{}` | `{png (base64), width, height (device px), viewWidth, viewHeight (CSS px), zoom, name, vault, private}` |
| `screenshot.hit` | `{x, y}` (overlay CSS px) | `{rect: {x, y, width, height} (overlay px), doc: {…} (page CSS px, document), tag}` or `{}` |
| `screenshot.capture` | `{kind: "full"}` or `{kind: "element", doc: {x, y, width, height}}` | `{png, width, height, truncated}` |
| `screenshot.copy` | `{data?: base64 PNG, original?: "frozen"\|"capture"}` | `{ok}` |
| `screenshot.save` | `{data? \| original?, format: "png"\|"jpeg"}` | `{path, name}` |
| `screenshot.vault` | `{data? \| original?, format}` | `{queued}`; 503 without a usable Vault |
| `screenshot.close` | `{}` | `{ok}` |

Errors: 400 bad arguments, 403 another frame or page, 409 a capture is running, 410 the tool is closing or the page
is gone, 413 request too large, 500 capture / write failed.

## Test hooks (`VEYRA_TEST_HOOKS`, `--veyra-screenshot-test`)

Copies and Vault uploads are recorded instead of done, the overlay stays open when it loses activation, and the
sidebar may call `screenshot.testState` (`{open, ready, opened, closed, live, browsersCreated, browsersClosed,
clipboard: {bytes, width, height}, copies, vaulted}`) and `screenshot.testClose`. E2e: `tests/screenshot/`.
