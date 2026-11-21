# Veyra brand guide

Status: **approved, v1.0 (2026-11-21).** The developer chose the **Fold** mark and the slogan **"The web, quietly."** Crest and Horizon are kept only for reference. Three icon concepts were explored. Open `preview.html` to compare them side by side: every size, light and dark, a Dock, a taskbar, a browser window with vertical tabs, the lockups, the palette and the slogans.

Brand feel: **sleek, minimal, clean, simple, productive.** Calm and premium, never loud.

---

## 1. Recommended mark: Fold

![Fold](png/icon-fold-256.png)

**What it is.** Two straight, parallel-edged bars make a V. The right bar tucks *behind* the left one, and a narrow gap separates them.

**What it means.** Two devices, one continuous thread. Self-hosted, end-to-end encrypted sync is the feature that sets Veyra apart, and the mark reduces it to the first letter of the name. The idea does not depend on the meaning, though. Read without it, Fold is simply a strong, quiet V.

**Why Fold over the others.**
1. It has the most direct link to the name. People read it as a V at every size, including the 16 px favicon (checked on rasterized output; see §9).
2. It works in one flat color, because the gap carries the fold in monochrome. Two tones are a bonus, not a requirement.
3. It is built from straight edges at a single angle, which matches the calm, productive tone. That angle is shared with the `v` and `y` of the wordmark, so mark and logotype feel like one system.

### The alternatives (kept for comparison)

| Concept | Idea | Strengths | Why not first |
|---|---|---|---|
| **Crest** | An inverted rounded triangle cut once horizontally. The top band is the browser frame, the body is the page, and the silhouette suggests a V and a shield. | Holds the most meaning (frame + content + privacy). Very bold at 16 px. | It can read as a dropdown arrow, a funnel/filter icon or a yield sign. The dark plate disappears on dark backgrounds (it needs its hairline edge). |
| **Horizon** | One monoline stroke: a level horizon that dips once into a V. | The calmest of the three, and it matches a stroke UI icon set (Lucide/Phosphor). | Weakest at small sizes, and it can read as a bird or a moustache. A wide, short glyph wastes the square. |

### How each concept stays clear of other browser brands

- **No globe, orb, swirl, fox, lion, compass, onion or multicolor circle** in any concept.
- **Fold vs. Vivaldi:** Vivaldi uses a red plate with a rounded, single-stroke V that ends in a dot. Fold is indigo, built from two straight bars with a visible tuck, with no dot and no curves.
- **Fold vs. Vue.js:** Vue nests two chevrons (outer and inner V). Fold's bars sit side by side and overlap, not nested.
- **Crest vs. Brave/Tor:** no animal or onion. The shield idea comes only from the silhouette.
- **Indigo vs. others:** Firefox, Brave and DuckDuckGo are orange, Opera and Vivaldi red, Chrome multicolor, Edge blue-green, Safari blue, Tor purple with an onion. Veyra's blue-violet indigo with neutral plates is distinct among them. Linear-style products use similar indigos, but no browser does.

---

## 2. Icon specification

| Item | Value |
|---|---|
| Canvas | 1024 × 1024 |
| Plate (macOS Big Sur+ grid) | 824 × 824 at (100, 100), corner radius 185 (`rect rx`; Apple's true shape is a continuous-curvature squircle, so use Apple's template mask if pixel-exact parity matters) |
| Plate fill | vertical gradient `#5D51E3` → `#3A2FB0` (subtle; flat fill `#4B3FD1` also works) |
| Shadow | `feDropShadow` dy 12, blur 14, `#0B0A1A` @ 26 % |
| Glyph | front bar `#FFFFFF`, back bar `#C9C3FF` (Lavender); glyph box ≈ 475 × 405, sitting about 12 px below geometric centre for optical balance (a V is top-heavy) |
| Bar width / gap | 136 / 22 at plate scale (124 / 20 in the base geometry, scaled 1.1×) |
| Small variant (`-16`) | full-bleed 16 × 16 plate, `rx 3.6`, no gap, bars ≈ 3.1 px wide |

**Which file at which size**

