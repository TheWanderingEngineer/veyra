// Covers: WRK-002 (veyra://kanban/), board schema v2 (2026-12-10): the v1 -> v2 migration (nothing lost), checklists
// on the card (pages/kanban/checks.ts: add, edit, tick, reorder, remove, limits), expanded checklists as a view state
// kept across undo (keepOpen), priority labels, the filter (priorities, labels, due ranges), due labels and the quick
// menu helpers (isoDay, duplicateCard). The v1 tests are in kanban.test.mjs.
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

const ids = (b) => b.columns.map((c) => c.cards.map((id) => b.cards[id].title));

function sample() {
  let b = B.newBoard();
  const [todo, doing] = b.columns.map((c) => c.id);
  for (const t of ['a', 'b', 'c']) [b] = B.addCard(b, todo, t);
  [b] = B.addCard(b, doing, 'x');
  return b;
}

test('schema v2: a v1 board reads as v2 with every card closed; open needs items; nothing is lost', () => {
  const v1 = {
    v: 1,
    columns: [{ id: 'c1', title: 'One', color: 'blue', wip: 0, cards: ['k1', 'k2'] }],
    cards: {
      k1: { title: 'with items', prio: 4, checks: [{ id: 'a1', text: 'x', done: true }], color: 'yellow', labels: ['l1'], due: '2026-12-01', desc: 'd' },
      k2: { title: 'plain', open: true },
    },
    labels: [{ id: 'l1', name: 'Bug', color: 'pink' }],
    archive: [],
  };
  const b = B.parseBoard(v1);
  assert.equal(b.v, B.VERSION);
  assert.equal(B.VERSION, 2);
  assert.equal(b.cards.k1.open, false, 'v1 cards are closed');
  assert.deepEqual(
    [b.cards.k1.prio, b.cards.k1.color, b.cards.k1.checks.length, b.cards.k1.labels, b.cards.k1.due, b.cards.k1.desc],
    [4, 'yellow', 1, ['l1'], '2026-12-01', 'd'],
    'every v1 field kept',
  );
  assert.equal(b.cards.k2.open, false, 'nothing to show: closed');
  const v2 = B.parseBoard({ ...v1, v: 2, cards: { ...v1.cards, k1: { ...v1.cards.k1, open: true } } });
  assert.equal(v2.cards.k1.open, true);
  assert.deepEqual(B.parseBoard(JSON.parse(JSON.stringify(v2))), v2, 'round trip');
  assert.equal(B.parseBoard({ ...v1, v: 9 }).columns[0].cards.length, 2, 'a newer version is read the same way');
  const nb = B.newBoard();
  const [withCard, id] = B.addCard(nb, nb.columns[0].id, 'x');
  assert.equal(withCard.cards[id].open, false, 'new cards start closed');
});

test('checklist: add, edit, tick, reorder, remove, toggle all; limits; same board when nothing changes', () => {
  let b = sample();
  const k = b.columns[0].cards[0];
  let x;
  let y;
  let z;
  [b, x] = B.addCheck(b, k, '  first  ');
  [b, y] = B.addCheck(b, k, 'second');
  [b, z] = B.addCheck(b, k, 'zero', 0);
  assert.deepEqual(
    b.cards[k].checks.map((c) => c.text),
    ['zero', 'first', 'second'],
  );
  assert.equal(B.addCheck(b, k, '   ')[0], b, 'empty text adds nothing');
  assert.equal(B.addCheck(b, 'nope', 'x')[0], b, 'unknown card');
  b = B.editCheck(b, k, x, { done: true });
  assert.equal(b.cards[k].checks[1].done, true);
  assert.equal(B.editCheck(b, k, x, { done: true }), b, 'no change: same board');
  assert.equal(B.editCheck(b, k, x, { text: '   ' }).cards[k].checks[1].text, 'first', 'an empty text keeps the old one');
  b = B.editCheck(b, k, x, { text: 'first!' });
  assert.equal(b.cards[k].checks[1].text, 'first!');
  b = B.moveCheck(b, k, z, 2);
  assert.deepEqual(
    b.cards[k].checks.map((c) => c.text),
    ['first!', 'second', 'zero'],
  );
  assert.equal(B.moveCheck(b, k, z, 2), b, 'same place: same board');
  assert.deepEqual(B.progress(b.cards[k]), { done: 1, total: 3 });
  b = B.toggleAll(b, k);
  assert.deepEqual(B.progress(b.cards[k]), { done: 3, total: 3 });
  b = B.toggleAll(b, k);
  assert.deepEqual(B.progress(b.cards[k]), { done: 0, total: 3 });
  b = B.removeCheck(b, k, y);
  assert.deepEqual(
    b.cards[k].checks.map((c) => c.text),
    ['first!', 'zero'],
  );
  assert.equal(B.removeCheck(b, k, 'gone'), b);
  const other = b.columns[0].cards[1];
  assert.equal(B.addCheck(b, k, 'q')[0].cards[other], b.cards[other], 'other cards untouched (cheap undo steps)');
  let full = b;
  for (let i = full.cards[k].checks.length; i < B.LIMITS.checks; i++) [full] = B.addCheck(full, k, `i${i}`);
  assert.equal(full.cards[k].checks.length, B.LIMITS.checks);
  assert.equal(B.addCheck(full, k, 'one more')[1], '', 'the item limit');
  assert.equal(B.addCheck(b, k, 'x'.repeat(9999))[0].cards[k].checks.at(-1).text.length, B.LIMITS.title, 'the text limit');
  const itemIds = full.cards[k].checks.map((c) => c.id);
  assert.equal(new Set(itemIds).size, itemIds.length, 'unique item ids');
  assert.deepEqual(B.parseBoard(JSON.parse(JSON.stringify(full))).cards[k].checks, full.cards[k].checks, 'valid for the schema');
});

