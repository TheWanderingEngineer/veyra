// Covers: BMK-001 (the sidebar star's reading of bookmarks.lookup, src/components/bookmarks/lookup.ts),
// PERF-013 (the sidebar's own, tighter budget and its separate build in vite.config.ts)
//
// Run with `npm test` (the TypeScript source is transpiled in memory with the typescript package).
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import ts from 'typescript';

const load = async (path) => {
  const source = readFileSync(new URL(path, import.meta.url), 'utf8');
  const js = ts.transpileModule(source, {
    compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 },
  }).outputText;
  return import(`data:text/javascript;base64,${Buffer.from(js).toString('base64')}`);
};

const { parseLookup } = await load('../src/components/bookmarks/lookup.ts');

test('a bookmarked page: every live bookmark of the URL, first one first', () => {
  const r = parseLookup({
    bookmarked: true,
    bookmarkable: true,
    items: [
      { id: 7, parentId: 1, title: 'On the bar', type: 'url', url: 'https://a.test/' },
      { id: 9, parentId: 2, title: 'Other', type: 'url', url: 'https://a.test/' },
    ],
  });
  assert.equal(r.bookmarkable, true);
  assert.deepEqual(r.items, [
    { id: 7, parentId: 1, title: 'On the bar' },
    { id: 9, parentId: 2, title: 'Other' },
  ]);
});

test('untrusted replies: malformed entries are dropped, anything else is "not bookmarkable"', () => {
  assert.deepEqual(parseLookup(null), { bookmarkable: false, items: [] });
  assert.deepEqual(parseLookup('x'), { bookmarkable: false, items: [] });
  assert.deepEqual(parseLookup([]), { bookmarkable: false, items: [] });
  assert.deepEqual(parseLookup({ bookmarkable: 'yes', items: 'no' }), { bookmarkable: false, items: [] });
  const r = parseLookup({
    bookmarkable: true,
    items: [{ id: 0 }, { id: -3 }, { id: 1.5 }, { id: '4' }, null, [], { id: 5, parentId: 'x', title: 42 }],
  });
  assert.deepEqual(r.items, [{ id: 5, parentId: 0, title: '' }]);
});

test('titles are capped', () => {
  const r = parseLookup({ bookmarkable: true, items: [{ id: 1, parentId: 1, title: 'x'.repeat(10000) }] });
  assert.equal(r.items[0].title.length, 4096);
});

test('the sidebar has its own build and a tighter budget than the pages', () => {
  const config = readFileSync(new URL('../vite.config.ts', import.meta.url), 'utf8');
  assert.match(config, /page === 'index'\s*\?\s*\{ js: 96 \* 1024, css: 22 \* 1024 \}/);
  assert.match(config, /mode === 'sidebar'/);
  const pkg = JSON.parse(readFileSync(new URL('../package.json', import.meta.url), 'utf8'));
  assert.equal(pkg.scripts.build, 'vite build && vite build --mode sidebar');
});
