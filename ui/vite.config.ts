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

/** Size budgets for production output (uncompressed, minified). */
const BUDGET = { js: 60 * 1024, css: 20 * 1024 };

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
      // JS budget counts what CEF actually loads: everything except lazily imported chunks (the dev mock).
      let js = 0;
      let lazyJs = 0;
      let css = 0;
      const rows: string[] = [];
      for (const file of Object.values(bundle)) {
        const size = file.type === 'chunk' ? bytes(file.code) : bytes(file.source);
        const lazy = file.type === 'chunk' && file.isDynamicEntry && !file.isEntry;
        if (file.fileName.endsWith('.js')) {
          if (lazy) lazyJs += size;
          else js += size;
        }
        if (file.fileName.endsWith('.css')) css += size;
        rows.push(`  ${file.fileName.padEnd(36)} ${(size / 1024).toFixed(2).padStart(7)} KB${lazy ? '  (lazy, dev mock only)' : ''}`);
        if (file.fileName.endsWith('.html') && file.type === 'asset') {
          const html = String(file.source);
          if (/<script(?![^>]*\bsrc=)[^>]*>/i.test(html)) this.error(`${file.fileName}: inline <script> would violate the CSP`);
          if (/<style[\s>]/i.test(html) || /\sstyle=/i.test(html)) this.error(`${file.fileName}: inline style would violate the CSP`);
          if (!html.includes('Content-Security-Policy')) this.error(`${file.fileName}: CSP meta tag missing`);
        }
      }
      console.log(`\n[veyra] output sizes (uncompressed):\n${rows.join('\n')}`);
      console.log(
        `[veyra] production JS ${(js / 1024).toFixed(2)} KB / ${BUDGET.js / 1024} KB (+${(lazyJs / 1024).toFixed(2)} KB lazy mock), ` +
          `CSS ${(css / 1024).toFixed(2)} KB / ${BUDGET.css / 1024} KB\n`,
      );
      if (js > BUDGET.js) this.error(`JS budget exceeded: ${js} > ${BUDGET.js} bytes`);
      if (css > BUDGET.css) this.error(`CSS budget exceeded: ${css} > ${BUDGET.css} bytes`);
    },
  };
}

export default defineConfig({
  // Relative asset URLs so the bundle can be served from veyra://ui/ (or any directory).
  base: './',
  plugins: [svelte(), cspMeta(), guard()],
  build: {
    outDir: 'dist',
    emptyOutDir: true,
    target: 'chrome120',
    // One stylesheet, linked from index.html; nothing is injected at runtime.
    cssCodeSplit: false,
    // No preload helper/polyfill: the page is local and the only lazy chunk is the dev mock.
    modulePreload: false,
    // Never turn assets into data: URIs or inline them.
    assetsInlineLimit: 0,
    sourcemap: false,
    reportCompressedSize: false,
  },
  server: { port: 5173 },
  preview: { port: 4173 },
});