test('expanded checklists are a view state: undo keeps them (keepOpen)', () => {
  let b = sample();
  const k = b.columns[0].cards[0];
  [b] = B.addCheck(b, k, 'item');
  const before = b;
  const shown = B.updateCard(B.updateCard(b, k, { title: 'renamed' }), k, { open: true });
  const undone = B.keepOpen(before, shown);
  assert.equal(undone.cards[k].title, before.cards[k].title, 'the edit is undone');
  assert.equal(undone.cards[k].open, true, 'the checklist stays open');
  assert.equal(B.keepOpen(before, before), before, 'nothing to carry: same board');
});

test('priority: labels Urgent / High / Medium / Low, search and filter by it', () => {
  assert.deepEqual([...B.PRIORITIES], ['None', 'Low', 'Medium', 'High', 'Urgent']);
  let b = sample();
  const [a, bb, c] = b.columns[0].cards;
  b = B.updateCard(b, a, { prio: 4 });
  b = B.updateCard(b, bb, { prio: 3 });
  b = B.updateCard(b, c, { prio: 1 });
  const hits = (q, f) => Object.values(b.cards).filter(B.matcher(b, q, f)).map((x) => x.title).sort();
  assert.deepEqual(hits('high'), ['b']);
  assert.deepEqual(hits('', { prio: [4, 1], labels: [], due: '' }), ['a', 'c']);
  assert.deepEqual(hits('', { prio: [0], labels: [], due: '' }), ['x'], 'None filters cards without a priority');
  assert.deepEqual(hits('urgent', { prio: [3], labels: [], due: '' }), [], 'words and filter together');
});

test('filter: labels (any of), due ranges, count, none set = no matcher', () => {
  let b = sample();
  let l1;
  let l2;
  [b, l1] = B.addLabel(b, 'Bug', 'pink');
  [b, l2] = B.addLabel(b, 'Docs', 'blue');
  const [a, bb, c] = b.columns[0].cards;
  const x = b.columns[1].cards[0];
  const now = new Date(2026, 11, 10, 9, 0);
  b = B.updateCard(b, a, { labels: [l1], due: '2026-12-09' });
  b = B.updateCard(b, bb, { labels: [l2], due: '2026-12-10' });
  b = B.updateCard(b, c, { labels: [l1, l2], due: '2026-12-17' });
  b = B.updateCard(b, x, { due: '2026-12-18' });
  const hits = (f) =>
    Object.values(b.cards)
      .filter(B.matcher(b, '', { prio: [], labels: [], due: '', ...f }, now))
      .map((k) => k.title)
      .sort();
  assert.equal(B.matcher(b, '', B.NO_FILTER), null);
  assert.equal(B.filterCount(B.NO_FILTER), 0);
  assert.equal(B.filterCount({ prio: [1, 2], labels: ['q'], due: 'week' }), 4);
  assert.deepEqual(hits({ labels: [l1] }), ['a', 'c']);
  assert.deepEqual(hits({ labels: [l1, l2] }), ['a', 'b', 'c']);
  assert.deepEqual(hits({ due: 'overdue' }), ['a']);
  assert.deepEqual(hits({ due: 'week' }), ['b', 'c'], 'today to 7 days ahead');
  b = B.updateCard(b, x, { due: '' });
  assert.deepEqual(hits({ due: 'none' }), ['x']);
});

test('due labels: Yesterday / Today / Tomorrow, dates; isoDay; duplicate', () => {
  const now = new Date(2026, 11, 31, 23, 30);
  assert.equal(B.dueLabel('2026-12-30', now), 'Yesterday');
  assert.equal(B.dueLabel('2026-12-31', now), 'Today');
  assert.equal(B.dueLabel('2027-01-01', now), 'Tomorrow');
  assert.match(B.dueLabel('2027-01-05', now), /2027/);
  assert.equal(B.daysTo('2027-01-07', now), 7);
  assert.equal(B.isoDay(0, now), '2026-12-31');
  assert.equal(B.isoDay(1, now), '2027-01-01');
  assert.equal(B.isoDay(7, new Date(2026, 1, 25)), '2026-03-04');
  let b = sample();
  const k = b.columns[0].cards[1];
  [b] = B.addCheck(b, k, 'item');
  b = B.updateCard(b, k, { prio: 3, color: 'pink' });
  const [d, id] = B.duplicateCard(b, k, 5);
  assert.deepEqual(ids(d)[0], ['a', 'b', 'b', 'c']);
  assert.notEqual(id, k);
  assert.deepEqual([d.cards[id].prio, d.cards[id].color, d.cards[id].created], [3, 'pink', 5]);
  assert.notEqual(d.cards[id].checks[0].id, undefined);
  assert.deepEqual(B.parseBoard(JSON.parse(JSON.stringify(d))), d);
});
