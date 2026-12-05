// Covers: NTP-003 (live backgrounds): the page's checks of the browser's catalog and download states
// (newtab.liveList replies and newtab.live events) in src/pages/newtab/live/parse.ts: only veyra://livebg/ file URLs
// of the right kind reach the DOM, malformed items are dropped, sizes and progress stay in range.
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

const { formatBytes, isBusy, liveUrl, parseLiveItem, parseLiveList, progressOf } = await load(
  '../src/pages/newtab/live/parse.ts',
);

const item = (over = {}) => ({
  id: 'rainy-window',
  name: 'Rainy window',
  category: 'rain',
  bytes: 1000,
  width: 2560,
  height: 1440,
  tone: 'dark',
  poster: 'veyra://livebg/rainy-window-v1.webp',
  posterState: 'ready',
  video: 'veyra://livebg/rainy-window-v1.webm',
  state: 'ready',
  received: 1000,
  error: '',
  ...over,
});

test('a well-formed item round-trips', () => {
  assert.deepEqual(parseLiveItem(item()), item());
});

test('items without a valid id are dropped', () => {
  for (const id of [undefined, 3, '', 'Rain', '-rain', 'a b', 'x'.repeat(33), '../x']) {
    assert.equal(parseLiveItem(item({ id })), null, String(id));
  }
  for (const raw of [null, 'x', 42, []]) assert.equal(parseLiveItem(raw), null);
});

test('only veyra://livebg/ URLs of the right kind reach the page', () => {
  assert.equal(liveUrl('veyra://livebg/a-1.webm', 'webm'), 'veyra://livebg/a-1.webm');
  assert.equal(liveUrl('veyra://livebg/a-1.webp', 'webp'), 'veyra://livebg/a-1.webp');
  for (const bad of [
    'veyra://livebg/a-1.webp', // wrong kind for a video
    'https://example.com/a.webm',
    'veyra://livebg/../a.webm',
    'veyra://livebg/A.webm',
    'veyra://livebg/a.webm?x=1',
    'javascript:alert(1)//.webm',
    'veyra://newtab/a.webm',
    42,
    null,
  ]) {
    assert.equal(liveUrl(bad, 'webm'), null, String(bad));
  }
  const c = parseLiveItem(item({ poster: 'https://evil.example/p.webp', video: 'veyra://livebg/x.webp' }));
  assert.equal(c.poster, null);
  assert.equal(c.video, null);
});

test('states, numbers and texts are kept in range', () => {
  const c = parseLiveItem(
    item({ state: 'exploded', posterState: 7, bytes: -1, width: 99999, received: 5000, tone: 'adaptive', name: 'n'.repeat(80) }),
  );
  assert.equal(c.state, 'none');
  assert.equal(c.posterState, 'none');
  assert.equal(c.bytes, 0);
  assert.equal(c.width, 0);
  assert.equal(c.received, 0, 'received never exceeds the size');
  assert.equal(c.tone, 'dark');
  assert.equal(c.name.length, 40);
  assert.equal(parseLiveItem(item({ received: 5000 })).received, 1000);
  assert.equal(parseLiveItem(item({ name: '' })).name, 'rainy-window', 'a missing name shows the id');
  assert.equal(parseLiveItem(item({ tone: 'light' })).tone, 'light');
});

test('lists: malformed and repeated items dropped, at most 64', () => {
  assert.equal(parseLiveList(null), null);
  assert.equal(parseLiveList({ items: 'x' }), null);
  const list = parseLiveList({ available: true, items: [item(), item(), { id: 'Bad' }, item({ id: 'snow' })] });
  assert.equal(list.available, true);
  assert.deepEqual(
    list.items.map((x) => x.id),
    ['rainy-window', 'snow'],
  );
  assert.equal(parseLiveList({ items: [] }).available, false, 'available only when the browser says so');
  const many = Array.from({ length: 80 }, (_, i) => item({ id: `clip-${i}` }));
  assert.equal(parseLiveList({ available: true, items: many }).items.length, 64);
});

test('progress, busy states and sizes', () => {
  assert.equal(progressOf(parseLiveItem(item({ state: 'downloading', received: 250 }))), 0.25);
  assert.equal(progressOf(parseLiveItem(item({ bytes: 0, received: 0 }))), 0);
  for (const s of ['queued', 'downloading', 'verifying']) assert.equal(isBusy(parseLiveItem(item({ state: s }))), true, s);
  for (const s of ['none', 'ready', 'failed']) assert.equal(isBusy(parseLiveItem(item({ state: s }))), false, s);
  assert.equal(formatBytes(18 * 1024 * 1024), '18 MB');
  assert.equal(formatBytes(1.5 * 1024 * 1024), '1.5 MB');
  assert.equal(formatBytes(940 * 1024), '940 KB');
  assert.equal(formatBytes(10), '1 KB');
});
