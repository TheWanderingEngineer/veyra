# Veyra sidebar UI (`ui/`)

The browser-chrome sidebar for Phase 1: navigation buttons, address field, vertical tab list and footer.
CEF renders it from `veyra://ui/index.html` in a CEF Views browser view (about 260 px wide, full window height).
Web pages render in separate native views to its right. The sidebar never shows web content (ARC-003).

Stack: TypeScript, Svelte 5 (runes), Vite 6. There are no runtime dependencies beyond the compiled Svelte runtime,
no web fonts, no network requests.

## Commands

Requires Node.js 20 or newer (tested with 20.18). Run from `ui/`:

| Command | What it does |
|---|---|
| `npm ci` | Install the exact versions from `package-lock.json`. |
| `npm run dev` | Dev server at http://localhost:5173 with the **mock bridge** (no CEF needed). No CSP in dev. |
| `npm run build` | Production build to `ui/dist/` (gitignored). Prints sizes and **fails** if the JS/CSS budget is exceeded, the CSP meta is missing, or the HTML contains inline script/style. |
| `npm run preview` | Serves `ui/dist` at http://localhost:4173 under the real CSP, with the mock bridge. |
| `npm run check` | `svelte-check` (TypeScript + Svelte diagnostics). Warnings count as failures. |
| `npm run report` | Production build plus a per-module size report of the sidebar's eager bundle (`-- <page>` for another page). |
| `npm test` | Unit tests for plain TypeScript modules (`tests/*.test.mjs`, Node's built-in runner; e.g. the command palette's fuzzy ranking in `src/lib/fuzzy.ts`). |

Pinned versions (exact, no ranges; `.npmrc` sets `save-exact`): svelte 5.57.3, vite 6.4.5,
@sveltejs/vite-plugin-svelte 5.1.1, svelte-check 4.7.8, typescript 5.9.3. The lockfile was resolved with
`npm install --before=2026-11-07`, so every package in the tree was at least two weeks old at the time.
Vite is kept on 6.x because Vite 7+ needs Node 20.19+.

## How the native side loads it

1. Run `npm ci && npm run build`. The output is `ui/dist/index.html` plus `ui/dist/assets/*` (hashed names).
2. Bundle `ui/dist/` into the app resources. Serve it through a `veyra` scheme handler at `veyra://ui/`
   (standard + secure + CORS-enabled scheme, correct MIME types; see `BRIDGE.md` section 6). All asset URLs are
   relative (`base: './'`), so the directory can be mounted anywhere.
3. Install the CEF message router for the sidebar frame only and implement the commands and events in
   [`BRIDGE.md`](BRIDGE.md).

`assets/mock-*.js` is in `dist/` but is only fetched when `window.cefQuery` is missing (plain browser).
It is never loaded inside CEF. The packager may leave it out.

## Content Security Policy

The build injects this as a `<meta>` tag at the top of `<head>` (Vite plugin `veyra-csp` in `vite.config.ts`):

```
default-src 'self'; script-src 'self'; style-src 'self'; img-src 'self' data:; connect-src 'none'; object-src 'none'; base-uri 'none'; frame-ancestors 'none'
```

How the build stays within it:
- one external stylesheet (`cssCodeSplit: false`) and one module script; no inline `<script>`/`<style>`/`style=` (checked at build time);
- no `style=` attributes or `style:` directives in components (Svelte would write them through the HTML parser);
- Svelte transitions run through the Web Animations API, and the FLIP helper uses `element.animate()`: no injected `<style>`;
- no preload polyfill, no assets inlined as data URIs.

Browsers ignore `frame-ancestors` in a `<meta>` CSP and log a console error about it. The native scheme handler
should send the same policy as a response header (see `BRIDGE.md`).

## Budgets (PERF-013)

Minified, uncompressed, enforced by `npm run build` (`vite.config.ts`, plugin `veyra-guard`) for what one page
loads: its entry chunk, the chunks it imports statically and their CSS. Lazy chunks (popovers, menus, editors, the
dev mock) do not count.

| Page | JS | CSS |
|---|---|---|
| Sidebar (`index`, always loaded) | **96 KB** (94 until design v2, 2026-12-01) | **22 KB** (18 until design v2) |
| Each internal page | 70 KB (settings 80 KB) | 25 KB (20 until design v2: shared tokens and `styles/kit.css`) |

