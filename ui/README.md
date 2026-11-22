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

Production JS â‰¤ 60 KB and CSS â‰¤ 20 KB, minified and uncompressed, enforced by `npm run build`. Build at the time of
writing: JS **57.8 KB** (entry chunk, mostly the Svelte 5 runtime), CSS **10.3 KB**,
HTML 1 KB, plus the 4.8 KB mock chunk that CEF never loads.

## Layout

```
ui/
  index.html              Vite entry; the CSP meta is added at build time
  vite.config.ts          base './', CSP injection, size/CSP guard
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
    lib/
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
- Compact density (UI-008): 32 px rows and fields, 28 px icon buttons, 24 px close buttons. Every target is at least 24Ã—24 (A11Y-005).
- System font stack (Segoe UI Variable, SF Pro through `system-ui`/`-apple-system`).
- Motion: 100/180/250 ms tokens. Tab add fades in and moves up slightly, tab remove fades out and slides left, the rows below
  slide up (FLIP, transform/opacity only). With `prefers-reduced-motion` these become short fades. The first
  snapshot does not animate.
- Accessibility: tab list is a vertical `tablist` with roving tabindex (Up/Down/Home/End move focus, Enter/Space
  activate, Delete closes, plus Backspace on macOS); the active row has an accent marker as well as a tint; visible
  `:focus-visible` rings; labelled buttons; `forced-colors` fallbacks. The tab close buttons are mouse-only
  (`tabindex=-1`); the keyboard uses Delete.
