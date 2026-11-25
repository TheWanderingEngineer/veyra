// Covers: THM-013 (the finishes: src/lib/theme.ts applies the finish and its parameters, public/finish.css defines
// each finish with the browser's parameter defaults and only acts under <html data-finish>, its public tokens are
// documented with their Matte fallback in src/styles/tokens.css, and the settings page labels every parameter)
//
// Run with `npm test` (the TypeScript source is transpiled in memory with the typescript package).
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import ts from 'typescript';

const load = async (path) => {
  // theme.ts imports the page bridge, which these tests do not need; finishes.ts one helper, inlined here.
  const source = readFileSync(new URL(path, import.meta.url), 'utf8')
    .replace(/^import \{ connectPage \} from '\.\/page-bridge';$/m, 'const connectPage = () => { throw new Error("no bridge in tests"); };')
    // As in `npm run dev` (the builds leave the stylesheet link out: the browser serves pages with it).
    .replace(/import\.meta\.env\.DEV/g, 'true')
    .replace(
      /^import \{ paramPrefix \} from '\.\/finishValues';$/m,
      readFileSync(new URL('../src/pages/settings/finishValues.ts', import.meta.url), 'utf8')
        .replace(/^import .*$/gm, '')
        .replace(/^export /gm, ''),
    );
  const js = ts.transpileModule(source, {
    compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 },
  }).outputText;
  return import(`data:text/javascript;base64,${Buffer.from(js).toString('base64')}`);
};