| Target size | Use |
|---|---|
| 16–24 px (favicon, tab, Windows small icon, `.ico` 16/20/24) | `icon-fold-16.svg` |
| 32–48 px | `icon-fold-16.svg` (it scales cleanly) or `icon-fold.svg` |
| ≥ 64 px (Dock, Start menu, installer, About) | `icon-fold.svg` |
| In-app chrome, menus, Windows taskbar overlays, tray | `icon-fold-flat.svg` (light UI) / `icon-fold-flat-dark.svg` (dark UI) |
| One-color contexts (macOS template image, embossing, fax-grade print) | `icon-fold-mono-black.svg` / `icon-fold-mono-white.svg` |

**Packaging notes.** Build `.icns` (macOS) from the PNG set via `iconutil` and `.ico` (Windows) from 16/20/24/32/48/256 renders. Use the `-16` artwork for 16–24 px entries. On macOS 26 the system favours layered icons (Icon Composer). The plate gradient and the two bars split naturally into background / back / front layers.

---

## 3. Clear space and minimum size

- **Clear space:**
  - Mark alone: keep at least **one bar width** (≈ 30 % of the mark's width) empty on every side.
  - Lockups and the wordmark: keep at least **the x-height of the wordmark** (the height of the `e`) empty on every side.
  - Never let text, edges or other logos enter that zone.
- **Minimum sizes:**
  - App icon with plate: 32 px. Below that, switch to the `-16` variant.
  - Flat mark: 12 px tall on screen, 4 mm in print.
  - Horizontal lockup: 96 px wide on screen, 25 mm in print.
  - Stacked lockup: 64 px wide on screen.
  - Wordmark alone: 56 px wide on screen.

## 4. Do / Don't

**Do**
- Use the supplied files. Pick the `on-light` / `on-dark` (or `flat` / `flat-dark`) version that matches the background.
- Use the mono versions whenever only one color is available.
- Keep the mark upright and the bars in their proportions.
- Place it on Paper, Ink, Indigo or a calm photograph with enough contrast.

**Don't**
- Rotate, skew, outline, bevel or add glows or 3D effects.
- Swap the bars' order (the left bar is always in front) or close the gap.
- Recolour the mark in multicolor gradients or non-palette hues. Theme accents may tint *UI*, not the logo.
- Put the Indigo flat mark on Ink or other dark backgrounds: contrast is 2.6:1. Use `flat-dark` (Iris) or mono-white.
- Set "Veyra" in another font as a substitute wordmark, or put the wordmark in a container shape.
- Crowd it: respect the clear space.

---

## 5. Logo

- **Wordmark:** lowercase **`veyra`**, in custom geometric letterforms drawn as filled outlines. No font is involved, so there is no font dependency or license.
  - Construction: x-height 100 units, stem 16 units (16 % of x-height), round letters built from circles (R 51 / r 35) with 1 unit overshoot, diagonals at the same ≈20° as the Fold bars, flat-cut terminals, a single-story geometric `a`, and a short-shoulder `r`.
- **Why lowercase:** it is calmer and less shouty than capitals. Four of the five letters sit in one even x-height band, which keeps the logo compact in a 40 px title bar or sidebar header. The `v` and `y` repeat the mark's diagonal, so the logotype echoes the icon. In running text the name is always written **Veyra** (capital V). Only the logo is lowercase.
- **Lockups** (all use the Fold mark):
  - Horizontal: mark height = 1.5 × x-height, centred on the x-height band; gap = 0.36 × mark width.
  - Stacked: mark centred above the wordmark, 64 units between mark and x-height top.
  - On light: mark Indigo (front) + Violet `#8478F0` (back), wordmark Ink.
  - On dark: mark Iris (front) + `#6E62EC` (back), wordmark Paper.

## 6. Color

| Role | Name | Hex | OKLCH | Notes |
|---|---|---|---|---|
| Primary accent | **Indigo** | `#4B3FD1` | 0.479 0.214 278.3 | Buttons, links, focus on light; icon plate |
| Accent on dark | **Iris** | `#A49BFF` | 0.738 0.142 286.5 | Links, focus, active-tab marker in dark theme |
| Secondary tint | **Lavender** | `#C9C3FF` | 0.843 0.083 289.1 | Decorative only (back bar, highlights). Never as text on light |
| Neutral dark | **Ink** | `#13121A` | 0.187 0.016 290.5 | Text on light; dark theme background |
| Neutral light | **Paper** | `#F7F7FA` | 0.977 0.004 286.3 | Light theme background; text on dark |
| Secondary text, light | **Slate** | `#5F5E6E` | 0.489 0.025 288.3 | |
| Secondary text, dark | **Fog** | `#A09FB0` | 0.709 0.025 288.5 | |
| (support) | Violet | `#8478F0` | 0.641 0.174 284.9 | Back bar of the mark on light. Graphics only (3.5:1 on white) |

Neutrals carry a trace of the accent hue (≈ 288°), so grays feel related to the brand instead of dead.

**WCAG checks** (computed with the WCAG 2.x relative-luminance formula in `source/build_brand.py`):

| Pair | Ratio | Result |
|---|---|---|
| White on Indigo (primary button) | 7.17 : 1 | AA (AAA) |
| Indigo on Paper (link) | 6.70 : 1 | AA |
| Ink on Iris (dark-theme button) | 7.71 : 1 | AA (AAA) |
| Iris on Ink (dark-theme link) | 7.71 : 1 | AA (AAA) |
| Iris on Ink-2 `#1D1C27` (raised dark surface) | 6.98 : 1 | AA |
| Ink on Paper (body) | 17.39 : 1 | AAA |
| Slate on Paper | 5.93 : 1 | AA |
| Fog on Ink | 7.16 : 1 | AA |
| Indigo on Ink | 2.60 : 1 | **fail**. Do not use; switch to Iris |
| Lavender on white | 1.65 : 1 | decorative only |

**How it maps to themes (THM-001…005)**
- The **default accent is Indigo** for the light theme and **Iris** for the dark theme. They are the same hue family, and Iris is what THM-003 should land on for the dark-mode accent.
- **THM-003 (palette from one accent):** feed `#4B3FD1` into the OKLCH generator: keep the hue (≈278–287°), step lightness, and taper chroma at the extremes. `preview.html` shows an illustrative ramp produced this way:
  `50 #F5F6FF · 100 #E8ECFF · 200 #D2D8FE · 300 #ABB4FD · 400 #838AFC · 500 #6461F4 · 600 #5046D8 · 700 #402DC0 · 800 #2E2190 · 900 #1F0272 · 950 #11014A`.
  Suggested role mapping: light `accent` = 600 (≈ Indigo), `accent-text` = white, `focus ring` = 500, `tab-active` tint = 50/100. Dark `accent` = 300 (≈ Iris), `accent-text` = Ink, `focus ring` = 400, `tab-active` tint = accent at 12–16 % over the surface.
- **THM-004 / custom themes:** when the user picks another accent, only the UI changes. **The app icon and logo stay Indigo.**
- **THM-005:** the pairs above already pass AA. The generator's auto-adjust should push lightness, not hue, to fix failures.
- **THM-010 (private tint):** use a neutral or Ink-shifted tint rather than Indigo, so private windows look different from normal ones and not merely "more branded".

## 7. Typography

- **UI:** system fonts per UI-003: Segoe UI Variable (Windows), SF Pro (macOS). The brand adds no UI font, which keeps the app lean and native.
- **Logo:** the custom outlined `veyra` wordmark only. Do not try to typeset it.
- **Marketing/About pages:** system UI stack. If a web font is ever wanted, a geometric OFL face such as *Jost* or *Outfit* (both SIL Open Font License 1.1) matches the wordmark's construction. Neither is used in any file here.

## 8. Voice and slogan

**Recommended slogan: _The web, quietly._**

| Slogan | Rationale |
|---|---|
| **The web, quietly.** ★ | Calm interface, no telemetry, idle means idle: three promises the spec already makes. |
| Quiet by default. | The same idea as a principle: nothing phones home and nothing shouts for attention. |
| Yours, end to end. | Self-hosted, end-to-end encrypted sync: the data and the server belong to you. |
| Less chrome. More page. | Content first: a small frame and vertical tabs leave the page the room. |
| Calm, private, keyboard-fast. | The three product values, said plainly. |
| Your browser, on your terms. | Owned infrastructure: sync and updates run where you decide. |
| Nothing phones home. | No telemetry; an idle install talks only to endpoints you configured (SC-4). |
| Browse with a clear head. | Calm UI and blocking reduce noise: a human benefit, not a tech claim. |

Avoided on purpose: "the future of browsing", "fastest", "100 % private", "unhackable" and any other claim Veyra cannot back up or measure.

**About-page descriptor (one sentence):**
> Veyra is a calm, private Chromium-based browser for Windows and macOS, with built-in blocking, end-to-end encrypted sync to your own server, and an AI assistant that works on the pages you choose.

**Voice:** short sentences, plain words, no exclamation marks, no superlatives. State what Veyra does, and let it be quiet about the rest.

---

## 9. Verification log

- Every SVG parses as XML (Python `xml.dom.minidom`), has a `viewBox`, contains no `<image>`, no external references, and is under 1 KB.
- `preview.html` was opened in the built-in browser and inspected section by section, including the concept switcher in the mock windows and the 1024 px toggle. A 33-image PNG set was rendered with headless Chrome (`source/export_png.py`) and inspected, including a contact sheet magnifying the 16 px and 32 px rasters ×6 / ×3 on white and near-black. Findings: Fold `-16` reads as a clear V. Crest is bold, but its plate merges into dark backgrounds. Horizon is the weakest at 16 px.
- Contrast ratios are computed, not estimated (§6).
- **Not verified:** rendering in Windows Explorer or the taskbar, or in the macOS Dock/Finder, after `.ico`/`.icns` conversion. No trademark search was performed. Before any public use, search the name "Veyra" and the mark (USPTO/EUIPO/WIPO). Other products named Veyra may exist.

## 10. File index

| File | What |
|---|---|
| `icon-fold.svg` ★ | Recommended app icon, 1024 macOS grid, plate + shadow |
| `icon-fold-flat.svg` / `-flat-dark.svg` | Glyph only, square crop, for light / dark UI and Windows |
| `icon-fold-16.svg` | Small-size variant (16–32 px), full-bleed plate |
| `icon-fold-mono-black.svg` / `-mono-white.svg` | One-color glyph |
| `icon-crest*.svg`, `icon-horizon*.svg` | Same six files for the two alternative concepts |
| `logo-wordmark-on-light.svg` / `-on-dark.svg` | Lowercase wordmark |
| `logo-horizontal-on-light.svg` / `-on-dark.svg` | Mark + wordmark, horizontal |
| `logo-stacked-on-light.svg` / `-on-dark.svg` | Mark above wordmark |
| `preview.html` | Self-contained comparison page (no network requests) |
| `png/` | Headless-Chrome renders: icons at 16/32/64/256/1024, small variant at 16/32, flat at 32/256, lockups |
| `source/build_brand.py` | Generates every SVG and `preview.html` from shared geometry and palette (`py build_brand.py`, standard library only) |
| `source/export_png.py` | Re-renders `png/` using an installed Chrome or Edge |

If you hand-edit an SVG, either port the change into `build_brand.py` or stop regenerating, because the script overwrites its outputs.

## 11. License and attribution

- All artwork (icons, wordmark letterforms, lockups) is original, drawn for Veyra from basic geometry. No third-party fonts, icons or images are embedded or traced.
- No font license applies: the wordmark is outlined custom geometry. Jost and Outfit are mentioned only as optional future web fonts (SIL OFL 1.1) and are not included.
- The palette's hex values are not proprietary. The design is owned by the Veyra project owner.
- Third-party names (Chrome, Firefox, Edge, Safari, Brave, Opera, Vivaldi, Arc, Zen, DuckDuckGo, Tor, Vue, Linear) are cited only for differentiation and are trademarks of their owners. `preview.html` uses neutral placeholder icons, not their logos.
