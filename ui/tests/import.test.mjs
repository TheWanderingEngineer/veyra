// Covers: IMP-001, IMP-002, IMP-003 (the import replies checked and the report the user reads:
// src/components/import/importModel.ts); ONB-001 (the welcome page's data: steps, the built-in themes, tips,
// state and secure DNS lines; src/pages/welcome/steps.ts)
//
// Run with `npm test` (the TypeScript sources are transpiled in memory with the typescript package).
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import ts from 'typescript';

const url = (path, replace = {}) => {
  let source = readFileSync(new URL(path, import.meta.url), 'utf8');
  for (const [from, to] of Object.entries(replace)) source = source.replaceAll(from, to);
  const js = ts.transpileModule(source, { compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 } }).outputText;
  return `data:text/javascript;base64,${Buffer.from(js).toString('base64')}`;
};
const M = await import(url('../src/components/import/importModel.ts'));
const themesUrl = url('../src/lib/themes.ts');
const paletteUrl = url('../src/lib/palette.ts', {
  "import { connectPage } from './page-bridge';": 'const connectPage = () => { throw new Error("no bridge in tests"); };',
  "from './themes';": `from '${themesUrl}';`,
});
const P = await import(paletteUrl);
const W = await import(url('../src/pages/welcome/steps.ts', { "'../../lib/palette'": `'${paletteUrl}'`, "'../../lib/themes'": `'${themesUrl}'` }));

test('detected profiles are checked and labelled', () => {
  const list = M.parseProfiles({
    profiles: [
      { id: 'chrome/Default', browser: 'chrome', browserName: 'Chrome', name: 'Person 1', bookmarks: true, history: true, engines: false },
      { id: 'chrome/Profile 1', browser: 'chrome', browserName: 'Chrome', name: 'Work', bookmarks: true, history: 'yes' },
      { id: 'edge/Default', browser: 'edge', browserName: 'Edge', name: 'Profile 1', bookmarks: false, history: true },
      { id: '', browserName: 'Bad' },
      'nonsense',
    ],
  });
  assert.equal(list.length, 3);
  assert.equal(list[1].history, false);
  assert.equal(M.profileLabel(list[0], list), 'Chrome · Person 1');
  assert.equal(M.profileLabel(list[2], list), 'Edge');
  assert.deepEqual(M.parseProfiles(null), []);
  assert.deepEqual(M.parseProfiles({ profiles: 'x' }), []);
});

test('the report reads like a sentence', () => {
  const r = M.parseReport({
    bookmarks: { found: 154, added: 142, duplicates: 12, skipped: 0, folders: 3 },
    history: { found: 3300, added: 3210, duplicates: 0, skipped: 90 },
    engines: { found: 1, added: 1 },
    undo: 'abc',
  });
  const t = M.reportText(r);
  assert.equal(t.added, 'Imported 142 bookmarks, 3,210 history entries and 1 search engine.');
  assert.equal(t.skipped, '12 duplicates and 90 unsupported items skipped.');
  assert.deepEqual(t.errors, []);
  assert.equal(r.undo, 'abc');

  const only = M.reportText(M.parseReport({ bookmarks: { added: 1, duplicates: 1 }, history: { error: 'History is not available.' } }));
  assert.equal(only.added, 'Imported 1 bookmark.');
  assert.equal(only.skipped, '1 duplicate skipped.');
  assert.deepEqual(only.errors, ['History is not available.']);
  assert.equal(M.parseReport('x'), null);
  assert.equal(M.reportText(M.parseReport({ bookmarks: { added: -4, duplicates: NaN } })).added, 'Imported 0 bookmarks.');
});

test('welcome: six steps; the themes are the built-in themes (THM-007), each selectable and recognized', async () => {
  assert.deepEqual([...W.STEPS], ['welcome', 'import', 'theme', 'privacy', 'sync', 'tips']);
  const T = await import(themesUrl);
  assert.deepEqual(W.THEMES.map((t) => t.id), T.THEMES.map((t) => t.id));
  assert.ok(W.THEMES.length >= 6);
  for (const t of W.THEMES) {
    assert.equal(W.themeIdOf(t.palette), t.id, t.id);
    assert.match(t.swatch, /gradient\(/);
  }
  assert.equal(W.themeIdOf(''), T.DEFAULT_THEME);
  // Another accent on a theme keeps that theme selected.
  assert.equal(W.themeIdOf(P.encodePalette(P.withTheme(P.presetSource(P.PRESETS[1]), 'fjord'))), 'fjord');
  assert.equal(W.themeIdOf('garbage'), '');
});

test('welcome: tips per platform, state and secure DNS lines', () => {
  assert.match(W.tips(true).map((t) => t.text).join(' '), /⇧⌘P.*|two fingers/);
  assert.match(W.tips(false)[1].text, /Ctrl\+Shift\+P/);
  assert.ok(W.tips(false).every((t) => t.title && t.text));
  const s = W.parseState({ theme: 'neon', palette: 3, shields: 'standard', dns: { mode: 'secure', provider: 'Quad9' }, mac: true });
  assert.equal(s.theme, 'system');
  assert.equal(s.palette, '');
  assert.equal(s.mac, true);
  assert.match(W.dnsText(s.dns), /on \(Quad9\)/);
  assert.match(W.dnsText({ mode: 'off', provider: '' }), /off/);
  assert.match(W.dnsText({ mode: 'automatic', provider: '' }), /automatic/);
  assert.match(W.dnsText(null), /Settings/);
});
