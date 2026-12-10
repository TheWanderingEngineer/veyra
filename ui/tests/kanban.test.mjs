// Covers: WRK-002 (veyra://kanban/): the board schema and its validation (bad data never crashes and nothing valid
// is lost), every board edit (cards, columns, labels, archive), drag and drop slot math (with a filter on), search,
// due dates, the undo stack (lib/undo.ts) and the color tones (lib/tones.ts).
//
// Run with `npm test` (TypeScript transpiled in memory, tests/vault-load.mjs).
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { load } from './vault-load.mjs';

const B = {
  ...(await load('../src/pages/kanban/board.ts')),
  ...(await load('../src/pages/kanban/ops.ts')),
  ...(await load('../src/pages/kanban/schema.ts')),
  ...(await load('../src/pages/kanban/checks.ts')),
};
const U = await load('../src/lib/undo.ts');
const T = await load('../src/lib/tones.ts');

const ids = (b) => b.columns.map((c) => c.cards.map((id) => b.cards[id].title));

function sample() {
  let b = B.newBoard();
  const [todo, doing] = b.columns.map((c) => c.id);
  for (const t of ['a', 'b', 'c']) [b] = B.addCard(b, todo, t);
  [b] = B.addCard(b, doing, 'x');
  return b;
}

test('a new board has To do / Doing / Done and validates to itself', () => {
  const b = B.newBoard();
  assert.deepEqual(
    b.columns.map((c) => c.title),
    ['To do', 'Doing', 'Done'],
  );
  assert.equal(b.v, 2);
  assert.deepEqual(B.parseBoard(JSON.parse(JSON.stringify(b))), b);
  assert.equal(B.isEmptyData({}), true);
  assert.equal(B.parseBoard({}).columns.length, 3);
});

test('parseBoard never throws and keeps what is valid', () => {
  for (const bad of [null, 1, 'x', [], { columns: 'no' }, { columns: [null, 1, { id: 'BAD!' }] }, { columns: [], cards: [] }]) {
    const b = B.parseBoard(bad);
    assert.ok(Array.isArray(b.columns));
    assert.equal(typeof b.cards, 'object');
  }
  const raw = {
    v: 1,
    columns: [
      { id: 'c1', title: 'One', color: 'pink', wip: 3, cards: ['k1', 'k2', 'k1', 'nope', 5] },
      { id: 'c1', title: 'dup' },
      { id: 'c2', title: 'Two', color: 'javascript:x', wip: -4, cards: ['k2', 'k3'] },
    ],
    cards: {
      k1: { title: 'first', color: '#AABBCC', labels: ['l1', 'gone'], due: '2026-12-01', prio: 3, checks: [{ id: 'x1', text: 't', done: true }, { id: '!' }] },
      k2: { title: 'second', due: 'tomorrow', prio: 9 },
      k3: { title: 'third' },
      k4: { title: 'orphan' },
      'BAD ID': { title: 'skip' },
      k5: 'not an object',
    },
    labels: [{ id: 'l1', name: 'Bug', color: 'nope' }, { id: 'l1', name: 'dup' }, 'x'],
    archive: ['k3', 'zz'],
  };
  const b = B.parseBoard(raw);
  assert.deepEqual(
    b.columns.map((c) => [c.id, c.cards, c.color, c.wip]),
    [
      ['c1', ['k1', 'k2'], 'pink', 3],
      ['c2', ['k3'], '', 0],
    ],
  );
  assert.deepEqual(b.archive, ['k4'], 'k3 is already in a column; an orphan card goes to the archive');
  assert.equal(b.cards.k1.color, '#aabbcc');
  assert.deepEqual(b.cards.k1.labels, ['l1']);
  assert.equal(b.cards.k1.due, '2026-12-01');
  assert.equal(b.cards.k1.checks.length, 1);
  assert.equal(b.cards.k2.due, '');
  assert.equal(b.cards.k2.prio, 0);
  assert.equal(b.cards['BAD ID'], undefined);
  assert.deepEqual(b.labels, [{ id: 'l1', name: 'Bug', color: 'grey' }]);
  // Long text is cut, never rejected.
  const long = B.parseBoard({ columns: [{ id: 'c', title: 'x'.repeat(9999), cards: ['k'] }], cards: { k: { title: 'y'.repeat(9999), desc: 'z'.repeat(99999) } } });
  assert.equal(long.columns[0].title.length, B.LIMITS.title);
  assert.equal(long.cards.k.desc.length, B.LIMITS.desc);
});