/** The few DOM parts theme.ts touches. */
function fakeDocument() {
  const links = [];
  const attrs = new Map();
  return {
    links,
    attrs,
    documentElement: {
      dataset: {},
      get attributes() {
        return [...attrs.keys()].map((name) => ({ name }));
      },
      setAttribute: (name, value) => attrs.set(name, String(value)),
      removeAttribute: (name) => attrs.delete(name),
    },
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
const css = readFileSync(new URL('../public/finish.css', import.meta.url), 'utf8').replace(/\/\*[\s\S]*?\*\//g, '');
const schema = readFileSync(new URL('../../app/features/settings/core/settings_schema.cc', import.meta.url), 'utf8');

/** {finish: {param: default}} from FinishParams() in settings_schema.cc. */
const schemaParams = Object.fromEntries(
  [...schema.matchAll(/std::vector<FinishParam> k(\w+) = \{([^;]*)\};/g)].map(([, name, body]) => [
    name.toLowerCase(),
    Object.fromEntries([...body.matchAll(/\{"(\w+)", (\d+)\}/g)].map(([, p, v]) => [p, Number(v)])),
  ]),
);

test('applyFinish sets the attribute, links the stylesheet once and replaces the parameters', () => {
  const doc = fakeDocument();
  globalThis.document = doc;
  theme.applyFinish('glossy', { sheen: 70, depth: 140, Bad: 3, x: 'no' });
  assert.equal(doc.documentElement.dataset.finish, 'glossy');
  assert.equal(doc.links.length, 1);
  assert.match(doc.links[0].html, /href="\/finish\.css"/);
  assert.deepEqual(Object.fromEntries(doc.attrs), { 'data-fx-sheen': '70', 'data-fx-depth': '100' });
  // A new finish without parameters drops the old ones (the stylesheet's defaults apply until they arrive).
  theme.applyFinish('paper');
  assert.equal(doc.documentElement.dataset.finish, 'paper');
  assert.equal(doc.attrs.size, 0);
  theme.applyFinish('paper', { grain: 12.4, lift: -5 });
  assert.deepEqual(Object.fromEntries(doc.attrs), { 'data-fx-grain': '12', 'data-fx-lift': '0' });
  // The same finish again without parameters keeps them.
  theme.applyFinish('paper');
  assert.equal(doc.attrs.size, 2);
  // A load after a switch keeps the current finish (it only sets the attribute again, for the frame colors).
  theme.applyFinish('matte');
  doc.links[0].onload();
  assert.equal(doc.documentElement.dataset.finish, 'matte');
  assert.equal(doc.links.length, 1, 'the stylesheet stays linked; only the attributes switch');
  for (const bad of [undefined, null, 'Glossy', 'shiny', 1]) {
    theme.applyFinish(bad);
    assert.equal(doc.documentElement.dataset.finish, 'matte', String(bad));
  }
  delete globalThis.document;
});

test('held parameters (a slider drag) win over replies until released', () => {
  const doc = fakeDocument();
  globalThis.document = doc;
  theme.applyFinish('glossy', { sheen: 70, blur: 50 });
  theme.holdFinishParams({ sheen: 20 });
  assert.equal(doc.attrs.get('data-fx-sheen'), '20');
  theme.applyFinishParams({ sheen: 70, blur: 40 });
  assert.equal(doc.attrs.get('data-fx-sheen'), '20');
  assert.equal(doc.attrs.get('data-fx-blur'), '40');
  assert.ok(theme.applyFinishChange({ key: 'appearance.glossy.sheen', value: 55 }));
  assert.equal(doc.attrs.get('data-fx-sheen'), '20', 'held');
  theme.holdFinishParams(null);
  assert.ok(theme.applyFinishChange({ key: 'appearance.glossy.sheen', value: 55 }));
  assert.equal(doc.attrs.get('data-fx-sheen'), '55');
  // Another finish's parameter is about the finish but changes nothing here.
  assert.ok(theme.applyFinishChange({ key: 'appearance.paper.grain', value: 5 }));
  assert.equal(doc.attrs.get('data-fx-grain'), undefined);
  assert.ok(!theme.applyFinishChange({ key: 'appearance.theme', value: 'dark' }));
  assert.ok(theme.applyFinishChange({ key: 'appearance.finish', value: 'aurora' }));
  assert.equal(doc.documentElement.dataset.finish, 'aurora');
  assert.equal(doc.attrs.size, 0);
  delete globalThis.document;
});

test('finish values, keys and settings.changed events', () => {
  assert.deepEqual([...theme.FINISHES], ['matte', 'glossy', 'frosted', 'satin', 'paper', 'aurora']);
  assert.deepEqual(Object.keys(schemaParams), [...theme.FINISHES], 'settings_schema.cc lists the same finishes');
  assert.ok(theme.isFinishName('glossy') && theme.isFinishName('aurora'));
  assert.ok(!theme.isFinishName('Glossy') && !theme.isFinishName('') && !theme.isFinishName(null));
  assert.equal(theme.finishFromChange({ key: 'appearance.finish', value: 'satin' }), 'satin');
  assert.equal(theme.finishFromChange({ key: 'appearance.finish', value: 'chrome' }), null);
  assert.equal(theme.finishFromChange({ key: 'appearance.theme', value: 'glossy' }), null);
  assert.deepEqual(theme.finishParamKey('appearance.glossy.sheen'), { finish: 'glossy', param: 'sheen' });
  for (const bad of ['appearance.finish', 'appearance.shiny.sheen', 'appearance.glossy.Sheen', 'x.glossy.sheen', 'appearance.glossy.a.b', 3]) {
    assert.equal(theme.finishParamKey(bad), null, String(bad));
  }
  assert.deepEqual(theme.parseFinishParams({ a: 1, b: NaN, c: '3', d: 250 }), { a: 1, d: 100 });
  assert.deepEqual(theme.parseFinishParams(null), {});
});

test('finish.css defines every finish with the browser defaults and only acts under data-finish', () => {
  for (const [finish, params] of Object.entries(schemaParams)) {
    const block = css.match(new RegExp(`\\[data-finish='${finish}'\\] \\{([^}]*)\\}`));
    assert.ok(block, `token block for ${finish}`);
    for (const [param, value] of Object.entries(params)) {
      assert.ok(
        block[1].includes(`--fxp-${param}: attr(data-fx-${param} type(<number>), ${value});`),
        `${finish}.${param}: attr() fallback ${value} like settings_schema.cc`,
      );
    }
    const used = [...block[1].matchAll(/data-fx-(\w+)/g)].map((m) => m[1]);
    assert.deepEqual([...new Set(used)].sort(), Object.keys(params).sort(), `${finish} reads exactly its parameters`);
  }
  // light-dark() takes colors only (a percentage or number inside makes the whole value invalid).
  assert.doesNotMatch(css, /light-dark\(\s*[\d.]+%?\s*,/);
  // Every selector is keyed on the finish (tokens, components) or is a preview, the noise definitions or @property.
  const selectors = [...css.matchAll(/([^{};]+)\{/g)].map((m) => m[1].trim()).filter((s) => !s.startsWith('@'));
  assert.ok(selectors.length > 30);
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
    for (const sel of split(list)) {
      assert.ok(
        /^(:root\[data-finish|:root:is\(\[data-finish|\[data-finish|:is\(\[data-finish|\.fx-pv)/.test(sel) || sel === ':root',
        `not keyed on the finish: ${sel}`,
      );
    }
  }
  const tokens = readFileSync(new URL('../src/styles/tokens.css', import.meta.url), 'utf8');
  assert.match(tokens, /--shadow-popover:/);
  for (const name of ['--sheen', '--edge-highlight', '--glass', '--glass-blur']) {
    assert.match(css, new RegExp(`${name}:`), `finish.css defines ${name}`);
    assert.ok(tokens.includes(`var(${name}, `), `tokens.css documents var(${name}, <Matte fallback>)`);
  }
});

test('the settings page labels every parameter of every finish', async () => {
  const finishes = await load('../src/pages/settings/finishes.ts');
  for (const [finish, params] of Object.entries(schemaParams)) {
    const info = finishes.FINISH_INFO[finish];
    assert.ok(info?.label && info.desc, finish);
    assert.deepEqual(Object.keys(info.params), Object.keys(params), `${finish}: labels in the browser's order`);
  }
  assert.deepEqual(finishes.previewAttrs({ sheen: 70 }), { 'data-fx-sheen': '70' });
});
