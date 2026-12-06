// Covers: SHLD-007 (custom rules editor and the list of elements hidden with the element picker in
// veyra://settings/#shields): the parsers of shields.getRules / setCustomRules / validateRules / removePickerRule
// replies (docs/bridge/shields.md), which treat every reply as untrusted input.
//
// Run with `npm test`. shieldsApi.ts is transpiled with TypeScript; its bridge import is replaced by a stub.
import assert from 'node:assert/strict';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { test } from 'node:test';
import ts from 'typescript';

const dir = new URL('../node_modules/.cache/veyra-tests/', import.meta.url);
mkdirSync(dir, { recursive: true });
const src = readFileSync(new URL('../src/pages/settings/shieldsApi.ts', import.meta.url), 'utf8').replace(
  "import { api } from './api';",
  'const api = { call: async (cmd, args) => globalThis.__shieldsCall(cmd, args) };',
);
assert.ok(src.includes('globalThis.__shieldsCall'), 'the api import was replaced');
const js = ts.transpileModule(src, { compilerOptions: { target: ts.ScriptTarget.ES2022, module: ts.ModuleKind.ESNext } }).outputText;
const file = new URL('shields-api.mjs', dir);
writeFileSync(file, js);
const { parseRules, parseRuleErrors, rulesBySite, shieldsRules } = await import(file.href);

test('parseRules: a well-formed reply', () => {
  const r = parseRules({
    customRules: '||ads.example^\nexample.com##.x',
    errors: [{ line: 2, text: 'bad ##[', message: 'invalid selector' }],
    pickerRules: [{ rule: 'news.example##.popup', site: 'news.example', selector: '.popup' }],
    maxCustomBytes: 131072,
  });
  assert.equal(r.customRules, '||ads.example^\nexample.com##.x');
  assert.deepEqual(r.errors, [{ line: 2, text: 'bad ##[', message: 'invalid selector' }]);
  assert.deepEqual(r.pickerRules, [{ rule: 'news.example##.popup', site: 'news.example', selector: '.popup' }]);
  assert.equal(r.maxCustomBytes, 131072);
});

test('parseRules: malformed replies throw or are cleaned', () => {
  assert.throws(() => parseRules(null));
  assert.throws(() => parseRules({ customRules: 5 }));
  assert.throws(() => parseRules([]));
  const r = parseRules({
    customRules: '',
    errors: [{ line: 0, message: 'x' }, { line: 1.5 }, { line: 3 }, 'x', null],
    pickerRules: [
      { rule: 'a.example##.x', site: 'a.example', selector: '.x' },
      { rule: 'a.example##.x', site: 'a.example', selector: '.x' }, // duplicate
      { rule: '', site: 'a.example', selector: '.y' },
      { rule: 'b##.z', site: '', selector: '.z' },
      { rule: 'c##.z', site: 'c', selector: 7 },
      42,
    ],
    maxCustomBytes: -1,
  });
  assert.deepEqual(r.errors, [{ line: 3, text: '', message: 'not a valid rule' }]);
  assert.equal(r.pickerRules.length, 1);
  assert.equal(r.maxCustomBytes, 131072, 'default limit');
});

test('parseRules: oversized values are cut', () => {
  const r = parseRules({ customRules: 'x'.repeat(200), maxCustomBytes: 100, errors: Array.from({ length: 500 }, (_, i) => ({ line: i + 1 })) });
  assert.equal(r.customRules.length, 100);
  assert.equal(r.errors.length, 200);
  assert.deepEqual(parseRuleErrors('nope'), []);
});

test('rulesBySite groups and sorts', () => {
  const rule = (site, selector) => ({ rule: `${site}##${selector}`, site, selector });
  const g = rulesBySite([rule('b.example', '.1'), rule('a.example', '.2'), rule('b.example', '.3')]);
  assert.deepEqual(
    g.map((x) => [x.site, x.rules.map((r) => r.selector)]),
    [
      ['a.example', ['.2']],
      ['b.example', ['.1', '.3']],
    ],
  );
  assert.deepEqual(rulesBySite([]), []);
});

test('shieldsRules sends the documented commands', async () => {
  const calls = [];
  globalThis.__shieldsCall = async (cmd, args) => {
    calls.push([cmd, args]);
    if (cmd === 'shields.validateRules') return { errors: [{ line: 1, text: 'x', message: 'm' }] };
    return { customRules: 'r', errors: [], pickerRules: [], maxCustomBytes: 10 };
  };
  assert.equal((await shieldsRules.get()).customRules, 'r');
  await shieldsRules.set('abc');
  assert.deepEqual(await shieldsRules.validate('x'), [{ line: 1, text: 'x', message: 'm' }]);
  await shieldsRules.removePicked('a.example##.x');
  assert.deepEqual(calls, [
    ['shields.getRules', undefined],
    ['shields.setCustomRules', { text: 'abc' }],
    ['shields.validateRules', { text: 'x' }],
    ['shields.removePickerRule', { rule: 'a.example##.x' }],
  ]);
  globalThis.__shieldsCall = async () => ({ errors: 'bad' });
  assert.deepEqual(await shieldsRules.validate('x'), [], 'malformed validate reply');
});
