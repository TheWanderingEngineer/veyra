// Covers: KEY-003, TAB-009 (palette fuzzy matching and ranking rules, src/lib/fuzzy.ts)
//
// Run with `npm test` (no extra dependencies: the TypeScript source is transpiled in memory with the
// typescript package that `npm run check` already uses).
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import ts from 'typescript';

const source = readFileSync(new URL('../src/lib/fuzzy.ts', import.meta.url), 'utf8');
const js = ts.transpileModule(source, {
  compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 },
}).outputText;
const { fuzzyScore, rank, NO_MATCH } = await import(`data:text/javascript;base64,${Buffer.from(js).toString('base64')}`);

test('empty query matches everything with score 0', () => {
  assert.equal(fuzzyScore('', 'New tab'), 0);
  assert.equal(fuzzyScore('   ', 'New tab'), 0);
});

test('rule order: exact > prefix > word-start substring > substring > subsequence > none', () => {
  const exact = fuzzyScore('new tab', 'New tab');
  const prefix = fuzzyScore('new', 'New tab');
  const wordStart = fuzzyScore('tab', 'New tab');
  const inside = fuzzyScore('ab', 'New tab');
  const subsequence = fuzzyScore('nwtb', 'New tab');
  assert.equal(exact, 1000);
  assert.ok(prefix > wordStart, `${prefix} > ${wordStart}`);
  assert.ok(wordStart > inside, `${wordStart} > ${inside}`);
  assert.ok(inside > subsequence, `${inside} > ${subsequence}`);
  assert.ok(subsequence > 0);
  assert.equal(fuzzyScore('xyz', 'New tab'), NO_MATCH);
  assert.equal(fuzzyScore('bat', 'New tab'), NO_MATCH); // Letters out of order.
});

test('case-insensitive', () => {
  assert.equal(fuzzyScore('NEW TAB', 'new tab'), 1000);
  assert.equal(fuzzyScore('Gamma', 'PaletteGamma'), fuzzyScore('gamma', 'palettegamma'));
});

test('shorter texts win within a rule', () => {
  assert.ok(fuzzyScore('new', 'New tab') > fuzzyScore('new', 'New private window'));
  assert.ok(fuzzyScore('tab', 'New tab') > fuzzyScore('tab', 'Search all open tabs'));
});

test('subsequence prefers word starts and consecutive letters', () => {
  // "nt": N(ew) T(ab) hits two word starts; in "Inspect" both letters are mid-word.
  assert.ok(fuzzyScore('nt', 'New tab') > fuzzyScore('nt', 'Inspect'), 'word starts');
  assert.ok(fuzzyScore('dvt', 'Developer tools') > 0);
  // A word start candidate is skipped when the rest of the word no longer fits after it.
  assert.ok(fuzzyScore('ac', 'zabc ad') > 0);
});

test('several words match in any order; the weakest word decides', () => {
  assert.ok(fuzzyScore('tab new', 'New tab') > 0);
  assert.equal(fuzzyScore('tab zzz', 'New tab'), NO_MATCH);
  // The phrase as typed beats the same words apart.
  assert.ok(fuzzyScore('new tab', 'Open a new tab') > fuzzyScore('tab new', 'Open a new tab'));
});

test('rank: best match first, ties keep input order, non-matches dropped', () => {
  const items = [
    { title: 'Reopen closed tab' },
    { title: 'New window' },
    { title: 'New tab' },
    { title: 'Close tab' },
  ];
  const ranked = rank(items, 'new tab', (i) => [{ text: i.title, weight: 1 }]);
  assert.deepEqual(
    ranked.map((i) => i.title),
    ['New tab'],
  );
  const tabs = rank(items, 'tab', (i) => [{ text: i.title, weight: 1 }]);
  assert.deepEqual(
    tabs.map((i) => i.title),
    ['New tab', 'Close tab', 'Reopen closed tab'],
  );
});

test('rank: field weights and boosts (recent commands first)', () => {
  const items = [
    { title: 'Zoom in', url: '' },
    { title: 'GitHub', url: 'https://zoom.example/' },
  ];
  // A title hit beats the same hit in a lower-weighted URL.
  const r = rank(items, 'zoom', (i) => [
    { text: i.title, weight: 1 },
    { text: i.url, weight: 0.7 },
  ]);
  assert.equal(r[0].title, 'Zoom in');
  // Empty query: order by boost only (recent first), stable otherwise.
  const recent = new Map([['History', 2], ['Downloads', 1]]);
  const all = ['Settings', 'Downloads', 'History', 'Print'].map((title) => ({ title }));
  const byBoost = rank(all, '', (i) => [{ text: i.title, weight: 1 }], (i) => recent.get(i.title) ?? 0);
  assert.deepEqual(
    byBoost.map((i) => i.title),
    ['History', 'Downloads', 'Settings', 'Print'],
  );
});
