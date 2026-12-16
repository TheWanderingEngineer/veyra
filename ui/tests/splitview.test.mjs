// Covers: WS-001 (split view in the sidebar, src/lib/splitModel.ts: the pairs of split.state, the tab menu's
// entries, the tab list's spoken labels, the accent sent to the browser)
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

const { parsePairs, splitCandidates, splitMenu, hexColor, splitLabel } = await load('../src/lib/splitModel.ts');

const tabs = [
  { id: 1, pinned: true },
  { id: 2, pinned: false },
  { id: 3, pinned: false },
  { id: 4, pinned: false },
];

test('parsePairs: both tabs of each pair, malformed pairs left out', () => {
  const pairs = parsePairs({
    pairs: [
      { first: 2, second: 3, vertical: true },
      { first: 5, second: 5 },
      { first: 0, second: 4 },
      { first: 'x', second: 4 },
      null,
    ],
  });
  assert.equal(pairs.size, 2);
  assert.deepEqual(pairs.get(2), { partner: 3, first: true, vertical: true });
  assert.deepEqual(pairs.get(3), { partner: 2, first: false, vertical: true });
  assert.equal(parsePairs(null).size, 0);
  assert.equal(parsePairs({ pairs: 'no' }).size, 0);
});

test('splitMenu: a tab alone offers the split, one of a pair its controls, a pinned tab nothing', () => {
  const none = new Map();
  assert.deepEqual(
    splitMenu(tabs[1], tabs, none).map((e) => e.action),
    ['open', 'with'],
  );
  assert.deepEqual(splitMenu(tabs[0], tabs, none), []);
  // Nothing else to split with: "Open in split view" alone (it opens a new tab page next to it).
  assert.deepEqual(
    splitMenu({ id: 2, pinned: false }, [tabs[0], { id: 2, pinned: false }], none).map((e) => e.action),
    ['open'],
  );
  const pairs = parsePairs({ pairs: [{ first: 2, second: 3 }] });
  const inPair = splitMenu(tabs[2], tabs, pairs);
  assert.deepEqual(
    inPair.map((e) => e.action),
    ['swap', 'orientation', 'separate'],
  );
  assert.equal(inPair[1].label, 'Show top and bottom');
  const vertical = parsePairs({ pairs: [{ first: 2, second: 3, vertical: true }] });
  assert.equal(splitMenu(tabs[1], tabs, vertical)[1].label, 'Show side by side');
});

test('splitCandidates: the other unpinned tabs in list order', () => {
  assert.deepEqual(
    splitCandidates(tabs[2], tabs).map((t) => t.id),
    [2, 4],
  );
});

test('hexColor reads computed colors', () => {
  assert.equal(hexColor('rgb(75, 63, 209)'), '#4b3fd1');
  assert.equal(hexColor('rgba(164, 155, 255, 0.5)'), '#a49bff');
  assert.equal(hexColor('rgb(0 0 0)'), '#000000');
  assert.equal(hexColor('color(srgb 1 0 0)'), null);
  assert.equal(hexColor(''), null);
});

test('splitLabel names the pane', () => {
  assert.equal(splitLabel({ first: true, vertical: false }), 'Split view, left pane');
  assert.equal(splitLabel({ first: false, vertical: false }), 'Split view, right pane');
  assert.equal(splitLabel({ first: true, vertical: true }), 'Split view, top pane');
  assert.equal(splitLabel({ first: false, vertical: true }), 'Split view, bottom pane');
});
