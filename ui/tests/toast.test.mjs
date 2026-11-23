// Covers: UI-031 (the toast queue in src/lib/toast.ts: auto-dismiss, durations, pause on hover/focus/hidden,
// stacking limit, replacing by key, the single action button)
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

const { createToasts, durationFor, MAX_TOASTS } = await load('../src/lib/toast.ts');

/** A manual clock: timers fire only when advance() passes their due time. */
function fakeClock() {
  let now = 0;
  let next = 1;
  const timers = new Map();
  return {
    set(fn, ms) {
      const id = next++;
      timers.set(id, { fn, at: now + ms });
      return id;
    },
    clear(id) {
      timers.delete(id);
    },
    now: () => now,
    advance(ms) {
      const end = now + ms;
      for (;;) {
        const due = [...timers.entries()].filter(([, t]) => t.at <= end).sort((a, b) => a[1].at - b[1].at)[0];
        if (!due) break;
        timers.delete(due[0]);
        now = due[1].at;
        due[1].fn();
      }
      now = end;
    },
    pending: () => timers.size,
  };
}

const texts = (q) => q.list.map((t) => t.text);

test('durations: 4 s plain, 8 s for errors and Undo, longer for long texts, capped', () => {
  assert.equal(durationFor('Saved'), 4000);
  assert.equal(durationFor('Could not save', 'error'), 8000);
  assert.equal(durationFor('Deleted 3 items', 'info', true), 8000);
  assert.equal(durationFor('x'.repeat(100)), 4000 + 40 * 50);
  assert.equal(durationFor('x'.repeat(10000), 'error'), 15000);
});

test('a toast goes away by itself after its duration', () => {
  const clock = fakeClock();
  const q = createToasts(clock);
  q.show('Link copied');
  clock.advance(3999);
  assert.deepEqual(texts(q), ['Link copied']);
  clock.advance(1);
  assert.deepEqual(texts(q), []);
  assert.equal(clock.pending(), 0);
});

test('subscribers get the list at once and on every change', () => {
  const clock = fakeClock();
  const q = createToasts(clock);
  const seen = [];
  const off = q.subscribe((list) => seen.push(list.map((t) => t.text)));
  q.show('A');
  q.show('B', { duration: 100 });
  clock.advance(100);
  off();
  q.show('C');
  assert.deepEqual(seen, [[], ['A'], ['A', 'B'], ['A']]);
});

test('hover, focus and a hidden document stop the timers; the time left is kept', () => {
  const clock = fakeClock();
  const q = createToasts(clock);
  q.show('Saved'); // 4000 ms
  clock.advance(3000);
  q.hold('hover');
  clock.advance(60_000);
  assert.deepEqual(texts(q), ['Saved']);
  q.hold('focus');
  q.release('hover');
  clock.advance(60_000);
  assert.deepEqual(texts(q), ['Saved'], 'still held by focus');
  q.release('focus');
  clock.advance(999);
  assert.deepEqual(texts(q), ['Saved']);
  clock.advance(1);
  assert.deepEqual(texts(q), []);
});

test('a toast shown while held waits; releasing an unknown reason does nothing', () => {
  const clock = fakeClock();
  const q = createToasts(clock);
  q.hold('hidden');
  q.show('Background');
  clock.advance(10_000);
  assert.deepEqual(texts(q), ['Background']);
  q.release('hover');
  clock.advance(10_000);
  assert.deepEqual(texts(q), ['Background']);
  q.release('hidden');
  clock.advance(4000);
  assert.deepEqual(texts(q), []);
});

test(`at most ${MAX_TOASTS} toasts: the oldest gives way`, () => {
  const clock = fakeClock();
  const q = createToasts(clock);
  for (const t of ['1', '2', '3', '4', '5']) q.show(t);
  assert.deepEqual(texts(q), ['3', '4', '5']);
  assert.equal(clock.pending(), MAX_TOASTS, 'no timers left behind for dropped toasts');
});

test('the same text (or key) replaces the shown toast and restarts its time', () => {
  const clock = fakeClock();
  const q = createToasts(clock);
  const first = q.show('Link copied');
  clock.advance(3000);
  const second = q.show('Link copied');
  assert.notEqual(first, second);
  assert.equal(q.has(first), false);
  clock.advance(3000);
  assert.deepEqual(texts(q), ['Link copied']);
  q.show('Saving…', { key: 'save' });
  q.show('Saved', { key: 'save' });
  assert.deepEqual(texts(q), ['Link copied', 'Saved']);
});

test('the action runs once and dismisses the toast', () => {
  const clock = fakeClock();
  const q = createToasts(clock);
  let runs = 0;
  const id = q.show('Deleted 2 items', { action: { label: 'Undo', run: () => runs++ } });
  assert.equal(q.list[0].duration, 8000);
  assert.equal(q.act(id), true);
  assert.equal(runs, 1);
  assert.deepEqual(texts(q), []);
  assert.equal(q.act(id), false, 'gone: Ctrl+Z after it expired does nothing');
  assert.equal(runs, 1);
  assert.equal(clock.pending(), 0);
});

test('dismiss removes one toast and leaves the others running', () => {
  const clock = fakeClock();
  const q = createToasts(clock);
  const a = q.show('A');
  q.show('B', { kind: 'error' });
  q.dismiss(a);
  q.dismiss(a);
  assert.deepEqual(texts(q), ['B']);
  assert.equal(q.list[0].kind, 'error');
  clock.advance(8000);
  assert.deepEqual(texts(q), []);
});