test('cards: add, update, move within and across columns', () => {
  let b = sample();
  const [todo, doing, done] = b.columns.map((c) => c.id);
  assert.deepEqual(ids(b), [['a', 'b', 'c'], ['x'], []]);
  assert.equal(B.addCard(b, todo, '   ')[0], b, 'an empty title adds nothing');
  const a = b.columns[0].cards[0];
  b = B.moveCard(b, a, todo, 2);
  assert.deepEqual(ids(b)[0], ['b', 'c', 'a']);
  b = B.moveCard(b, a, doing, 0);
  assert.deepEqual(ids(b), [['b', 'c'], ['a', 'x'], []]);
  b = B.moveCard(b, a, done, 99);
  assert.deepEqual(ids(b), [['b', 'c'], ['x'], ['a']]);
  const same = B.moveCard(b, a, done, 0);
  assert.equal(same, b, 'a move to the same place returns the same board');
  b = B.updateCard(b, a, { title: 'A', prio: 2, color: 'yellow' });
  assert.equal(b.cards[a].title, 'A');
  assert.equal(B.locate(b, a).col, 2);
  const [withTop] = B.addCard(b, todo, 'top', 0);
  assert.deepEqual(ids(withTop)[0], ['top', 'b', 'c']);
});

test('edits share untouched parts (cheap undo steps)', () => {
  const b = sample();
  const id = b.columns[0].cards[0];
  const next = B.updateCard(b, id, { title: 'new' });
  assert.equal(next.columns, b.columns);
  assert.equal(next.cards[b.columns[1].cards[0]], b.cards[b.columns[1].cards[0]]);
  const moved = B.moveCard(b, id, b.columns[1].id, 0);
  assert.equal(moved.columns[2], b.columns[2]);
  assert.equal(moved.cards, b.cards);
});

test('columns: add, rename, color, limit, reorder, delete to the archive', () => {
  let b = sample();
  let id;
  [b, id] = B.addColumn(b, 'Review', 1);
  assert.deepEqual(
    b.columns.map((c) => c.title),
    ['To do', 'Review', 'Doing', 'Done'],
  );
  b = B.setColumn(b, id, { title: 'QA', color: 'teal', wip: 2, collapsed: true });
  assert.deepEqual([b.columns[1].title, b.columns[1].color, b.columns[1].wip, b.columns[1].collapsed], ['QA', 'teal', 2, true]);
  b = B.moveColumn(b, id, 3);
  assert.deepEqual(
    b.columns.map((c) => c.title),
    ['To do', 'Doing', 'Done', 'QA'],
  );
  const todo = b.columns[0];
  b = B.deleteColumn(b, todo.id);
  assert.equal(b.columns.length, 3);
  assert.deepEqual(
    b.archive.map((k) => b.cards[k].title),
    ['c', 'b', 'a'],
  );
  assert.equal(b.cards[b.archive[0]].col, todo.id);
  // Restoring when the old column is gone: the first column (restoring in list order rebuilds the old order).
  b = B.restoreCard(b, b.archive[0]);
  assert.deepEqual(ids(b)[0], ['c', 'x']);
});

test('archive, restore and delete for good', () => {
  let b = sample();
  const [a, bb] = b.columns[0].cards;
  b = B.archiveCard(b, bb);
  b = B.archiveCard(b, a);
  assert.deepEqual(ids(b)[0], ['c']);
  assert.deepEqual(b.archive, [a, bb], 'newest first');
  b = B.restoreCard(b, bb);
  assert.deepEqual(ids(b)[0], ['b', 'c'], 'back on top of the column it came from');
  assert.equal(b.cards[bb].col, undefined);
  assert.equal(B.deleteCard(b, bb), b, 'only archived cards can be deleted');
  b = B.deleteCard(b, a);
  assert.equal(b.cards[a], undefined);
  assert.deepEqual(b.archive, []);
  assert.deepEqual(B.parseBoard(JSON.parse(JSON.stringify(b))), b);
});

