import { readdirSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { defineConfig, type Plugin } from 'vite';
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

/** Size budgets per page (uncompressed, minified): what one page loads, shared chunks included. */
const BUDGET = { js: 70 * 1024, css: 20 * 1024 };
// The sidebar is always loaded and grows with Phase 2 (suggestions, bookmarks, downloads, theme, main menu): its
// own, larger JS budget, and a tighter CSS one. Heavy, rarely used parts (popovers, menus, editors) stay lazily
// loaded chunks outside it. `node scripts/bundle-report.mjs` lists what the eager bundle is made of. 88 -> 90 KB
// JS on 2026-11-24, when the ambient sounds footer control (AMB-002) and the Matte/Glossy finish (THM-013) landed. 90 -> 94 KB on 2026-11-25 with menu dismissal, the history menu, shared controls,
// six finishes and grouped-tab tree semantics (round 10).
// Settings (veyra://settings/, opened on demand, never on the startup path) 70 -> 80 KB JS on 2026-11-26 with the
// Sync and Passwords sections (round 11/12); new sections should still lazy-load their dialogs.
const budgetFor = (page: string) =>
  page === 'index'
    ? { js: 94 * 1024, css: 18 * 1024 }
    : page === 'settings'
      ? { js: 80 * 1024, css: BUDGET.css }
      : BUDGET;

/**
 * Every top-level *.html is one page: index.html is the sidebar (veyra://ui/), <host>.html an internal tab page
 * served at veyra://<host>/ (app/core/internal_pages.h lists the hosts). New pages need no config change.
 *
 * The sidebar is built on its own (`vite build --mode sidebar`, the second half of `npm run build`): in a shared
 * build Rollup puts the Svelte runtime into one chunk for every page, so the sidebar would load runtime code
 * (and page helpers such as page-bridge.ts) that only the internal pages use. Built alone, it is tree-shaken to
 * what it needs (about 5 KB less JS). The pages are never loaded together, so they lose no shared caching.
 */
const ROOT = fileURLToPath(new URL('.', import.meta.url));
const ALL_PAGES = Object.fromEntries(
  readdirSync(ROOT)
    .filter((f) => f.endsWith('.html'))
    .map((f) => [f.slice(0, -5), `${ROOT}${f}`]),
);
const pagesFor = (mode: string) =>
  mode === 'sidebar'
    ? { index: ALL_PAGES.index! }
    : Object.fromEntries(Object.entries(ALL_PAGES).filter(([name]) => name !== 'index'));

function cspMeta(): Plugin {
  return {
    name: 'veyra-csp',
    apply: 'build',
    transformIndexHtml: {
      order: 'post',
      handler: (html) => ({
        html,
        tags: [
          {
            tag: 'meta',
            attrs: { 'http-equiv': 'Content-Security-Policy', content: CSP },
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
  plugins: [svelte(), cspMeta(), guard()],
  build: {
    outDir: 'dist',
    // The sidebar build runs second and adds to dist/.
    emptyOutDir: mode !== 'sidebar',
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
