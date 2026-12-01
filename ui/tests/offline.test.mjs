// Covers: UI-042 (the footer's Offline pill never overlaps the logo, the profile button or the footer buttons: it
// takes the form that fits its slot, the rail shows the icon pill)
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

const { offlineFit, ICON_PILL } = await load('../src/components/offlineFit.ts');

test('the full pill only when its natural width fits the slot', () => {
  assert.equal(offlineFit(120, 66), 'full');
  assert.equal(offlineFit(66, 66), 'full');
  assert.equal(offlineFit(65.5, 66), 'icon');
});

test('the icon pill while it fits next to the logo, else the logo gives way', () => {
  assert.equal(ICON_PILL, 20);
  assert.equal(offlineFit(40, 66), 'icon');
  assert.equal(offlineFit(20, 66), 'icon');
  assert.equal(offlineFit(19, 66), 'bare');
  assert.equal(offlineFit(0, 66), 'bare');
});

test('the pill is a lazy chunk that re-fits on every slot resize and is an icon pill in the rail', () => {
  const src = readFileSync(new URL('../src/components/OfflineIndicator.svelte', import.meta.url), 'utf8');
  assert.match(src, /new ResizeObserver\(update\)/);
  assert.match(src, /observer\.observe\(slot\)/);
  assert.match(src, /:global\(:root\[data-rail\]\) \.offline \{/);
  // The word stays readable for screen readers in the icon pill (not display: none).
  assert.doesNotMatch(src, /\.word[^{]*\{[^}]*display:\s*none/);
  const badge = readFileSync(new URL('../src/components/OfflineBadge.svelte', import.meta.url), 'utf8');
  assert.match(badge, /import\('\.\/OfflineIndicator\.svelte'\)/);
});
