// Covers: MEM-008 (live usage meters: reply validation, number formatting, sparkline history and points, the sampler
// asking only while the page is visible), NTP-004 (the new tab's reading list and meters widget switches).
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

const m = await load('../src/components/meters/meters.ts');

test('parseReading validates and clamps', () => {
  assert.equal(m.parseReading(null), null);
  assert.equal(m.parseReading({ cpu: 3 }), null);
  const r = m.parseReading({ hasRates: true, cpu: 140, mem: 5e8, down: -4, up: 'x', processes: 9.6, totalMem: 34359738368, cores: 16 });
  assert.deepEqual(r, { hasRates: true, cpu: 100, mem: 5e8, down: 0, up: 0, processes: 10, totalMem: 34359738368, cores: 16 });
  assert.equal(m.parseReading({ mem: 1, hasRates: 'yes' }).hasRates, false);
});

test('formatting', () => {
  assert.equal(m.formatBytes(0), '0 B');
  assert.equal(m.formatBytes(999), '999 B');
  assert.equal(m.formatBytes(1536), '1.5 KB');
  assert.equal(m.formatBytes(734003200), '700 MB');
  assert.equal(m.formatBytes(12.5 * 1024 ** 2), '12.5 MB');
  assert.equal(m.formatBytes(2 * 1024 ** 3), '2 GB');
  assert.equal(m.formatRate(500), '0 KB/s');
  assert.equal(m.formatRate(2.25 * 1024 * 1024), '2.25 MB/s');
  assert.equal(m.formatPercent(0.01), '0%');
  assert.equal(m.formatPercent(3.24), '3.2%');
  assert.equal(m.formatPercent(37.5), '38%');
  assert.equal(m.ofTotal(0), '');
  assert.equal(m.ofTotal(34359738368), 'of 32 GB');
  assert.equal(m.ofTotal(17_000_000_000), 'of 16 GB');
  assert.equal(m.ofTotal(2 * 1024 ** 3 + 300 * 1024 ** 2), 'of 2.3 GB');
});

test('history keeps the last minute', () => {
  let h = [];
  for (let i = 0; i < 75; i++) h = m.pushValue(h, i);
  assert.equal(h.length, m.HISTORY);
  assert.equal(h[0], 15);
  assert.equal(h.at(-1), 74);
});

test('sparkline points: newest at the right edge, scaled to the max', () => {
  assert.equal(m.sparkPoints([5], 120, 24), '');
  const pts = m.sparkPoints([0, 10], 118, 24).split(' ').map((p) => p.split(',').map(Number));
  assert.deepEqual(pts.at(-1), [118, 1]); // the maximum touches the top (1 px inset)
  assert.deepEqual(pts[0], [116, 23]); // zero sits on the bottom
  // A fixed scale: 5 of 10 is half way.
  const half = m.sparkPoints([0, 5], 118, 24, 10).split(' ')[1].split(',').map(Number);
  assert.equal(half[1], 12);
  // All zero stays flat at the bottom (no division by zero).
  assert.ok(m.sparkPoints([0, 0, 0], 118, 24).split(' ').every((p) => p.endsWith(',23.0')));
});

test('the sampler asks only while visible', async () => {
  const listeners = new Map();
  globalThis.document = {
    visibilityState: 'visible',
    addEventListener: (n, f) => listeners.set(n, f),
    removeEventListener: (n) => listeners.delete(n),
  };
  const wait = (ms) => new Promise((r) => setTimeout(r, ms));
  const waitFor = async (fn) => {
    for (let i = 0; i < 400 && !fn(); i++) await wait(5);
    return fn();
  };
  let calls = 0;
  const seen = [];
  const stop = m.startSampler(
    async () => (++calls, { mem: calls, hasRates: calls > 1 }),
    (r) => seen.push(r.mem),
    5,
  );
  try {
    assert.ok(await waitFor(() => calls >= 3), `calls ${calls}`);
    document.visibilityState = 'hidden';
    await wait(50);
    const hiddenCalls = calls;
    await wait(60);
    assert.equal(calls, hiddenCalls, 'no sampling while hidden');
    document.visibilityState = 'visible';
    listeners.get('visibilitychange')();
    assert.ok(await waitFor(() => calls > hiddenCalls + 1), 'sampling again once visible');
  } finally {
    stop();
  }
  const stopped = calls;
  await wait(40);
  assert.equal(calls, stopped);
  assert.equal(listeners.size, 0);
  assert.deepEqual(seen.slice(0, 3), [1, 2, 3]);
  delete globalThis.document;
});

test('new tab widgets: reading list on, meters off by default', async () => {
  const c = await load('../src/pages/newtab/config.ts');
  assert.equal(c.defaultConfig().widgets.readingList, true);
  assert.equal(c.defaultConfig().widgets.meters, false);
});