test('labels: add (no duplicates by name), remove from every card', () => {
  let b = sample();
  let l;
  [b, l] = B.addLabel(b, 'Bug', 'pink');
  const [, again] = B.addLabel(b, ' bug ', 'blue');
  assert.equal(again, l);
  const k = b.columns[0].cards[0];
  b = B.updateCard(b, k, { labels: [l] });
  b = B.removeLabel(b, l);
  assert.deepEqual(b.cards[k].labels, []);
  assert.deepEqual(b.labels, []);
});

test('drop slot math: midpoints, columns and filtered lists', () => {
  assert.equal(B.dropIndex([], 50), 0);
  assert.equal(B.dropIndex([10, 30, 50], 5), 0);
  assert.equal(B.dropIndex([10, 30, 50], 31), 2);
  assert.equal(B.dropIndex([10, 30, 50], 99), 3);
  const spans = [
    [0, 100],
    [120, 220],
    [240, 340],
  ];
  assert.equal(B.columnAt(spans, 50), 0);
  assert.equal(B.columnAt(spans, 110), 0);
  assert.equal(B.columnAt(spans, 116), 1);
  assert.equal(B.columnAt(spans, 999), 2);
  assert.equal(B.columnAt([], 5), -1);
  // list a b c d e, the filter shows b d, dragging x from elsewhere.
  const list = ['a', 'b', 'c', 'd', 'e'];
  assert.equal(B.fullIndex(list, ['b', 'd'], 0, 'x'), 1, 'before b');
  assert.equal(B.fullIndex(list, ['b', 'd'], 1, 'x'), 3, 'before d');
  assert.equal(B.fullIndex(list, ['b', 'd'], 2, 'x'), 4, 'after d');
  assert.equal(B.fullIndex(list, [], 0, 'x'), 5, 'nothing shown: the end');
  // Dragging b itself within its column.
  assert.equal(B.fullIndex(list, list, 3, 'b'), 3);
  assert.equal(B.fullIndex(list, ['b', 'd'], 1, 'b'), 3, 'after d, b taken out');
});

test('search matches title, description, checklist, label names and priority words', () => {
  let b = sample();
  let l;
  [b, l] = B.addLabel(b, 'Backend', 'blue');
  const [a, bb, c] = b.columns[0].cards;
  b = B.updateCard(b, a, { desc: 'Fix the LOGIN page' });
  b = B.updateCard(b, bb, { labels: [l], prio: 4 });
  b = B.updateCard(b, c, { checks: [{ id: 'q', text: 'write tests', done: false }] });
  const hits = (q) => Object.values(b.cards).filter(B.matcher(b, q)).map((x) => x.title).sort();
  assert.equal(B.matcher(b, '  '), null);
  assert.deepEqual(hits('login'), ['a']);
  assert.deepEqual(hits('backend'), ['b']);
  assert.deepEqual(hits('urgent'), ['b']);
  assert.deepEqual(hits('tests'), ['c']);
  assert.deepEqual(hits('fix page'), ['a']);
  assert.deepEqual(hits('fix tests'), []);
});

test('due dates: overdue, today, soon', () => {
  const now = new Date(2026, 11, 8, 15, 0);
  assert.equal(B.dueState('2026-12-07', now), 'overdue');
  assert.equal(B.dueState('2026-12-08', now), 'today');
  assert.equal(B.dueState('2026-12-10', now), 'soon');
  assert.equal(B.dueState('2026-12-20', now), '');
  assert.equal(B.dueState('', now), '');
  assert.equal(B.dueState('12/08/2026', now), '');
  assert.match(B.dueLabel('2027-01-02', now), /2027/);
  assert.doesNotMatch(B.dueLabel('2026-12-24', now), /2026/);
  assert.deepEqual(B.progress({ checks: [{ done: true }, { done: false }] }), { done: 1, total: 2 });
});

