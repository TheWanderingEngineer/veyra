# Veyra design v2: "Quiet precision"

The design direction of the 2026-12 redesign (the look before it is kept on the branch `design-backup-2026-12-01`,
tag `design-v1`). This file is the source of truth for the look and feel; tokens live in
`ui/src/styles/tokens.css`, finishes in `ui/public/finish.css`, motion in `ui/src/lib/motion.ts`, sounds in
`app/features/sounds/core/sfx_synth.cc`. Screenshots: `tools/design/shots.ps1` (before/after pairs in
`E:\veyra_wt\redesign-shots\`).

## 1. Principles

1. **The page is the picture, Veyra is the frame.** Chrome is one tone quieter than content. No line where
   spacing or a change of tone already separates two things.
2. **Sheets, not boxes.** What is selected or raised is a sheet lifted off the window: a lighter surface, a
   hairline ring and a two-part shadow (contact + ambient), lit from above. Depth is built from light, never from
   heavy borders.
3. **One accent, spent carefully.** Indigo / Iris marks exactly three things: where you are (the active marker),
   where the keyboard is (focus) and the one primary action of a view. Everything else is ink at different strengths.
4. **Concentric geometry.** One radius family (5 / 7 / 10 / 14); a nested corner is always the outer corner minus
   the padding, so shapes sit inside each other the way the two bars of the Fold do.
5. **Motion has mass.** Things answer the hand at once, travel on springs, come from where they were asked for and
   leave faster than they arrive. Nothing loops in the sidebar; nothing blocks input; everything can be interrupted.
6. **Sound is felt more than heard.** Short, soft, low, in one key. A sound confirms something that happened; it
   never announces itself.
7. **Calm is a feature.** Compact density stays. Features keep their places unless moving one clearly lowers noise.

## 2. Typography

- **Typeface: Inter** (variable, SIL OFL 1.1), bundled in `ui/src/assets/fonts/` as two woff2 subsets (Latin 73 KB,
  Latin Extended 133 KB loaded only when such a letter appears) with the weight and optical-size axes. Served from
  the page's own origin; never from the network. Other scripts fall through to the system fonts
  (Segoe UI Variable / SF Pro), which were the previous UI font. Why: the same metrics and rhythm on Windows and
  macOS (UI-006), a real optical display cut for large text, tabular figures, and a tall x-height that stays
  crisp at 11-13 px.
- **Two voices from one file.** *Text* (up to 18 px): Inter as drawn. *Display* (20 px and up: page titles, the
  clock, empty states): `font-feature-settings: var(--font-display-features)` (single-storey a, round punctuation),
  echoing the circle-built letters of the wordmark; weight 600, slightly tight.
- **Scale** (unchanged sizes, so nothing reflows): 10 / 11 / 12 / **13 sidebar** / **14 page body** / 15 / 16 / 18 /
  20 / 24. Weights 400 / 500 / 600. Numbers that change or line up (counters, sizes, times, the clock) use tabular
  figures. Small uppercase labels are avoided; section labels are 11-12 px, medium, secondary ink.

## 3. Color

Roles, each `light-dark(light, dark)`; neutrals are Ink and Paper with a breath of indigo.

| Role | Light | Dark | Use |
|---|---|---|---|
| `--bg` | `#f4f4f8` | `#111016` | the window: sidebar, page canvas |
| `--surface` | `#ffffff` | `#1b1a24` | sheets on the window: cards, fields |
| `--surface-raised` | `#ffffff` | `#24232f` | menus, popovers, dialogs |
| `--tab-active` | `#ffffff` | `#2a2936` | the active tab's sheet |
| `--surface-hover` / `-pressed` | ink 5 % / 8.5 % | paper 6 % / 10 % | hover and press washes |
| `--border` / `-strong` | ink 9 % / 15 % | paper 8 % / 14 % | hairlines |
| `--text-primary` | `#14131b` | `#f1f1f6` | 16:1 on the window |
| `--text-secondary` | `#5d5c6c` | `#a3a2b3` | 6:1 |
| `--text-tertiary` | `#6e6d7d` | `#908fa0` | 4.5:1+ on every sheet (0.4.0: was 3.6:1, now AA everywhere) |
| `--accent` | Indigo `#4b3fd1` | Iris `#a49bff` | active marker, focus, primary action |
| `--accent-soft` | indigo 10 % | iris 16 % | selected washes, chips |
| `--danger` / `--success` / `--warning` | `#c4281c` / `#18763a` / `#9a5b00` | `#ff8f85` / `#81c995` / `#e8b45c` | states |

**Private windows** keep their violet tint over every role (THM-010); the tint follows the same sheet logic
(lighter sheets on a quieter violet window). **Finishes** (THM-013) stay: six adjustable materials laid over these
roles. Matte, the default, is now "quiet precision" itself (flat window, lifted sheets, hairline rings, a whisper
of grain); the others keep their character with the new radii, sheets and elevation.

### Palettes (THM-014, 0.2.9)

Settings → Appearance → Colors swaps the accent and the neutrals' tint; every role above keeps its job.
`ui/src/lib/palette.ts` is the one source: it derives each token in OKLCH (in the sRGB gamut) from one accent per
theme. Twelve presets, each with a light and a dark face: Indigo (default, the table above), Ocean, Lagoon, Forest,
Amber, Ember, Rose, Plum, Graphite (no tint), and three gradients, Aurora, Sunset, Nebula. Custom: an accent (the
dark face is derived), an optional 2–3 stop gradient with an angle, used on accents (primary buttons, switches,
checks, the active tab's marker) and/or backgrounds (a light wash, 2.5–12 % of the stops), and a tint 0–100 (how
much of the accent's hue the window and sheets carry).

- **Contrast** (WCAG AA): text on the accent (and on every gradient stop used as a fill) and the accent as text on
  the window and on sheets are at least 4.5:1, the focus ring 3:1 on the window; a color that misses is moved in
  lightness only (hue kept), and the panel says "Adjusted for readability". Text roles (`--text-*`) never change.
- **Plumbing**: one pref, `appearance.palette` (synced like the rest of `appearance.`). The browser writes its `p*`
  colors on `<html>` as `data-fx-p*`, and `public/palette.css` maps them to the tokens with `attr()` +
  `light-dark()`, so every veyra:// page, the sidebar and its menus and popups paint in the palette from the first
  frame; the native strip and tab area use the same colors. Without a palette (Indigo) palette.css does nothing.
- **Motion**: a change crossfades (View Transition, 280 ms) unless reduced motion is asked for.
- **Untouched**: the Fold logo and app icon (THM-011), the New Tab live backgrounds, the private tint (THM-010,
  still laid over the palette), forced colors.
- The translate card follows it too (TRN-006, `cfg.look`).

### Themes (THM-007, 0.4.0)

Settings → Appearance → Theme. A theme owns the neutrals and the ink; the accent stays the user's choice on top of
it (its own, System, a preset or Custom), so every theme combines with every palette and gradient above.
`ui/src/lib/themes.ts` holds them (data only, `docs/bridge/themes.md`), each with a light and a dark face:

| Theme | Character | Accent (light / dark) |
|---|---|---|
| Veyra | ink and paper with a breath of indigo (the table above) | Indigo / Iris |
| Porcelain | white sheets on a cool white window, graphite ink | cobalt |
| Fjord | cool blue-grey, like water under a winter sky | glacier blue |
| Sandstone | warm linen and paper, sepia ink | terracotta |
| Sage | soft green-grey, calm | eucalyptus |
| Nightfall | deep ink-blue nights, brass in the day | gold / brass |
| Onyx | pure greys, no hue at all | ink (black / white) |
| Contrast | black on white and white on black, strong hairlines (7:1 text) | deep blue / sky |

- **What a theme sets**: window, sheets, menus, the active tab's sheet, three text strengths, its accent and the
  text on it, hairline strength. Washes, hairlines, disabled text and skeletons come from the theme's ink at low
  strength (`public/palette.css`); danger, success and warning are Veyra's, moved in lightness until they read.
- **Contrast**: `ui/tests/themes.test.mjs` checks every pair of every theme with every accent a user can combine
  with it (more than 5000 pairs): text 4.5:1 on every sheet (7:1 on Contrast), accent 4.5:1, focus ring 3:1,
  status colors 4.5:1.
- **System accent** (THM-004): the OS accent (Windows personalization, macOS accent color) derived with the same
  OKLCH math in the browser (`core/accent_derive.cc`) and followed live.
- **Density** (UI-008): Compact (default, rows 32 px) or Comfortable (rows and controls 36 px, menu rows 34 px).
- **First paint**: like palettes, the browser serves a theme as attributes on `<html>`, so no frame shows the
  wrong theme.

## 4. Space, radius, elevation

- **Space**: the 4 px grid (4 / 8 / 12 / 16 / 20 / 24). Rows 32 px with a 2 px gap (compact density, UI-008).
- **Radius**: 5 (chips, small buttons) / 7 (rows, buttons) / 10 (fields, menus, cards) / 14 (dialogs, panels) /
  full. The finish's "corners" setting scales all four.
- **Elevation**: `--shadow-1` a resting sheet (active tab, cards), `--shadow-popover` menus and dropdowns,
  `--shadow-3` dialogs and the palette. Each is a 0.5 px ring + contact shadow + ambient shadow; in the dark theme
  a 0.5 px light rim (`--rim`) catches the top edge instead of a border.

## 5. Motion

| Token | Value | For |
|---|---|---|
| `--motion-instant` | 40 ms | hover / press in |
| `--motion-micro` | 110 ms | hover / press out, small state changes |
| `--motion-standard` | 200 ms | rows, markers, popovers |
| `--motion-emphasis` | 280 ms | panels, the palette, drop settle |
| `--ease-glide` | spring, critically damped | rows making room, panels |
| `--ease-spring` | spring, about 4 % overshoot | arrivals and settles: a new row, a dropped tab, a popover, a knob |
| `--ease-out` / `--ease-exit` | `cubic-bezier(.16,1,.3,1)` / `(.4,0,1,1)` | fades in / everything leaving |

The springs are sampled from a damped mass-spring into CSS `linear()` (`tools/design/spring.mjs`), so CSS
transitions and Web Animations share the same physics.

- **What moves**: a new tab's row grows in from just above its place while its neighbours glide down; a closed row
  shrinks and fades while the neighbours close the gap at the same time; the active sheet's marker springs in; a
  dragged tab lifts (scale, deeper shadow), the list opens a gap where it would land, and on release it settles
  from the pointer into the gap; menus and popovers scale 96 % to 100 % from the control that opened them;
  switches, checkboxes and segments have a knob with a little overshoot; pressing a row or a button gives 1-2 % of
  squeeze.
- **What never moves**: text while you read it, layout during typing, anything on a loop in the sidebar (endless
  indicators there are stepped, PERF-006), anything longer than 300 ms (ANI-002).
- **Interruptible**: only `transform` and `opacity` animate (compositor, ANI-003); CSS transitions retarget from
  where they are, list moves are FLIP from the current visual place.
- **Reduced motion** (OS setting, ANI-004): movement becomes a 110 ms fade or nothing; the new tab scenes hold a
  still frame.
- **Submenus** (UI-052, 0.4.0): the open item is selected (a 20 % accent tint, a 2 px accent bar on its start edge,
  its chevron in the accent and turned toward the flyout); the flyout's edge takes the accent and a small caret on
  it points at the item (beside the menu: level with the row; over it in a narrow sidebar: under the item's
  chevron, the flyout as narrow as its list). The flyout grows out of the caret (scale 96 %, fade); the caret fades.
- **Quick Wheel** (UI-060, 0.4.0): no beam or arrow. The selected wedge lit in the accent (brightening toward the
  ring's edge) and, in the gap between it and the hub, a slim arc of light with round caps over a soft glow from the
  hub's rim are one layer, turned to the new wedge by a compositor transform with `--ease-out` (170 ms), so the
  ring is never repainted while the selection moves.
- **Top chrome** (UI-001, 0.4.0): the navigation row is 34 px (was 36) and the address field sits 6 px above the
  tab list (was 8).

## 6. Sound

Off by default (SFX-001: a browser that makes noise uninvited is not quiet); one switch in Settings > Sounds, or
the palette's "Turn sound effects on or off". When on, the default style is the new **Veyra** pack:

- **Character**: a soft felt tap with a short, warm, sine-like body: closer to a fingertip on a wooden desk than
  to a beep. No bright partials above about 3 kHz, 4-8 ms attacks (no clicks), tails under 220 ms for gestures,
  under 500 ms for the three "something finished" sounds.
- **One key**: every gesture is drawn from one pentatonic set (D major pentatonic over D4), so any two sounds
  that overlap are consonant. Opening goes up, closing goes down, the same interval mirrored.
- **Events**: tab open / close / switch, menu open / close, pin / unpin, **drop** (a dragged tab or group lands),
  **toggle** (a switch or checkbox flips), bookmark, download finished, error, button click. Each has its own
  switch and level; click and switch are the quietest.
- **Levels**: peaks between about -30 and -14 dBFS at the default volume (70); repeated cues get quieter; nothing
  in private windows unless asked; nothing while the system is busy (presentations, games).
- **Origin**: every sound is synthesized at run time by Veyra's own code (`sfx_synth.cc`): no samples, no files,
  no third-party audio. `tools/sounds/` renders the packs to WAV files for listening and review.

## 7. Iconography

Veyra's own 24-grid stroke set stays (straight terminals, one angle family, like the Fold mark), drawn at 16 px
with a 1.75 stroke, 14 px inside rows. Icons take `currentColor`: secondary ink at rest, primary on hover, accent
only when they show an "on" state.

## 8. Surfaces

- **Sidebar.** Window tone background; the address field is a quiet well that becomes a white sheet with the
  accent ring when focused. Tab rows: 32 px, 7 px corners, favicon + title in 13 px; hover is a wash that appears
  at once and fades out; the active tab is a sheet (`--tab-active`, `--shadow-1`) with the accent marker, title in
  medium weight. Close and mute buttons fade in on hover without moving the title. Pinned tabs are small sheets.
  Groups keep their tinted block with a rail. The "New tab" row is a quiet ghost button.
- **Footer.** Was: lockup, profile, offline pill, Stash, ambient + mixer, settings in one 44 px row, tight at
  the default width. Now: same controls, calmer order and weights (see "Placement").
- **Menus, popovers, dropdowns.** Raised sheets (10 px corners, `--shadow-popover`), 4 px padding, 28-32 px
  items with 7 px corners (concentric), shortcut hints in tertiary ink with tabular figures, separators as
  hairlines with 4 px of air.
- **Controls.** One family (`ui/src/lib/controls`): switch (spring knob), checkbox and radio (spring tick),
  slider (filled track, sheet thumb), segmented control (sliding sheet), select (same sheet as menus), buttons
  (neutral sheet / primary accent / quiet ghost / danger), text fields (well at rest, sheet + ring on focus),
  tooltips, toasts.
- **Internal pages** (settings, history, bookmarks, downloads, vault, profiles, error): window tone canvas, content
  on sheets with 10-14 px corners, display voice for the page title, a sticky translucent header, generous
  vertical rhythm (24 px between groups), lists as rows that behave like tab rows.
- **Command palette and find bar.** `--shadow-3` sheets; the palette's field is large (15 px), results are rows
  with the same hover / selected language as tabs.
- **New tab page.** See below.

## 9. New tab backgrounds

Twelve scenes (rain, aurora, night sky, snow, fireflies, embers, waves, lagoon, soft lights, dusk clouds, lava,
pastel flow), all generated from math in one fragment shader each: no images, no downloads.

- **Resolution.** Was: 40-60 % of the display's resolution, capped at 0.64 megapixels and stretched (soft, visibly
  pixelated drops and stars). Now: scenes with fine detail (rain, night, snow, fireflies, embers, waves) are drawn at
  the display's own resolution, soft ones at 50-75 % (they look the same), cap 2.4 megapixels (1080p and 1440p
  windows in full, 4K stretched). A machine that cannot keep the frame rate gets a lower resolution after about half
  a second (down to 45 %), never a stutter.
- **Frame rate.** 60 fps where things visibly fall or rise (rain, snow, embers), 30 fps for slow drifts. Was 24-30 on
  paper; measured on the 120 Hz display the old timer drew 40 (and 26) frames a second, unevenly. Frames are now
  paced to the display: 60.1 and 30.1 measured.
- **Rain, redrawn.** A night street far out of focus behind a misted window: large soft lights with halos in the
  mist; three sizes of resting drops that swell and dry; running drops that fall in fits and starts along meandering
  paths, wipe a clear trail and leave beads; every drop is a little lens (the street sharp, small, upside down) with
  a dark rim and a highlight.
- **Clean gradients.** Ordered dither of one 8-bit step instead of white noise: no banding, no visible grain.
  Stars are sized by the picture's height, so they are the same at every resolution.
- **Unchanged rules.** One WebGL context, one full-screen triangle, one draw per frame; nothing drawn while the page
  is hidden (measured: 0 draws); a still frame under reduced motion or the "Still" setting; the static poster first,
  the scene code as a lazy chunk after first paint.

## 10. Placement

- **The empty "Extensions" row is gone.** With no extension enabled the sidebar showed a labelled row between the
  address field and the tabs. Now "Extensions" is in the main menu and the row appears only while an extension is
  enabled (its manage button stays at the end of the row).
- **Settings navigation**: the two sound sections sit together (Ambient sounds, Sound effects), housekeeping
  together (Downloads, Memory, Updates, System); clusters are separated by space, not lines; navigation and content
  are centred as one composition. No setting or deep link id changed.
- **Bookmarks page** shares the frame of History and Downloads (full-width sticky header, the page scrolls as a
  whole, folder tree sticky).
- **New tab page**: a quiet Fold mark above the search field; the field lines up with the six-tile row; the
  Customize panel floats 8 px off the window edge as a sheet.
- **Toasts** in the sidebar sit above the footer (the footer's buttons stay clickable).
- **Destructive actions** are red (danger), not accent: "Delete forever", "Delete group", clearing the Stash.
- The footer keeps its controls and order; near the minimum width (200 px) the navigation row's eight buttons
  tighten so none is cut off.

## 11. Accessibility

Keyboard paths and ARIA are unchanged. Focus: a 2 px `--focus-ring` outline following the element's own corners
(offset 2 px on pages, 1 px in the compact sidebar; text fields show a 1.5 px ring plus a soft halo instead), on
every interactive element (forced-colors: system Highlight). Text contrast: WCAG AA on every role pair above; the
active tab is marked by shape (sheet + marker), not by color alone; error toasts carry an icon of their own shape.
Targets stay at least 24 x 24 px. Reduced motion: transitions collapse to about nothing, list rows fade, scenes
hold a still frame.

## 12. Measurements

Windows reference PC (i5-8600K, GTX 1080 Ti, 1920x1080 at 120 Hz), win-x64-dev test build, fresh temp profiles,
2026-12-01/02. Tools: `tools/design/shots.ps1 -Script shots_scenes.mjs -Cpu` (scenes), `tests/perf/measure_startup.ps1`.

**Size budgets** (`ui/vite.config.ts`; uncompressed, minified):

| Page | JS before | JS now | budget | CSS before | CSS now | budget |
|---|---|---|---|---|---|---|
| sidebar (`index`) | 94.00 | 94.19 | 94 -> **96** | 17.78 | 20.95 | 18 -> **22** |
| new tab | 69.77 | 69.85 | 70 | 16.50 | 20.71 | 20 -> **25** |
| settings | 71.47 | 71.70 | 80 | 16.18 | 22.71 | 20 -> **25** |
| history | 63.60 | 63.62 | 70 | 14.83 | 21.96 | 20 -> **25** |
| vault | 69.78 | 69.69 | 70 | 17.45 | 21.98 (+tokens) | 20 -> **25** |

Why: the shared tokens grew by about 1.8 KB per page (two `@font-face` rules, spring easings, layered elevation,
new roles, the dark text grade); pages with forms and lists share one kit (`styles/kit.css`, about 4 KB) instead
of private copies; the sidebar gained its motion. Fonts are assets, not CSS/JS: 73 KB (Latin, preloaded) + 133 KB
(Latin Extended, only when such a letter appears).

**Startup** (median of warm starts, ms from process creation; baseline = the same executable with the old UI):

| | Old UI (two rounds of 8 launches) | Design v2 (two rounds) |
|---|---|---|
| address field focusable, warm median (runs 3-8) | 589.5 / 596 | 571.5 / 563 |
| address field focusable, first launch of a fresh profile | 904 / 884 | 807 / 796 |
| window shown, typical warm | 325-366 | 323-366 |
| new tab page first paint, warm range | 566-724 | 569-746 |

No slowdown: the differences are inside the run-to-run noise of this machine (the typeface is preloaded with the
script; the larger stylesheets cost well under a millisecond to parse). Both stay over the 500 ms PERF-002 budget on
this dev build, as before (docs/PERF_REFERENCE.md).

**New tab scenes** (percent of one core over 8-15 s with the new tab page in front; "draws" = frames per second):

| Scene | Before: canvas, draws, GPU process + renderer | Now: canvas, draws, GPU process + renderer |
|---|---|---|
| rain | 994x600, 40.0/s, 11.7 % + 5.4 % | 1656x1000, 60.1/s, 10.9 % + 9.0 % |
| snow | 994x600, 40.1/s, 8.0 % + 6.0 % | 1656x1000, 60.1/s, 8.9 % + 6.8 % |
| night sky | 994x600, 25.6/s, 5.4 % + 1.7 % | 1656x1000, 30.1/s, 6.3 % + 5.2 % |
| aurora | 828x500, 26.0/s, 11.6 % + 4.4 % | 1242x750, 30.1/s, 8.6 % + 6.6 % |

So about 2.8 times the pixels and steadier, faster frames for about the same processor time (rain: 17.1 % -> 19.9 %
of one core, i.e. 2.9 % -> 3.3 % of this six-core machine). A hidden new tab page draws nothing (0 draws in 3 s,
checked before and after). The other eight scenes run at 30.1 draws a second at their new resolutions; their CPU was
measured only in the first pass, before the pacing fix (8-12 % + 4-6 % at 40 draws a second), so expect less.

## 13. Change log

- **Foundations** (lead): tokens, Inter, elevation, radius family, springs, shared kit, finishes retuned (Matte is
  the new default look; new tokens for keys, overlay grain and dialog depth), dark text grade, screenshot tools.
- **Sidebar** (lead): sheet for the active tab with a spring marker, instant hover / slow release, press squeeze,
  rows that grow in and shrink out while neighbours glide, drag lift and spring settle, calmer groups and pinned
  tiles, focus halo on the address field, empty Extensions row removed.
- **Sidebar overlays** (helper): main, tab, group, history, profiles and device menus; ambient mixer; omnibox
  suggestions; Stash; Shields; downloads; passwords; favorites and the bookmark editor; toasts; state panels.
- **Pages** (helpers): settings; history, bookmarks, downloads, profiles, error, sync-internals; vault, command
  palette, find bar; the new tab page's interface (search, tiles, clock, Customize, dialogs, widgets).
- **New tab scenes** (lead): section 9.
- **Sound** (helper + lead): the Veyra pack (default), one key for every gesture, drop and toggle events,
  `tools/sounds` (renders every sound to WAV and measures it); the sidebar cues drop and toggle.
- **Ambient mixer, second pass** (lead, after the owner's "cleaner, smoother, more premium"): the panel is one
  device in three parts. A player band across the top (play button with a halo while it plays, the mix's name and
  state, master volume whose track starts under the title, the level as a number); the body on a 12 px rhythm with
  no rules between sections; a toolbar band across the bottom (sleep timer left, "Save mix" as the one framed
  button, settings). The mixes are one rail that scrolls sideways under soft edges (saved mixes first, a hairline,
  then the presets; the wheel moves it and the playing mix is brought into view) instead of three ragged rows. The
  sounds are a full 4 x 2 grid with the three noises as a row of their own, so no row ends half empty (two columns
  of small keys in a 200 px sidebar). A layer's row is glyph, short name, track and its level as a number; the
  pointer over the row turns the number into Remove. With no YouTube source the section is one quiet row, "Add
  from YouTube"; its explanation shows under the field once that is open. **Playing against paused**: `--lit` is
  the accent while it plays and a neutral while paused, so paused, the play button is the only accent in the panel.
  Motion: keys and pills answer at once and squeeze on press, a lit key's glyph springs up, a layer's row grows in
  and shrinks out like a tab's, and because the panel is anchored at its bottom edge the sections above a change
  glide to their new place instead of jumping (`AmbientPopover.svelte`). Screenshots and checks:
  `tools/design/shots_ambient.mjs`.
- **Native first-paint colors** (lead): the window paints the title strip, the bookmarks bar, the find bar's frame
  and the tab area itself before the sidebar has reported its colors, from constants in the C++ code
  (`kLightBg`, `kDarkBg`, `kFinishBgs` in `app/core/veyra_window_frame.cc`; `find_bar.cc`, `palette_window.cc`,
  `settings.cc`, `tab_host_*`). They now hold the new palette for every finish, light and dark, normal and
  private, measured in the sidebar with `tools/design/chrome_colors.mjs`. **Run that tool again whenever `--bg`,
  `--text-primary`, `--surface`, `private.css` or a finish's top color or grain changes**, or the window flashes
  the old color at startup (`window_selftest.cc` compares the same values).
- **Palettes** (helper, 0.2.9): section 3, "Palettes"; `PaletteControls.svelte`, `lib/palette.ts`,
  `public/palette.css`; the translate card follows the look; `tests/design/palette_e2e.ps1` / `_mac.sh` (every
  preset light and dark, all finishes, first frame, forged values refused, screenshots).

**Not done / known leftovers**: tooltips are still the system's (`title`); the sidebar's collapse and expand is
not animated (the native view resizes at once); the palette's native window has square corners (the page cannot
round a window); pages still carry small "kit fix-up" blocks that the shared fix made unnecessary; the eight scenes
other than rain / night / aurora / snow kept their drawing code (they gained resolution, pacing and dither only);
the Glossy, Frosted, Satin and Paper finishes were retuned by token only and not reviewed surface by surface;
nobody has listened to the sounds (they were tuned by measurement); macOS was not built or looked at this round.
