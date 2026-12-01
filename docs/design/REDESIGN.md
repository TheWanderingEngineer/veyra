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
| `--text-tertiary` | `#7f7e8e` | `#7d7c8c` | 3.6:1+, decoration and repeated hints only |
| `--accent` | Indigo `#4b3fd1` | Iris `#a49bff` | active marker, focus, primary action |
| `--accent-soft` | indigo 10 % | iris 16 % | selected washes, chips |
| `--danger` / `--success` / `--warning` | `#c4281c` / `#18763a` / `#9a5b00` | `#ff8f85` / `#81c995` / `#e8b45c` | states |

**Private windows** keep their violet tint over every role (THM-010); the tint follows the same sheet logic
(lighter sheets on a quieter violet window). **Finishes** (THM-013) stay: six adjustable materials laid over these
roles. Matte, the default, is now "quiet precision" itself (flat window, lifted sheets, hairline rings, a whisper
of grain); the others keep their character with the new radii, sheets and elevation.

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

The animated scenes are redrawn for quality at the display's own resolution, with frame pacing matched to the
display, and stay cheap: one full-screen triangle, no textures uploaded per frame, nothing drawn while the page is
hidden, a still frame under reduced motion. Details and measurements: section 12.

## 10. Placement

Notable moves are listed here as they land (section 13).

## 11. Accessibility

Keyboard paths and ARIA are unchanged. Focus: a 2 px `--focus-ring` outline, offset 2 px, following the element's
own corners, on every interactive element (forced-colors: system Highlight). Text contrast: WCAG AA on every
role pair above; the active tab is marked by shape (sheet + marker), not by color alone. Targets stay at least
24 x 24 px.

## 12. Measurements

Filled in with the implementation (budgets, startup, new tab page CPU / GPU).

## 13. Change log

Filled in with the implementation.
