// Covers: UI-052 (submenus open on hover: open delay, safe triangle, keys and clicks, placement and flipping)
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
const S = await load('../src/lib/submenu.ts');

/** A clock the test moves by hand. */
function fakeTimers() {
  let now = 0;
  let seq = 0;
  const due = new Map();
  return {
    set: (fn, ms) => (due.set(++seq, { at: now + ms, fn }), seq),
    clear: (id) => due.delete(id),
    advance(ms) {
      const end = now + ms;
      for (;;) {
        const next = [...due.entries()].filter(([, t]) => t.at <= end).sort((a, b) => a[1].at - b[1].at)[0];
        if (!next) break;
        due.delete(next[0]);
        now = next[1].at;
        next[1].fn();
      }
      now = end;
    },
    get count() {
      return due.size;
    },
  };
}

// A menu: items 30 px tall from y = 10, x 10..240; item 2 and item 4 have flyouts; the flyout sits to the right
// (x 240..440) level with its item.
const ITEM = (i) => ({ left: 10, right: 240, top: 10 + i * 30, bottom: 40 + i * 30 });
const SUBS = new Set([2, 4]);
function menu(opts = {}) {
  const timers = fakeTimers();
  const log = [];
  const intent = new S.SubmenuIntent({
    onOpen: (i, by) => log.push(`open ${i} ${by}`),
    onClose: () => log.push('close'),
    subRect: () => (intent.open >= 0 ? { left: 240, right: 440, top: ITEM(intent.open).top - 5, bottom: ITEM(intent.open).top + 120 } : null),
    timers,
    ...opts,
  });
  const at = (i, x = 120, dy = 15) => intent.pointer(i, SUBS.has(i), { x, y: ITEM(i).top + dy });
  return { intent, timers, log, at };
}

test('hover: a flyout opens only after the pointer rests on its item (about 180 ms)', () => {
  const { intent, timers, log, at } = menu();
  assert.equal(S.OPEN_DELAY_MS >= 150 && S.OPEN_DELAY_MS <= 200, true);
  at(2);
  timers.advance(100);
  at(2, 130); // moving on the same item keeps the timer
  timers.advance(79);
  assert.deepEqual(log, []);
  timers.advance(1);
  assert.deepEqual(log, ['open 2 hover']);
  assert.equal(intent.open, 2);
});

test('passing over an item on the way to another opens nothing', () => {
  const { intent, timers, log, at } = menu();
  at(1);
  at(2);
  timers.advance(100);
  at(3);
  timers.advance(500);
  assert.deepEqual(log, []);
  assert.equal(intent.open, -1);
  assert.equal(intent.pending, false);
});

test('resting on another item closes the flyout; one with its own flyout opens it', () => {
  const { intent, timers, log, at } = menu();
  at(2);
  timers.advance(200);
  // Straight down (not towards the flyout): item 3 takes over at once.
  at(3, 60);
  assert.deepEqual(log, ['open 2 hover', 'close']);
  at(4, 60);
  timers.advance(200);
  assert.deepEqual(log, ['open 2 hover', 'close', 'open 4 hover']);
  assert.equal(intent.open, 4);
});

test('safe triangle: crossing other items diagonally towards the flyout keeps it; resting there hands over', () => {
  const { intent, timers, log, at } = menu();
  at(2, 200, 25); // near the bottom right of item 2
  timers.advance(200);
  assert.equal(intent.open, 2);
  // Diagonally down-right across item 3, towards the flyout (x 240, y 65..185).
  at(3, 215, 5);
  at(3, 228, 12);
  timers.advance(S.GRACE_MS - 10);
  assert.equal(intent.open, 2, 'still open while on the way');
  intent.enterSub();
  timers.advance(1000);
  assert.equal(intent.open, 2, 'reached it: stays open');
  assert.deepEqual(log, ['open 2 hover']);
  // Back in the menu, resting inside the triangle on item 3: after the grace time item 3 takes over.
  at(2, 200, 25);
  at(3, 215, 5);
  timers.advance(S.GRACE_MS + 1);
  assert.equal(intent.open, -1);
  assert.deepEqual(log, ['open 2 hover', 'close']);
});

test('safe triangle: leaving it (moving away from the flyout) switches at once', () => {
  const { intent, timers, log, at } = menu();
  at(2, 200, 25);
  timers.advance(200);
  at(3, 215, 5); // in the triangle
  assert.equal(intent.open, 2);
  at(3, 120, 15); // back to the left: not heading for the flyout
  assert.equal(intent.open, -1);
  assert.deepEqual(log, ['open 2 hover', 'close']);
});

