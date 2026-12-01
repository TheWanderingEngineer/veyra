// Covers: TAB-014 (a renamed tab keeps its icon: the letter shown without a favicon comes from the page, not from
// the tab's custom name), TAB-004 (the letter fallback itself)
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

const { tabMonogram } = await load('../src/lib/url.ts');

test('an http(s) tab takes its letter and tint from the host, renamed or not', () => {
  const plain = tabMonogram({ url: 'https://www.example.com/a', title: 'Example Domain', pageTitle: 'Example Domain' });
  const renamed = tabMonogram({ url: 'https://www.example.com/a', title: 'My notes', pageTitle: 'Example Domain' });
  assert.deepEqual(plain, ['E', plain[1]]);
  assert.deepEqual(renamed, plain);
});

test('a renamed tab without a host takes its letter and tint from the page title, not its name', () => {
  const plain = tabMonogram({ url: 'veyra://settings/', title: 'Settings', pageTitle: 'Settings' });
  const renamed = tabMonogram({ url: 'veyra://settings/', title: 'Zebra', pageTitle: 'Settings' });
  assert.equal(plain[0], 'S');
  assert.deepEqual(renamed, plain);
  // file: pages too.
  assert.equal(tabMonogram({ url: 'file:///C:/notes.txt', title: 'Work', pageTitle: 'notes.txt' })[0], 'N');
});

test('without a page title (older snapshots, other callers) the shown title is used', () => {
  assert.equal(tabMonogram({ url: 'about:blank', title: 'blank page' })[0], 'B');
  assert.equal(tabMonogram({ url: 'about:blank', title: '  ' })[0], '·');
  // An empty page title stays the page's (no fallback to the custom name).
  assert.equal(tabMonogram({ url: 'about:blank', title: 'Custom', pageTitle: '' })[0], '·');
});

test('the sidebar favicon uses tabMonogram (not the shown title)', () => {
  const src = readFileSync(new URL('../src/components/Favicon.svelte', import.meta.url), 'utf8');
  assert.match(src, /tabMonogram\(tab\)/);
  assert.doesNotMatch(src, /monogram\(tab\.url, tab\.title\)/);
});
