// Covers: WS-001 (the link preview's card page, src/pages/preview/model.ts: state events, the header's title, Esc,
// clicks outside the card)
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

const { parseState, headerTitle, closesOnKey, outsideCard } = await load('../src/pages/preview/model.ts');

const event = (over = {}) => ({
  seq: 4,
  phase: 'opening',
  url: 'https://example.com/a',
  site: 'example.com',
  title: 'A page',
  loading: true,
  snapshot: 'data:image/jpeg;base64,AAAA',
  card: { x: 150, y: 56, width: 900, height: 688, header: 48 },
  canSplit: true,
  theme: 'dark',
  finish: 'glossy',
  params: { sheen: 40, bad: 'x' },
  private: true,
  ...over,
});

test('parseState keeps a well-formed state', () => {
  const s = parseState(event());
  assert.equal(s.seq, 4);
  assert.equal(s.phase, 'opening');
  assert.deepEqual(s.card, { x: 150, y: 56, width: 900, height: 688, header: 48 });
  assert.equal(s.snapshot, 'data:image/jpeg;base64,AAAA');
  assert.deepEqual(s.params, { sheen: 40 });
  assert.equal(s.canSplit, true);
  assert.equal(s.private, true);
  assert.equal(s.loading, true);
});

test('parseState refuses malformed states', () => {
  assert.equal(parseState(null), null);
  assert.equal(parseState([]), null);
  assert.equal(parseState(event({ seq: 'x' })), null);
  assert.equal(parseState(event({ phase: 'gone' })), null);
  assert.equal(parseState(event({ url: 3 })), null);
  assert.equal(parseState(event({ card: { x: 0, y: 0, width: 0, height: 10, header: 48 } })), null);
  assert.equal(parseState(event({ card: { x: 0, y: 0, width: 10, height: 10 } })), null);
  assert.equal(parseState(event({ card: { x: Infinity, y: 0, width: 10, height: 10, header: 1 } })), null);
});

test('parseState drops a snapshot that is not a picture and defaults the rest', () => {
  const s = parseState(event({ snapshot: 'javascript:alert(1)', theme: 4, finish: null, site: 1, title: null }));
  assert.equal(s.snapshot, '');
  assert.equal(s.theme, 'system');
  assert.equal(s.finish, 'matte');
  assert.equal(s.site, '');
  assert.equal(s.title, '');
  assert.equal(parseState(event({ canSplit: 'yes' })).canSplit, false);
});

test('headerTitle: title, else site, else address', () => {
  assert.equal(headerTitle({ title: ' A page ', site: 'example.com', url: 'https://example.com/' }), 'A page');
  assert.equal(headerTitle({ title: '  ', site: 'example.com', url: 'https://example.com/' }), 'example.com');
  assert.equal(headerTitle({ title: '', site: '', url: 'https://example.com/' }), 'https://example.com/');
});

test('Esc alone closes', () => {
  const k = (key, mods = {}) => ({ key, altKey: false, ctrlKey: false, metaKey: false, shiftKey: false, ...mods });
  assert.equal(closesOnKey(k('Escape')), true);
  assert.equal(closesOnKey(k('Escape', { shiftKey: true })), false);
  assert.equal(closesOnKey(k('Escape', { ctrlKey: true })), false);
  assert.equal(closesOnKey(k('Enter')), false);
});

test('outsideCard: the card itself is inside, its edges included', () => {
  const card = { x: 150, y: 56, width: 900, height: 688, header: 48 };
  assert.equal(outsideCard(card, 150, 56), false);
  assert.equal(outsideCard(card, 1049, 743), false);
  assert.equal(outsideCard(card, 1050, 100), true);
  assert.equal(outsideCard(card, 149, 100), true);
  assert.equal(outsideCard(card, 500, 744), true);
  assert.equal(outsideCard(card, 500, 10), true);
});
