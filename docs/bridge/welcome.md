# Welcome bridge (ONB-001)

A first-run welcome page, `veyra://welcome/`, opened once in the first window of a **brand-new profile** (the
profile's prefs database did not exist when it started: `Prefs::WasNew`). A profile that existed before (an update
from 0.3.x included) never gets it; neither do private windows. Six short steps, each skippable: welcome, import
(the import panel, a lazy chunk), theme (light / dark / system and the color palettes of `lib/palette.ts` as data:
`ui/src/pages/welcome/steps.ts` THEMES), privacy at a glance (Shields level, secure DNS, "nothing about you is
sent"), sync (opens Settings → Sync), tips (text only). Settings → About → Welcome tour, or the command
"Show the welcome tour", opens it again. The page is its own bundle: no cost to any other page.

Code: `app/features/welcome/welcome_feature.cc`, `ui/welcome.html` + `ui/src/pages/welcome/`.

Pref `welcome.state`: `""` (not decided) → `"pending"` (new profile) or `"existing"` → `"shown"` (opened once) →
`"done"` (finished or skipped).

## Commands

| Command | Callers | Args | Reply |
|---|---|---|---|
| `welcome.state` | welcome | `{}` | `{theme, palette, shields, dns: {mode, provider}, mac}` |
| `welcome.set` | welcome | `{key: "theme"\|"palette"\|"shields", value}` | `{ok}`; theme/palette through `settings.set`, shields (`standard`\|`aggressive`) through `shields.setSettings` |
| `welcome.done` | welcome | `{}` | `{ok}`; the tab then shows the new tab page |
| `welcome.openSettings` | welcome | `{section: sync\|shields\|privacy\|appearance\|import\|passwords}` | `{ok}` (new tab) |
| `welcome.open` | settings | `{}` | `{ok}` (new tab) |

The welcome page may also call `import.*` (docs/bridge/import.md) and `settings.getTheme`.

## Test hooks (`VEYRA_TEST_HOOKS`)

Test builds open the page only with `--veyra-welcome-test` (every e2e suite starts fresh profiles);
`--veyra-welcome-test=force` opens it whatever the state. Without the switch a test build decides nothing, so its
profile looks like one from before this version. E2e: `tests/welcome/`.