test('a board of 400 cards: edits stay fast and validate', () => {
  let b = B.newBoard();
  const col = b.columns[0].id;
  for (let i = 0; i < 400; i++) [b] = B.addCard(b, col, `card ${i}`);
  const t0 = performance.now();
  for (let i = 0; i < 200; i++) b = B.moveCard(b, b.columns[0].cards[0], b.columns[1 + (i % 2)].id, 0);
  assert.ok(performance.now() - t0 < 500);
  assert.equal(Object.keys(b.cards).length, 400);
  assert.deepEqual(B.parseBoard(JSON.parse(JSON.stringify(b))), b);
});

test('undo stack: steps, redo, merged typing, limit', () => {
  let t = 0;
  const u = U.undoStack(3, 1000, () => t);
  assert.equal(u.canUndo, false);
  assert.equal(u.undo('x'), null);
  u.record('a');
  u.record('b');
  assert.equal(u.undo('c'), 'b');
  assert.equal(u.redo('b'), 'c');
  assert.equal(u.undo('c'), 'b');
  assert.equal(u.undo('b'), 'a');
  assert.equal(u.canUndo, false);
  assert.equal(u.canRedo, true);
  u.record('a');
  assert.equal(u.canRedo, false, 'a new edit drops the redo steps');
  u.clear();
  // Typing into one field within the merge window: one step.
  u.record('v0', 'title');
  t = 500;
  u.record('v1', 'title');
  t = 900;
  u.record('v2', 'title');
  assert.equal(u.undo('v3'), 'v0');
  assert.equal(u.canUndo, false);
  t = 5000;
  u.record('w0', 'title');
  t = 7000;
  u.record('w1', 'title');
  assert.equal(u.undo('w2'), 'w1', 'a pause starts a new step');
  // Limit.
  u.clear();
  for (const s of ['1', '2', '3', '4', '5']) u.record(s);
  assert.equal(u.undo('6'), '5');
  assert.equal(u.undo('5'), '4');
  assert.equal(u.undo('4'), '3');
  assert.equal(u.undo('3'), null);
});

test('undo keys: Ctrl+Z / Ctrl+Shift+Z / Ctrl+Y, Cmd on the Mac', () => {
  const k = (key, more = {}) => ({ key, ctrlKey: false, metaKey: false, shiftKey: false, altKey: false, ...more });
  assert.equal(U.undoKey(k('z', { ctrlKey: true }), false), 'undo');
  assert.equal(U.undoKey(k('Z', { ctrlKey: true, shiftKey: true }), false), 'redo');
  assert.equal(U.undoKey(k('y', { ctrlKey: true }), false), 'redo');
  assert.equal(U.undoKey(k('z', { metaKey: true }), false), '');
  assert.equal(U.undoKey(k('z', { metaKey: true }), true), 'undo');
  assert.equal(U.undoKey(k('z', { metaKey: true, shiftKey: true }), true), 'redo');
  assert.equal(U.undoKey(k('y', { metaKey: true }), true), '');
  assert.equal(U.undoKey(k('z'), false), '');
  assert.equal(U.undoKey(k('z', { ctrlKey: true, altKey: true }), false), '');
});

test('tones: presets, custom colors, readable ink', () => {
  assert.equal(T.parseTone('yellow'), 'yellow');
  assert.equal(T.parseTone('#ABCDEF'), '#abcdef');
  for (const bad of ['red', '#abc', 'url(x)', 5, null]) assert.equal(T.parseTone(bad), '');
  assert.equal(T.inkFor('#ffffff'), '#1b1a24');
  assert.equal(T.inkFor('#101010'), '#f7f7fa');
  assert.equal(T.inkFor('#fff1a8'), '#1b1a24');
  assert.deepEqual(T.toneStyle(''), { cls: '', fill: null, ink: null });
  assert.equal(T.toneStyle('pink').cls, 'tone tone-pink');
  assert.equal(T.toneStyle('#000000').fill, '#000000');
});