test('leaving the menu keeps an open flyout and cancels a pending one', () => {
  const { intent, timers, log, at } = menu();
  at(2);
  timers.advance(200);
  intent.leave();
  timers.advance(1000);
  assert.equal(intent.open, 2);
  intent.close();
  at(4);
  timers.advance(100);
  intent.leave();
  timers.advance(1000);
  assert.equal(intent.open, -1);
  assert.deepEqual(log, ['open 2 hover', 'close']);
});

test('click and keys open at once; close() closes; the open item hovered again stays open', () => {
  const { intent, timers, log, at } = menu();
  intent.openNow(4, 'click');
  assert.equal(intent.open, 4);
  at(4);
  timers.advance(1000);
  assert.equal(intent.open, 4);
  intent.openNow(4, 'key');
  intent.close();
  intent.close();
  intent.openNow(2, 'key');
  assert.deepEqual(log, ['open 4 click', 'open 4 key', 'close', 'open 2 key']);
  intent.dispose();
  assert.equal(timers.count, 0);
});

test('inTriangle and aiming', () => {
  const a = { x: 0, y: 0 }, b = { x: 10, y: -10 }, c = { x: 10, y: 10 };
  assert.ok(S.inTriangle({ x: 5, y: 0 }, a, b, c));
  assert.ok(S.inTriangle({ x: 10, y: 10 }, a, b, c), 'edges count');
  assert.ok(!S.inTriangle({ x: 5, y: 8 }, a, b, c));
  const sub = { left: 100, right: 300, top: 50, bottom: 150 };
  assert.ok(S.aiming({ x: 80, y: 60 }, { x: 90, y: 80 }, sub), 'down-right towards a flyout on the right');
  assert.ok(!S.aiming({ x: 80, y: 60 }, { x: 60, y: 70 }, sub), 'away from it');
  assert.ok(S.aiming({ x: 320, y: 60 }, { x: 310, y: 100 }, sub), 'a flyout on the left');
  assert.ok(!S.aiming({ x: 200, y: 20 }, { x: 200, y: 40 }, sub), 'above an overlapping flyout: no triangle');
});

test('placement: right, else left, level with the item; inside the view', () => {
  const view = { width: 1000, height: 600 };
  const size = { width: 200, height: 160 };
  const item = { left: 10, right: 240, top: 100, bottom: 130 };
  const menuRect = { left: 6, right: 244, top: 20, bottom: 400 };
  let p = S.placeFlyout(item, menuRect, size, view);
  assert.equal(p.side, 'right');
  assert.equal(p.x, 241);
  assert.equal(p.y, 95, 'its first item level with the item (padding and border)');
  assert.equal(p.maxWidth, undefined);
  // No room on the right: the left.
  p = S.placeFlyout({ ...item, left: 760, right: 990 }, { left: 756, right: 994, top: 20, bottom: 400 }, size, view);
  assert.equal(p.side, 'left');
  assert.equal(p.x, 756 + 3 - 200);
  // Near the bottom: moved up to stay inside; taller than the view: from the top margin, scrolling.
  p = S.placeFlyout({ ...item, top: 540, bottom: 570 }, menuRect, size, view);
  assert.equal(p.y, 600 - 4 - 160);
  p = S.placeFlyout(item, menuRect, { width: 200, height: 900 }, view);
  assert.equal(p.y, 4);
  assert.equal(p.maxHeight, 592);
});

test('placement in a narrow sidebar: under its item, flush right, the start of the rows left in sight', () => {
  const view = { width: 264, height: 700 };
  const menuRect = { left: 24, right: 260, top: 160, bottom: 560 };
  const item = { left: 28, right: 256, top: 460, bottom: 490 };
  let p = S.placeFlyout(item, menuRect, { width: 226, height: 120 }, view);
  assert.equal(p.side, 'over');
  assert.equal(p.maxWidth, 264 - 4 - (24 + 56), 'the menu\'s icons and first letters stay in sight');
  assert.equal(p.x, 264 - 4 - 180);
  assert.equal(p.y, 488, 'right under its item (the item stays readable)');
  // A narrow flyout keeps its width, still flush right.
  p = S.placeFlyout(item, menuRect, { width: 150, height: 120 }, view);
  assert.equal(p.x, 264 - 4 - 150);
  // No room under the item: above it; no room either way: inside the view.
  p = S.placeFlyout({ ...item, top: 620, bottom: 650 }, menuRect, { width: 180, height: 120 }, view);
  assert.equal(p.y, 622 - 120);
  p = S.placeFlyout({ ...item, top: 100, bottom: 130 }, menuRect, { width: 180, height: 640 }, view);
  assert.equal(p.y, 700 - 4 - 640);
  // The narrowest sidebar (200): never narrower than 160.
  p = S.placeFlyout(item, { ...menuRect, left: 4, right: 196 }, { width: 226, height: 100 }, { width: 200, height: 700 });
  assert.equal(p.maxWidth, 160);
  assert.equal(p.x, 200 - 4 - 160);
});
