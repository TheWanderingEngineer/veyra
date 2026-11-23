// Covers: THM-013 (the Matte / Glossy finish: src/lib/theme.ts applies it, public/glossy.css only acts under
// <html data-finish="glossy"> and every finish token it defines is documented, with its Matte fallback, in
// src/styles/tokens.css)
//
// Run with `npm test` (the TypeScript source is transpiled in memory with the typescript package).
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import ts from 'typescript';

const load = async (path) => {
  // theme.ts imports the page bridge, which these tests do not need.
  const source = readFileSync(new URL(path, import.meta.url), 'utf8').replace(
    /^import \{ connectPage \} from '\.\/page-bridge';$/m,
    'const connectPage = () => { throw new Error("no bridge in tests"); };',
  );
  const js = ts.transpileModule(source, {
    compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 },
  }).outputText;
  return import(`data:text/javascript;base64,${Buffer.from(js).toString('base64')}`);
};

/** The few DOM parts applyFinish() touches. */
function fakeDocument() {
  const links = [];
  return {
    links,
    documentElement: { dataset: {} },
    getElementById: (id) => links.find((link) => link.html.includes(`id="${id}"`)) ?? null,
    head: {
      insertAdjacentHTML(where, html) {
        assert.equal(where, 'beforeend');
        links.push({ html, onload: null });
      },
    },
  };
}

const theme = await load('../src/lib/theme.ts');

test('applyFinish sets the attribute and links the glossy stylesheet once', () => {
  const doc = fakeDocument();
  globalThis.document = doc;
  theme.applyFinish('glossy');
  assert.equal(doc.documentElement.dataset.finish, 'glossy');
  assert.equal(doc.links.length, 1);
  assert.match(doc.links[0].html, /href="\/glossy\.css"/);
  theme.applyFinish('matte');
  assert.equal(doc.documentElement.dataset.finish, 'matte');
  // A load after a switch back keeps Matte (it only sets the attribute again, for the frame colors).
  doc.links[0].onload();
  assert.equal(doc.documentElement.dataset.finish, 'matte');
  theme.applyFinish('glossy');
  assert.equal(doc.links.length, 1, 'the stylesheet stays linked; only the attribute switches');
  for (const bad of [undefined, null, 'Glossy', 'shiny', 1]) {
    theme.applyFinish(bad);
    assert.equal(doc.documentElement.dataset.finish, 'matte', String(bad));
  }
  delete globalThis.document;
});

test('finish values and settings.changed events', () => {
  assert.deepEqual([...theme.FINISHES], ['matte', 'glossy']);
  assert.ok(theme.isFinishName('glossy') && theme.isFinishName('matte'));
  assert.ok(!theme.isFinishName('Glossy') && !theme.isFinishName(''));
  assert.equal(theme.finishFromChange({ key: 'appearance.finish', value: 'glossy' }), 'glossy');
  assert.equal(theme.finishFromChange({ key: 'appearance.finish', value: 'chrome' }), null);
  assert.equal(theme.finishFromChange({ key: 'appearance.theme', value: 'glossy' }), null);
});

test('glossy.css only acts under data-finish="glossy" and its finish tokens are documented', () => {
  const css = readFileSync(new URL('../public/glossy.css', import.meta.url), 'utf8').replace(/\/\*[\s\S]*?\*\//g, '');
  const key = ":root[data-finish='glossy']";
  // Every selector of every rule (inside @media blocks too) starts with the key.
  const selectors = [...css.matchAll(/([^{};]+)\{/g)]
    .map((m) => m[1].trim())
    .filter((s) => !s.startsWith('@'));
  assert.ok(selectors.length > 10);
  // Commas outside parentheses separate selectors (:not(a, b) is one).
  const split = (list) => {
    const out = [''];
    let depth = 0;
    for (const c of list) {
      depth += c === '(' ? 1 : c === ')' ? -1 : 0;
      if (c === ',' && depth === 0) out.push('');
      else out[out.length - 1] += c;
    }
    return out.map((s) => s.trim());
  };
  for (const list of selectors) {
    for (const sel of split(list)) assert.ok(sel.startsWith(key), `not keyed on the finish: ${sel}`);
  }
  const tokens = readFileSync(new URL('../src/styles/tokens.css', import.meta.url), 'utf8');
  assert.match(tokens, /--shadow-popover:/);
  for (const name of ['--sheen', '--edge-highlight', '--glass', '--glass-blur']) {
    assert.match(css, new RegExp(`${name}:`), `glossy.css defines ${name}`);
    assert.ok(tokens.includes(`var(${name}, `), `tokens.css documents var(${name}, <Matte fallback>)`);
  }
});