`npm run build` is two builds: the internal pages, then the sidebar alone (`vite build --mode sidebar`, adding to
`dist/`). Built together, Rollup put one Svelte runtime chunk under every page holding the union of what all pages
use, plus page-only helpers (`page-bridge.ts`, `initPageTheme`), and the sidebar loaded all of it. Built alone it is
tree-shaken to what the sidebar uses. `npm run report` (`scripts/bundle-report.mjs`) lists the eager JS and CSS of
a page per source module (`npm run report -- newtab` for another page).

### Sidebar, 2026-11-22: 95.48 → 86.37 KB JS, 19.45 → 17.63 KB CSS

Sizes per module are each module minified on its own (they add up to a bit more than the chunk sizes).

| Module | Before | After | What changed |
|---|---|---|---|
| Svelte runtime (+ Vite's preload helper) | 52.2 KB, in 7 chunks shared with the pages | 49.9 KB, in the entry chunk | separate sidebar build; no `{#await}` blocks left (await block runtime gone) |
| Cross-chunk imports/exports | about 2 KB | 0 | one entry chunk instead of eight shared chunks |
| `lib/page-bridge.ts`, `initPageTheme` (`lib/theme.ts`) | 1.5 KB | 0 | pages only; tree-shaken |
| `bookmarks/BookmarkStar.svelte` | 3.5 KB JS, 1.2 KB CSS | 2.4 KB JS, 0.15 KB CSS | editor (name/folder) moved to the lazy `BookmarkEditor.svelte`; star path inlined; reply parsing in `bookmarks/lookup.ts` |
| `bookmarks/model.ts`, `bookmarks/BmIcon.svelte` | 2.6 KB JS, 0.2 KB CSS | 0 (lazy) | only the editor and the manager page need them |
| `menu/UpdatePrompt.svelte` | 0.6 KB JS, 0.56 KB CSS | 0.6 KB JS, 0 CSS | the security-update button is the lazy `CriticalUpdate.svelte` |
| `OfflineBadge.svelte` | 0.8 KB JS, 0.55 KB CSS | 0.7 KB JS, 0.07 KB CSS | the badge is the lazy `OfflineIndicator.svelte` |
| `downloads/DownloadsButton.svelte`, `shields/ShieldsButton.svelte` | 5.7 KB | 5.8 KB | popover loaded into state instead of `{#await}` |
| `styles/tokens.css` | — | +0.3 KB CSS | type scale tokens, forced-colors focus rule (A11Y-002), `--shadow-popover` |
| `ExtensionBar.svelte` | 1.1 KB | 1.2 KB | labelled "Extensions" button when no extension is installed (UI-009) |

Not moved (checked): the tab list, address bar, store and protocol validation are needed for the first paint; the
tab motion helpers (`lib/motion.ts` and Svelte's transition/flip runtime, about 4.5 KB) run on every tab change; the
main menu and profile buttons already load their menus lazily; `ui.mock` code paths only `import()` the dev mock.

## Layout

```
ui/
  index.html              Vite entry; the CSP meta is added at build time
  vite.config.ts          base './', CSP injection, size/CSP guard, separate sidebar build (--mode sidebar)
  scripts/bundle-report.mjs  eager JS/CSS of a page per source module (npm run report)
  svelte.config.js        runes mode, TS preprocess
  BRIDGE.md               page <-> browser process contract (protocol v1)
  src/
    main.ts               mounts App
    app.css               design tokens (color roles, 4 px spacing, radii, motion) + base styles, light/dark
    App.svelte            sidebar layout, context-menu suppression
    components/
      NavBar.svelte       back / forward / reload-stop
      AddressBar.svelte   address field: formatted URL, security icon, Enter/Esc, Ctrl/Cmd+L
      TabList.svelte      vertical tab list: pinned icon grid, groups (colored chip headers), ARIA tablist, roving
                          tabindex, keyboard, New tab row
      TabMenu.svelte      tab context menu and group menu/editor (lazy, via lib/tabExtras.ts)
      Favicon.svelte      data: favicon, letter placeholder, loading spinner
      ExtensionBar.svelte extension action buttons under the address field + "Extensions" (manage) button (EXT-003)
      Footer.svelte       Fold lockup, ambient sounds + settings placeholders (disabled)
      Icon.svelte         renders icons from lib/icons.ts
      PanelChrome.svelte  window chrome (lazy, mounted after connecting): tab panel resize handle, the icon rail's
                          buttons, hover peek, title strip colors (WIN-002, VT-002, OSW-001)
      feedback/           shared by the sidebar and the internal pages:
        Toaster.svelte    toast region, bottom right (UI-031); lazy chunk, mounted by the first toast (mountToaster.ts)
        StatePanel.svelte empty / loading (shown after 150 ms) / error state with one action (UI-009); glyphs.ts
    lib/
      toast.ts            toast queue (auto-dismiss, pause on hover/focus/hidden, max 3, one action); toast() shows one
      types.ts            protocol types, window.cefQuery typing
      protocol.ts         strict event validation
      bridge.ts           cefQuery transport; lazy-loads the mock when cefQuery is absent
      mock.ts             development mock implementing cefQuery (separate chunk)
      store.svelte.ts     reactive state from snapshots, send(), focusAddress listeners
      motion.ts           motion tokens and tab transitions (reduced-motion aware)
      tabDrag.ts          tab list drag and drop (lazy, via lib/tabExtras.ts)
      groupColor.ts       group color tokens on [data-gc] elements
      panel.ts            resize/peek/color-report logic of PanelChrome (same lazy chunk)
      url.ts              display helpers (host/path split, monogram); no URL-vs-search logic
      icons.ts            minimal original stroke icons (placeholder until the icon-set ADR, UI-004)
```

## Design notes

- Tokens follow `branding/BRAND.md`: Indigo `#4B3FD1` accent on Paper `#F7F7FA` (light), Iris `#A49BFF` on Ink `#13121A`
  (dark), Slate/Fog secondary text, the accent ramp for the active-tab tint (100) and focus ring (500 light / 400 dark).
  Theme follows `prefers-color-scheme` (THM-001 "System").
- Finish (THM-013): six finishes (Matte, Glossy, Frosted, Satin, Paper, Aurora), each with adjustable parameters, all in
  `public/finish.css` (copied as is, outside the page bundles and their budgets; about 40 KB), active under
  `<html data-finish="..." data-fx-<param>="0..100">`. A finish is a token set: `[data-finish='<name>']` blocks read the
  parameters with `attr()` and define `--fx-*` tokens, one set of rules applies them to today's components by class
  name, and the settings page's previews (`.fx-pv`) are drawn by the same tokens. It also defines the public finish
  tokens `--sheen`, `--edge-highlight`, `--glass`, `--glass-blur`, `--shadow-raised`, redefines `--shadow-popover`
  and scales `--radius-*`. New components should use the public tokens with a plain fallback, e.g. a popover:
  `background-color: var(--glass, var(--surface)); backdrop-filter: var(--glass-blur, none); box-shadow:
  var(--edge-highlight, 0 0 #0000), var(--shadow-popover)`, so every finish needs no extra rules.
- Compact density (UI-008): 32 px rows and fields, 28 px icon buttons, 24 px close buttons. Every target is at least 24Ã—24 (A11Y-005).
- System font stack (Segoe UI Variable, SF Pro through `system-ui`/`-apple-system`).
- Notices (UI-031): transient results and failures ("Link copied", "Deleted 3 items" + Undo, "Could not save the
  setting") are toasts from `toast()` in `lib/toast.ts`, never ad hoc banners or timers. Errors that belong to a form
  field or an open dialog stay inline. Lists and panels show `StatePanel` while loading, when empty and when a load
  failed (with Try again), never a blank area (UI-009).
- Motion: 100/180/250 ms tokens. Tab add fades in and moves up slightly, tab remove fades out and slides left, the rows below
  slide up (FLIP, transform/opacity only). With `prefers-reduced-motion` these become short fades. The first
  snapshot does not animate.
- Accessibility: tab list is a vertical `tablist` with roving tabindex (Up/Down/Home/End move focus, Enter/Space
  activate, Delete closes, plus Backspace on macOS); the active row has an accent marker as well as a tint; visible
  `:focus-visible` rings; labelled buttons; `forced-colors` fallbacks. The tab close buttons are mouse-only
  (`tabindex=-1`); the keyboard uses Delete.
