// Covers: GRP-001 (group colors: palette ids and custom "#rrggbb" colors, their CSS and labels)
//
// Run with `npm test` (the TypeScript source is transpiled in memory with the typescript package).
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import ts from 'typescript';

const read = (path) => readFileSync(new URL(path, import.meta.url), 'utf8');
/** Transpiles the sources (relative imports between them removed: they are concatenated) and imports them. */
const load = async (...paths) => {
  const source = paths.map((p) => read(p).replace(/^import .*$/gm, '')).join('\n');
  const js = ts.transpileModule(source, {
    compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 },
  }).outputText;
  return import(`data:text/javascript;base64,${Buffer.from(js).toString('base64')}`);
};

const { isCustomColor, colorName, groupColorCss } = await load('../src/lib/groupColor.ts', '../src/lib/groupColorCss.ts');

test('custom colors are lowercase #rrggbb only (like veyra::tabs::IsCustomGroupColor)', () => {
  assert.equal(isCustomColor('#1f9d8a'), true);
  for (const c of ['blue', '#1F9D8A', '#1f9d8', '#1f9d8a00', '1f9d8a', '#1f9d8g', '']) assert.equal(isCustomColor(c), false, c);
});

test('palette ids use their token, unknown ids fall back to grey, odd characters are dropped', () => {
  assert.equal(groupColorCss('blue'), 'var(--group-blue, var(--group-grey))');
  assert.equal(groupColorCss('mauve'), 'var(--group-mauve, var(--group-grey))');
  assert.equal(groupColorCss('re;d}'), 'var(--group-red, var(--group-grey))');
});

test('a custom color keeps its hue and gets a lightness per theme, the same in the list (GroupHead.svelte)', () => {
  const css = groupColorCss('#1f9d8a');
  assert.match(css, /^light-dark\(oklch\(from #1f9d8a clamp\(\.4,l,\.52\) min\(c,\.19\) h\),oklch\(from #1f9d8a clamp\(\.8,l,\.86\) min\(c,\.13\) h\)\)$/);
  const head = read('../src/components/GroupHead.svelte').replace(/\s+/g, '');
  assert.ok(
    head.includes('--g:light-dark(oklch(fromvar(--gx)clamp(0.4,l,0.52)min(c,0.19)h),oklch(fromvar(--gx)clamp(0.8,l,0.86)min(c,0.13)h))'),
    'GroupHead.svelte has the same formula',
  );
});

test('labels name a custom color "custom"', () => {
  assert.equal(colorName('green'), 'green');
  assert.equal(colorName('#1f9d8a'), 'custom');
});
