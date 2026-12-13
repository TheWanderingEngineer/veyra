import { readdirSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { build, defineConfig, type Plugin } from 'vite';
import { svelte } from '@sveltejs/vite-plugin-svelte';

/** Strict CSP for the sidebar page (requirements ARC-004/ARC-005). Injected into the built index.html only. */
export const CSP = [
  "default-src 'self'",
  "script-src 'self'",
  "style-src 'self'",
  "img-src 'self' data:",
  "connect-src 'none'",
  "object-src 'none'",
  "base-uri 'none'",
  // frame-ancestors is ignored in <meta> (and logs an error); the native
  // veyra:// scheme handler sends the full policy, including
  // "frame-ancestors 'none'", as an HTTP response header (app/core/ui_scheme.cc).
].join('; ');

/**
 * The CSP of one page (VAULT_SPEC §11.9; must match the per-host header of app/core/ui_scheme.cc): the strict one,
 * plus veyra://vault-file (thumbnails, viewers; built by the browser, served without a bridge) as an image and media
 * source for veyra://vault/, and as an image source for the sidebar (Stash thumbnails). Every other page: CSP.
 */
export function cspFor(page: string): string {
  if (page === 'vault') return CSP.replace("img-src 'self' data:", "img-src 'self' data: veyra://vault-file; media-src veyra://vault-file");
  if (page === 'index') return CSP.replace("img-src 'self' data:", "img-src 'self' data: veyra://vault-file");
  // The new tab page's live backgrounds: the video and its poster from the local cache (veyra://livebg, NTP-003).
  if (page === 'newtab') return CSP.replace("img-src 'self' data:", "img-src 'self' data: veyra://livebg; media-src veyra://livebg");
  // The reader view (PG-006): the article's images from the web, https only.
  if (page === 'reader') return CSP.replace("img-src 'self' data:", "img-src 'self' data: https:");
  return CSP;
}

/** Size budgets per page (uncompressed, minified): what one page loads, shared chunks included. */
const BUDGET = { js: 70 * 1024, css: 25 * 1024 };
// The sidebar is always loaded and grows with Phase 2 (suggestions, bookmarks, downloads, theme, main menu): its
// own, larger JS budget, and a tighter CSS one. Heavy, rarely used parts (popovers, menus, editors) stay lazily
// loaded chunks outside it. `node scripts/bundle-report.mjs` lists what the eager bundle is made of. 88 -> 90 KB
// JS on 2026-11-24, when the ambient sounds footer control (AMB-002) and the Matte/Glossy finish (THM-013) landed. 90 -> 94 KB on 2026-11-25 with menu dismissal, the history menu, shared controls,
// six finishes and grouped-tab tree semantics (round 10).
// Settings (veyra://settings/, opened on demand, never on the startup path) 70 -> 80 KB JS on 2026-11-26 with the
// Sync and Passwords sections (round 11/12); new sections should still lazy-load their dialogs.
// Design v2 (2026-12-01, docs/design/REDESIGN.md): CSS 20 -> 25 KB for every page and 18 -> 22 KB for the sidebar,
// sidebar JS 94 -> 96 KB. The shared tokens grew by about 1.8 KB per page (the bundled typeface's two @font-face
// rules, the spring easings, layered elevation and new color roles), pages with forms and lists share one kit of
// buttons, cards, fields and dialogs (styles/kit.css, about 4 KB, replacing their own copies over time), and the
// sidebar gained its motion (hover, press, sheets, entry animations, drop settle). Measured startup impact:
// REDESIGN.md section 12.
// New tab 70 -> 72 KB JS on 2026-12-05 with live (video) backgrounds and background sync: the page was at 69.85 KB;
// the player, catalog and download states are a lazy chunk (live/), the eager part is the hook that loads it, the
// live: value check, the progress event relay and the clip's tone for the text color (about 0.7 KB).
// New tab 72 -> 75 KB JS on 2026-12-14 with six more layouts (NTP-008), eleven clock faces (NTP-009) and favorite
// live backgrounds (NTP-010): the page was at 70.80 KB and is at about 73.7 KB. What grew on the first frame: the
// configuration of the new layouts and faces (defaults and validation, which every page load parses), the page's pieces
// handed to a layout as snippets, and the hooks that load the rest (about 2.9 KB). The layouts (layouts/, about 12.7 KB),
// the clock faces (clock/, about 11.4 KB), Customize and the library stay lazy chunks; the default clock loads nothing.
// Kanban 70 -> 77 KB JS on 2026-12-10 with the board redesign the owner asked for (WRK-002: "much more professional,
// premium"): the page was at 69.63 KB. What must be on the first frame grew: the header with the board's counts, the
// filter and shortcut buttons, labeled priority chips, the checklist progress and its expand toggle on every card,
// empty-column states, the scroll fade edges and the card menu / checklist triggers (about 6.5 KB). Everything else
// is lazy: the checklist, the card menu, the filter, the shortcuts, the card sheet, the archive and the column menu
// (one overlays chunk), the interactions; and styles/kit.css left the eager CSS (it comes with the overlays).
const budgetFor = (page: string) =>
  page === 'index'
    ? { js: 96 * 1024, css: 22 * 1024 }
    : page === 'settings'
      ? { js: 80 * 1024, css: BUDGET.css }
      : page === 'newtab'
        ? { js: 75 * 1024, css: BUDGET.css }
        : page === 'kanban'
          ? { js: 77 * 1024, css: BUDGET.css }
          : BUDGET;

/**
 * Every top-level *.html is one page: index.html is the sidebar (veyra://ui/), <host>.html an internal tab page
 * served at veyra://<host>/ (app/core/internal_pages.h lists the hosts). New pages need no config change.
 *
 * The sidebar is built on its own (`vite build --mode sidebar`, the second half of `npm run build`): in a shared
 * build Rollup puts the Svelte runtime into one chunk for every page, so the sidebar would load runtime code
 * (and page helpers such as page-bridge.ts) that only the internal pages use. Built alone, it is tree-shaken to
 * what it needs (about 5 KB less JS). The pages are never loaded together, so they lose no shared caching.
 *
 * veyra://vault/ (VAULT_SPEC §12.7) is built on its own too, for the same reason in the other direction: its grid,
 * menus and dialogs use Svelte runtime parts no other page needs, which in the shared build would grow every
 * page's runtime chunk (about 1 KB each). The pages build starts it when it is done (plugin veyra-vault-build), so
 * `npm run build` stays two commands; `vite build --mode vault` builds it alone.
 */
const ROOT = fileURLToPath(new URL('.', import.meta.url));
const ALL_PAGES = Object.fromEntries(
  readdirSync(ROOT)
    .filter((f) => f.endsWith('.html'))
    .map((f) => [f.slice(0, -5), `${ROOT}${f}`]),
);
const OWN_BUILD: Record<string, string> = { sidebar: 'index', vault: 'vault', canvas: 'canvas' };
const pagesFor = (mode: string) =>
  mode === 'sidebar'
    ? { index: ALL_PAGES.index! }
    : OWN_BUILD[mode]
      ? { [OWN_BUILD[mode]]: ALL_PAGES[OWN_BUILD[mode]]! }
      : Object.fromEntries(Object.entries(ALL_PAGES).filter(([name]) => !Object.values(OWN_BUILD).includes(name)));

/** After the shared pages build: the vault and canvas pages' own builds, adding to dist/. */
function vaultBuild(mode: string): Plugin {
  return {
    name: 'veyra-vault-build',
    apply: 'build',
    async closeBundle() {
      if (OWN_BUILD[mode]) return;
      for (const own of ['vault', 'canvas']) await build({ configFile: fileURLToPath(import.meta.url), mode: own, logLevel: 'warn' });
    },
  };
}

function cspMeta(): Plugin {
  return {
    name: 'veyra-csp',
    apply: 'build',
    transformIndexHtml: {
      order: 'post',
      handler: (html, ctx) => ({
        html,
        tags: [
          {
            tag: 'meta',
            attrs: { 'http-equiv': 'Content-Security-Policy', content: cspFor(ctx.path.replace(/^.*\//, '').replace(/\.html$/, '')) },
            injectTo: 'head-prepend',
          },
        ],
      }),
    },
  };
}

/** Fails the build if the output breaks the size budget or contains anything the CSP would block. */
function guard(): Plugin {
  const bytes = (s: string | Uint8Array) => (typeof s === 'string' ? new TextEncoder().encode(s).length : s.byteLength);
  return {
    name: 'veyra-guard',
    apply: 'build',
    enforce: 'post',
    generateBundle(_options, bundle) {
      const sizes = new Map<string, number>();
      const rows: string[] = [];
      for (const file of Object.values(bundle)) {
        const size = file.type === 'chunk' ? bytes(file.code) : bytes(file.source);
        sizes.set(file.fileName, size);
        const lazy = file.type === 'chunk' && file.isDynamicEntry && !file.isEntry;
        rows.push(`  ${file.fileName.padEnd(40)} ${(size / 1024).toFixed(2).padStart(7)} KB${lazy ? '  (lazy)' : ''}`);
        if (file.fileName.endsWith('.html') && file.type === 'asset') {
          const html = String(file.source);
          if (/<script(?![^>]*\bsrc=)[^>]*>/i.test(html)) this.error(`${file.fileName}: inline <script> would violate the CSP`);
          if (/<style[\s>]/i.test(html) || /\sstyle=/i.test(html)) this.error(`${file.fileName}: inline style would violate the CSP`);
          if (!html.includes('Content-Security-Policy')) this.error(`${file.fileName}: CSP meta tag missing`);
        }
      }
      console.log(`\n[veyra] output sizes (uncompressed):\n${rows.join('\n')}`);
      // Per page: the entry chunk plus everything it imports statically, and the CSS those chunks pull in.
      for (const entry of Object.values(bundle)) {
        if (entry.type !== 'chunk' || !entry.isEntry) continue;
        const seen = new Set<string>();
        const css = new Set<string>();
        const walk = (name: string) => {
          if (seen.has(name)) return;
          seen.add(name);
          const chunk = bundle[name];
          if (chunk?.type !== 'chunk') return;
          chunk.viteMetadata?.importedCss.forEach((c) => css.add(c));
          chunk.imports.forEach(walk);
        };
        walk(entry.fileName);
        const budget = budgetFor(entry.name);
        const js = [...seen].reduce((n, f) => n + (sizes.get(f) ?? 0), 0);
        const cssBytes = [...css].reduce((n, f) => n + (sizes.get(f) ?? 0), 0);
        console.log(
          `[veyra] page ${entry.name.padEnd(10)} JS ${(js / 1024).toFixed(2)} KB / ${budget.js / 1024} KB, ` +
            `CSS ${(cssBytes / 1024).toFixed(2)} KB / ${budget.css / 1024} KB`,
        );
        if (js > budget.js) this.error(`${entry.name}: JS budget exceeded: ${js} > ${budget.js} bytes`);
        if (cssBytes > budget.css) this.error(`${entry.name}: CSS budget exceeded: ${cssBytes} > ${budget.css} bytes`);
      }
      console.log('');
    },
  };
}

export default defineConfig(({ mode }) => ({
  // Relative asset URLs so the bundle can be served from veyra://ui/ (or any directory).
  base: './',
  plugins: [svelte(), cspMeta(), guard(), vaultBuild(mode)],
  build: {
    outDir: 'dist',
    // The sidebar and vault builds run after the pages build and add to dist/.
    emptyOutDir: !OWN_BUILD[mode],
    target: 'chrome120',
    // One stylesheet per page, linked from its HTML; nothing is injected at runtime.
    cssCodeSplit: true,
    rollupOptions: { input: pagesFor(mode) },
    // No preload helper/polyfill: the page is local and the only lazy chunk is the dev mock.
    modulePreload: false,
    // Never turn assets into data: URIs or inline them.
    assetsInlineLimit: 0,
    sourcemap: false,
    reportCompressedSize: false,
  },
  server: { port: 5173 },
  preview: { port: 4173 },
}));
