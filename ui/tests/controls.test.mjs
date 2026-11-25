// Covers: the shared Select (src/lib/controls/select.ts): moving through the options, type-ahead, and placing the
// list inside the viewport (the narrow sidebar and small popovers must never cut it off).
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

const { edge, find, place, step } = await load('../src/lib/controls/select.ts');

const opts = [
  { value: 0, label: 'No timer' },
  { value: 15, label: '15 min' },
  { value: 30, label: '30 min', disabled: true },
  { value: 45, label: '45 min' },
  { value: 60, label: '1 h' },
];

test('step skips disabled options and stops at the ends', () => {
  assert.equal(step(opts, 1, 1), 3);
  assert.equal(step(opts, 3, -1), 1);
  assert.equal(step(opts, 4, 1), 4);
  assert.equal(step(opts, 0, -1), 0);
  assert.equal(step(opts, -1, 1), 0);
});

test('edge finds the first and last enabled option', () => {
  assert.equal(edge(opts), 0);
  assert.equal(edge(opts, true), 4);
  const off = [{ value: 'a', label: 'A', disabled: true }, { value: 'b', label: 'B' }, { value: 'c', label: 'C', disabled: true }];
  assert.equal(edge(off), 1);
  assert.equal(edge(off, true), 1);
  assert.equal(edge([]), -1);
  assert.equal(edge([{ value: 1, label: 'x', disabled: true }]), -1);
});

test('find: type-ahead by prefix, case-insensitive, wrapping, skipping disabled', () => {
  const engines = ['DuckDuckGo', 'Brave Search', 'Bing', 'Ecosia', 'Startpage', 'Google'].map((label, i) => ({ value: i, label }));
  assert.equal(find(engines, 0, 'b'), 1);
  assert.equal(find(engines, 1, 'b'), 2, 'the same letter again moves to the next match');
  assert.equal(find(engines, 2, 'b'), 1, 'and wraps');
  assert.equal(find(engines, 1, 'bb'), 2, 'a repeated letter cycles');
  assert.equal(find(engines, 1, 'bi'), 2);
  assert.equal(find(engines, 1, 'br'), 1, 'a longer prefix may keep the current option');
  assert.equal(find(engines, 0, 'G'), 5);
  assert.equal(find(engines, 0, 'x'), -1);
  assert.equal(find(opts, 1, '3'), -1, 'disabled options are skipped');
  assert.equal(find(opts, 0, '4'), 3);
  // Indented labels (folder trees) match on their text.
  assert.equal(find([{ value: 1, label: '  Work' }], -1, 'w'), 0);
});

const button = { top: 100, bottom: 126, left: 20, width: 120 };

test('place: below the button when it fits', () => {
  const p = place(button, 100, 200, 1000, 800);
  assert.deepEqual(p, { top: 130, left: 20, width: 120, maxHeight: 800 - 126 - 4 - 6, up: false });
});

test('place: above when there is no room below and more above', () => {
  // A footer control near the bottom of the sidebar (the ambient sleep timer).
  const a = { top: 760, bottom: 786, left: 40, width: 90 };
  const p = place(a, 110, 260, 264, 800);
  assert.equal(p.up, true);
  assert.equal(p.top, 760 - 4 - 260);
  assert.ok(p.top >= 6);
  assert.equal(p.width, 110, 'as wide as its content');
});

test('place: taller than the room scrolls inside the viewport', () => {
  const a = { top: 250, bottom: 276, left: 10, width: 100 };
  const p = place(a, 100, 2000, 400, 600);
  assert.equal(p.up, false, 'more room below');
  assert.equal(p.maxHeight, 600 - 276 - 4 - 6);
  assert.ok(p.top + p.maxHeight <= 600 - 6);
  const q = place({ top: 400, bottom: 426, left: 10, width: 100 }, 100, 2000, 400, 600);
  assert.equal(q.up, true);
  assert.equal(q.top, 6, 'starts at the margin');
  assert.equal(q.top + q.maxHeight, 400 - 4);
});

test('place: never past the left or right edge of a narrow sidebar', () => {
  const vw = 220;
  // A wide list from a button near the right edge moves left.
  const p = place({ top: 50, bottom: 76, left: 150, width: 60 }, 180, 100, vw, 700);
  assert.equal(p.width, 180);
  assert.equal(p.left, vw - 6 - 180);
  // Wider than the viewport: as wide as it can be, at the margin.
  const q = place({ top: 50, bottom: 76, left: 150, width: 60 }, 500, 100, vw, 700);
  assert.equal(q.width, vw - 12);
  assert.equal(q.left, 6);
  // A button partly outside on the left.
  const r = place({ top: 50, bottom: 76, left: -20, width: 80 }, 50, 100, vw, 700);
  assert.equal(r.left, 6);
});

test('place: no room at all gives an empty height, not a negative one', () => {
  const p = place({ top: 2, bottom: 28, left: 0, width: 50 }, 50, 100, 300, 30);
  assert.ok(p.maxHeight >= 0);
});
