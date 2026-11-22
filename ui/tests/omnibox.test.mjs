// Covers: OMN-006 (keyword chip lookup), OMN-010 (quick answers), OMN-003 (remote suggestion reply validation)
//
// src/components/omnibox/local.ts, transpiled in memory like fuzzy.test.mjs. What Enter opens is tested natively
// (tests/unit/omnibox_keywords_test.cc); this covers when the sidebar shows the chip and the local answers.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import ts from 'typescript';

const source = readFileSync(new URL('../src/components/omnibox/local.ts', import.meta.url), 'utf8');
const js = ts.transpileModule(source, {
  compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 },
}).outputText;
const { parseKeywords, keywordFor, parseRemote, evaluate, convert, quickAnswer, formatNumber } = await import(
  `data:text/javascript;base64,${Buffer.from(js).toString('base64')}`
);

const reply = {
  keywords: [
    { keyword: 'yt', name: 'YouTube', search: true, source: 'engine:youtube' },
    { keyword: 'news', name: 'News', search: false, source: 'bookmark:3' },
    { keyword: 'yt', name: 'Duplicate', search: true },
    { keyword: 'Bad Word', name: 'x', search: true },
    { keyword: 'gh', name: '', search: true },
    'junk',
  ],
};

test('parseKeywords keeps valid search keywords only', () => {
  assert.deepEqual(parseKeywords(reply), [
    { keyword: 'yt', name: 'YouTube' },
    { keyword: 'gh', name: 'gh' },
  ]);
  assert.throws(() => parseKeywords(null));
  assert.throws(() => parseKeywords({ keywords: 'x' }));
});

test('keywordFor matches one exact word, case-insensitively', () => {
  const k = parseKeywords(reply);
  assert.equal(keywordFor('yt', k)?.name, 'YouTube');
  assert.equal(keywordFor('  YT ', k)?.name, 'YouTube');
  assert.equal(keywordFor('yt cats', k), null);
  assert.equal(keywordFor('ytx', k), null);
  assert.equal(keywordFor('news', k), null); // A plain bookmark keyword has no chip.
  assert.equal(keywordFor('', k), null);
});

test('parseRemote validates suggestion replies', () => {
  assert.deepEqual(parseRemote({ items: [' a ', 'a', 'b\u0001', 3, '', 'c'], status: 'ok' }), ['a', 'c']);
  assert.deepEqual(parseRemote({ items: [], status: 'private' }), []);
  assert.equal(parseRemote({ items: Array.from({ length: 20 }, (_, i) => `s${i}`) }).length, 8);
  assert.throws(() => parseRemote({}));
});

test('calculator', () => {
  assert.equal(evaluate('2^10'), 1024);
  assert.equal(evaluate('2^3^2'), 512); // Right-associative.
  assert.equal(evaluate('-2^2'), -4);
  assert.equal(evaluate('(1+2)*3'), 9);
  assert.equal(evaluate('10 % 4'), 2);
  assert.equal(evaluate('7/2'), 3.5);
  assert.equal(evaluate('1e3+1'), 1001);
  assert.equal(evaluate('3 × 4 ÷ 2'), 6);
  assert.equal(evaluate('1/0'), null);
  assert.equal(evaluate('2+'), null);
  assert.equal(evaluate('alert(1)'), null);
  assert.equal(evaluate('(((1)'), null);
  assert.equal(evaluate(''), null);
  assert.equal(evaluate('10^400'), null); // Overflow.
});

test('quick answers', () => {
  assert.equal(quickAnswer('=2^10'), '1024');
  assert.equal(quickAnswer('= 0.1 + 0.2'), '0.3');
  assert.equal(quickAnswer('12*7'), '84');
  assert.equal(quickAnswer('10 km in mi'), '6.213711922 mi');
  assert.equal(quickAnswer('5 kg to lb'), '11.02311311 lb');
  assert.equal(quickAnswer('100 f to c'), '37.77777778 °C');
  assert.equal(quickAnswer('0 c in f'), '32 °F');
  assert.equal(quickAnswer('1 gal in l'), '3.785411784 l');
  // Never for plain numbers, words, dates or mixed dimensions.
  assert.equal(quickAnswer('2024'), null);
  assert.equal(quickAnswer('cats'), null);
  assert.equal(quickAnswer('2024-01-05'), '2018'); // Arithmetic as typed (like other browsers' calculators).
  assert.equal(quickAnswer('5 kg in km'), null);
  assert.equal(quickAnswer('yt cats'), null);
  assert.equal(quickAnswer('=abc'), null);
});

test('formatNumber', () => {
  assert.equal(formatNumber(1 / 3), '0.3333333333');
  assert.equal(formatNumber(-0), '0');
  assert.equal(formatNumber(2 ** 60), '1.152921505e+18');
  assert.equal(formatNumber(Infinity), '');
});
