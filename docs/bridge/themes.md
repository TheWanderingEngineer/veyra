# themes (THM-007, THM-003, THM-004, THM-005, UI-008)

Themes add no bridge command. A theme is part of the one synced string pref `appearance.palette`
(`docs/bridge/settings.md`), so it syncs, is checked by the browser (`app/features/settings/core/palette_spec.h`) and
paints from the first frame like the palettes of THM-014 did.

## The data: `ui/src/lib/themes.ts`

Pure data, no imports. For a welcome screen, a picker or a test:

| Export | What |
|---|---|
| `THEMES: readonly Theme[]` | the built-in themes in display order: `veyra` (default), `porcelain`, `fjord`, `sandstone`, `sage`, `nightfall`, `onyx`, `contrast` |
| `Theme` | `{id, name, blurb, light: ThemeFace, dark: ThemeFace, borders}` (`borders`: hairline strength, 50 = Veyra's, up to 300) |
| `ThemeFace` | `{bg, surface, raised, tab, text, text2, text3, accent, on}`, all `#rrggbb`: the window, sheets, menus, the active tab's sheet, three text strengths, the theme's accent and the text on it |
| `DEFAULT_THEME` | `'veyra'` |
| `themeById(id)` | the theme or `undefined` |

A preview card draws the face of the scheme the page is in (`matchMedia('(prefers-color-scheme: dark)')`): `bg` for
the window, `tab` + `accent` for the active tab's sheet and marker, `surface` for a page, `text`/`text2` for lines and
`accent` for a button (see `ui/src/pages/settings/PaletteControls.svelte`, `.tp`).

## Choosing one: `ui/src/lib/palette.ts`

| Function | What |
|---|---|
| `themePref(id)` | the `appearance.palette` value for theme `id` with its own accent (`''` for `veyra`) |
| `withTheme(source, id)` | the user's current palette (`decodePalette(value)`) with theme `id`: a Veyra Indigo or "theme" accent becomes the new theme's own, any other accent (preset, custom, system) is kept |
| `decodePalette(value)` / `encodePalette(source)` | the pref string and back; `source.theme` is the theme id (absent = `veyra`) |

The pref is written with `settings.set {key: 'appearance.palette', value}`, which the browser accepts from
`veyra://settings` only (`SettingsFeature::AllowCommandFromPage`). A welcome screen on another host needs its host
added there for that one key (the owner of that screen decides), or opens `veyra://settings/#color-theme`.

## What the browser serves

`th=<id>` and the derived attributes ride in the pref; the browser serves its `p*` keys as `data-fx-p*` attributes on
`<html>` of every veyra:// page, the sidebar and the Quick Wheel. New keys (on top of THM-014's): `pxl pxd` (ink),
`pyl pyd` (secondary text), `pzl pzd` (tertiary text), `pel ped` / `pul pud` / `pvl pvd` (danger / success / warning,
fitted to the theme), `pbw` (hairline strength), `pdn` (`1` = Comfortable density, from `appearance.density`).
`public/palette.css` maps them onto the tokens (`--text-*`, `--surface-hover/-pressed`, `--border*`, status colors).
The pref may be up to 1536 bytes.

## System accent (THM-004)

`id=system` in the pref: the browser reads the OS accent (Windows `HKCU\Software\Microsoft\Windows\DWM\AccentColor`,
macOS `NSColor.controlAccentColor`), derives the accent attributes with the same OKLCH math as `palette.ts`
(`core/accent_derive.cc`, unit-tested against vectors from the TS) and watches for changes (re-serves the attributes
and broadcasts `settings.changed` for `appearance.palette`). `settings.getTheme` adds `systemAccent: "#rrggbb"` when
the OS has one.

## Density (UI-008)

`appearance.density`: `"compact"` (default) or `"comfortable"` (rows and controls 36 px, menu rows 34 px, nav row
40 px). Syncs with the other appearance settings.
