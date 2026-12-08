// Bundle composition report (PERF-013): what one page's eager JS and CSS are made of, per source module.
//
//   npm run report [-- page]      (default page: index = the sidebar)
//
// Runs the normal production build (vite.config.ts) with one extra reporting plugin. JS sizes are each module's
// rendered code minified on its own with esbuild, so they add up to roughly (not exactly) the chunk size the
// budget guard prints; CSS sizes are each stylesheet module minified on its own. Lazy chunks are listed by name
// only. Nothing is written besides the usual dist/ output.
import { build } from 'vite';
import { transform } from 'esbuild';
import { fileURLToPath } from 'node:url';

const page = process.argv[2] ?? 'index';
const root = fileURLToPath(new URL('..', import.meta.url));
const css = new Map();
const short = (id) =>
  id
    .replace(/\\/g, '/')
    .replace(/^.*\/node_modules\//, '~')
    .replace(root.replace(/\\/g, '/'), '')
    .replace(/\?.*$/, '');

const report = {
  name: 'veyra-bundle-report',
  // A normal-order plugin runs after vite:css (which compiles the stylesheet) and before vite:css-post (which
  // turns it into a JS stub), so `code` is the final CSS of that module here.
  transform(code, id) {
    if (/\.css($|\?)/.test(id) || /[?&]type=style/.test(id)) css.set(id, code);
  },
  async generateBundle(_options, bundle) {
    const entry = Object.values(bundle).find((c) => c.type === 'chunk' && c.isEntry && c.name === page);
    if (!entry) throw new Error(`no entry named ${page}`);
    const seen = new Set();
    const lazy = new Set();
    const walk = (name) => {
      if (seen.has(name)) return;
      seen.add(name);
      const c = bundle[name];
      if (c?.type !== 'chunk') return;
      c.imports.forEach(walk);
      c.dynamicImports.forEach((d) => lazy.add(d));
    };
    walk(entry.fileName);
    const rows = [];
    for (const name of seen) {
      const chunk = bundle[name];
      for (const [id, mod] of Object.entries(chunk.modules)) {
        if (!mod.code) continue;
        const min = await transform(mod.code, { minify: true, loader: 'js', format: 'esm' }).catch(() => ({ code: mod.code }));
        rows.push({ id: short(id), chunk: name, bytes: min.code.length });
      }
    }
    rows.sort((a, b) => b.bytes - a.bytes);
    const total = rows.reduce((n, r) => n + r.bytes, 0);
    console.log(`\n[report] page ${page}: eager JS by module (minified individually; sum ${(total / 1024).toFixed(2)} KB)`);
    for (const r of rows) console.log(`  ${(r.bytes / 1024).toFixed(2).padStart(6)} KB  ${r.id}  [${r.chunk}]`);

    const cssRows = [];
    const ids = new Set();
    for (const name of seen) for (const id of Object.keys(bundle[name].modules)) ids.add(id);
    for (const [id, code] of css) {
      if (!ids.has(id)) continue;
      const min = await transform(code, { minify: true, loader: 'css' }).catch(() => ({ code }));
      cssRows.push({ id: short(id), bytes: min.code.length });
    }
    cssRows.sort((a, b) => b.bytes - a.bytes);
    const cssTotal = cssRows.reduce((n, r) => n + r.bytes, 0);
    console.log(`\n[report] page ${page}: eager CSS by module (sum ${(cssTotal / 1024).toFixed(2)} KB)`);
    for (const r of cssRows) console.log(`  ${(r.bytes / 1024).toFixed(2).padStart(6)} KB  ${r.id}`);
    console.log(`\n[report] lazy chunks reachable from ${page}: ${[...lazy].filter((l) => !seen.has(l)).join(', ')}\n`);
  },
};

// The sidebar, vault and canvas pages have their own builds (vite.config.ts, OWN_BUILD); they add to dist/.
await build({ root, configFile: `${root}vite.config.ts`, mode: page === 'index' ? 'sidebar' : page === 'vault' || page === 'canvas' ? page : 'production', logLevel: 'warn', plugins: [report] });
