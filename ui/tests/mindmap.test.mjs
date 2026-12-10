// Covers: WRK-004 (veyra://mindmap/): the map schema and its validation (bad data never crashes, cycles and
// unreachable nodes are dropped), every edit (add child / sibling, rename, fold, delete, re-parent, reorder), the
// balanced tidy layout (no overlaps, both sides used), word wrap, the arrow-key neighbors and the SVG export.
//
// Run with `npm test` (TypeScript transpiled in memory, tests/vault-load.mjs).
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { load } from './vault-load.mjs';

const M = { ...(await load('../src/pages/mindmap/map.ts')), ...(await load('../src/pages/mindmap/tree.ts')) };
const L = { ...(await load('../src/pages/mindmap/layout.ts')), ...(await load('../src/pages/mindmap/keys.ts')) };
const X = await load('../src/pages/mindmap/export.ts');

// Every character 8 units wide: predictable sizes without a canvas.
const width = (s) => s.length * 8;
const lay = (m, kind) => L.layout(m, (n, depth) => L.boxFor(n, depth, width), kind);

function sample() {
  let m = M.newMap('Plan');
  const ids = {};
  for (const t of ['a', 'b', 'c', 'd']) [m, ids[t]] = M.addChild(m, m.root, t);
  [m, ids.a1] = M.addChild(m, ids.a, 'a1');
  [m, ids.a2] = M.addChild(m, ids.a, 'a2');
  return { m, ids };
}
const texts = (m, id) => m.nodes[id].kids.map((k) => m.nodes[k].text);

test('a new map has one central topic named after the document and validates to itself', () => {
  const m = M.newMap('Trip');
  assert.equal(m.v, 1);
  assert.equal(m.nodes[m.root].text, 'Trip');
  assert.deepEqual(M.parseMap(JSON.parse(JSON.stringify(m))), m);
  assert.equal(M.isEmptyData({}), true);
  assert.equal(M.isEmptyData({ nodes: {} }), false);
  const fresh = M.parseMap({}, 'X');
  assert.equal(fresh.nodes[fresh.root].text, 'X');
});

test('parseMap never throws on bad data', () => {
  for (const bad of [null, 1, 'x', [], { nodes: 'no' }, { nodes: [] }, { root: 'zz', nodes: {} }, { root: 'r', nodes: { r: null } }, { root: 'r', nodes: { r: { kids: 'x' } } }]) {
    const m = M.parseMap(bad, 'T');
    assert.ok(m.nodes[m.root], JSON.stringify(bad));
    assert.ok(Array.isArray(m.nodes[m.root].kids));
  }
});

test('parseMap keeps the tree reachable from the root, each node once, without cycles', () => {
  const raw = {
    v: 1,
    root: 'r',
    nodes: {
      r: { id: 'r', text: 'root', kids: ['a', 'b', 'a', 'ghost'] },
      a: { id: 'a', text: 'A', kids: ['c'], color: 'purple', fold: true, note: 'n', side: 'l' },
      b: { id: 'b', text: 'B', kids: ['r'] }, // a cycle back to the root
      c: { id: 'c', text: 'C', kids: ['a'], color: 'not-a-color' }, // a cycle back to a
      orphan: { id: 'orphan', text: 'O', kids: [] },
    },
  };
  const m = M.parseMap(raw);
  assert.deepEqual(Object.keys(m.nodes).sort(), ['a', 'b', 'c', 'r']);
  assert.deepEqual(m.nodes.r.kids, ['a', 'b']);
  assert.deepEqual(m.nodes.b.kids, []);
  assert.deepEqual(m.nodes.c.kids, []);
  assert.equal(m.nodes.a.color, 'purple');
  assert.equal(m.nodes.a.fold, true);
  assert.equal(m.nodes.a.side, 'l');
  assert.equal(m.nodes.c.color, '');
});

test('parseMap cuts long text and notes and stops at the node limit', () => {
  const nodes = { r: { id: 'r', text: 'x'.repeat(5000), note: 'y'.repeat(20000), kids: [] } };
  for (let i = 0; i < M.LIMITS.nodes + 50; i++) {
    nodes[`n${i}`] = { id: `n${i}`, text: String(i), kids: [] };
    nodes.r.kids.push(`n${i}`);
  }
  const m = M.parseMap({ root: 'r', nodes });
  assert.equal(m.nodes.r.text.length, M.LIMITS.text);
  assert.equal(m.nodes.r.note.length, M.LIMITS.note);
  assert.equal(Object.keys(m.nodes).length, M.LIMITS.nodes);
});

test('add child, sibling, rename, fold, color and note', () => {
  const { m, ids } = sample();
  assert.deepEqual(texts(m, m.root), ['a', 'b', 'c', 'd']);
  const [m2, s] = M.addSibling(m, ids.a1, 'x');
  assert.deepEqual(texts(m2, ids.a), ['a1', 'x', 'a2']);
  assert.ok(s);
  // A sibling of the root is a child of it.
  const [m3, k] = M.addSibling(m, m.root, 'y');
  assert.equal(M.parents(m3).get(k), m.root);
  const m4 = M.setNode(m, ids.a, { text: 'A!', fold: true, color: '#123456', note: 'hello' });
  assert.equal(m4.nodes[ids.a].text, 'A!');
  assert.equal(m4.nodes[ids.a].fold, true);
  assert.equal(m4.nodes[ids.a].note, 'hello');
  assert.equal(m.nodes[ids.a].text, 'a', 'edits never change the old value (undo keeps it)');
  assert.equal(M.setNode(m, 'nope', { text: 'x' }), m);
  assert.equal(M.subtreeSize(m, ids.a), 3);
});

test('remove drops whole branches and never the root', () => {
  const { m, ids } = sample();
  const m2 = M.remove(m, [ids.a, m.root]);
  assert.ok(m2.nodes[m.root]);
  assert.equal(m2.nodes[ids.a], undefined);
  assert.equal(m2.nodes[ids.a1], undefined);
  assert.deepEqual(texts(m2, m.root), ['b', 'c', 'd']);
});

test('move re-parents and reorders, and refuses moves into its own branch', () => {
  const { m, ids } = sample();
  const m2 = M.move(m, ids.b, ids.a1);
  assert.deepEqual(texts(m2, ids.a1), ['b']);
  assert.deepEqual(texts(m2, m.root), ['a', 'c', 'd']);
  assert.equal(M.move(m, ids.a, ids.a1), m, 'into its own child');
  assert.equal(M.move(m, m.root, ids.a), m, 'the root stays');
  const m3 = M.move(m, ids.d, m.root, 0, 'l');
  assert.deepEqual(texts(m3, m.root), ['d', 'a', 'b', 'c']);
  assert.equal(m3.nodes[ids.d].side, 'l');
  assert.deepEqual(texts(M.nudge(m, ids.b, -1), m.root), ['b', 'a', 'c', 'd']);
  assert.deepEqual(texts(M.nudge(m, ids.a, -1), m.root), ['a', 'b', 'c', 'd']);
  assert.ok(M.isInside(m, ids.a1, ids.a));
  assert.ok(!M.isInside(m, ids.b, ids.a));
});

test('wrap keeps lines within the width and breaks words longer than it', () => {
  assert.deepEqual(L.wrap('one two three', 64, width), ['one two', 'three']);
  assert.deepEqual(L.wrap('abcdefghij', 32, width), ['abcd', 'efgh', 'ij']);
  assert.deepEqual(L.wrap('a\nb', 100, width), ['a', 'b']);
  assert.deepEqual(L.wrap('', 100, width), [L.PLACEHOLDER]);
});

test('splitSides balances the heights and honors pinned sides', () => {
  const k = (side = '') => ({ side });
  assert.deepEqual(L.splitSides([k()], [10]), [true]);
  assert.deepEqual(L.splitSides([k(), k()], [10, 10]), [true, false]);
  assert.deepEqual(L.splitSides([k(), k(), k(), k()], [10, 10, 10, 10]), [true, true, false, false]);
  assert.deepEqual(L.splitSides([k('l'), k(), k()], [10, 10, 10]), [false, true, false]);
  assert.deepEqual(L.splitSides([k('r'), k('r'), k()], [10, 10, 10]), [true, true, false]);
});

test('layout: the root at the center, branches on both sides, no two topics overlap, folded ones hidden', () => {
  let { m, ids } = sample();
  for (let i = 0; i < 6; i++) [m] = M.addChild(m, ids.c, `c${i} with a longer name to wrap around the line`);
  const l = lay(m);
  const root = l.nodes.get(m.root);
  assert.equal(root.x, 0);
  assert.equal(root.y, 0);
  const dirs = new Set([...l.nodes.values()].filter((p) => p.depth === 1).map((p) => p.dir));
  assert.deepEqual([...dirs].sort(), [-1, 1]);
  const all = [...l.nodes.values()];
  for (const a of all)
    for (const b of all) {
      if (a === b) continue;
      const apart = Math.abs(a.x - b.x) >= (a.w + b.w) / 2 || Math.abs(a.y - b.y) >= (a.h + b.h) / 2;
      assert.ok(apart, `${a.id} and ${b.id} overlap`);
    }
  assert.equal(l.order[0], m.root);
  for (const id of l.order.slice(1)) assert.ok(l.order.indexOf(l.nodes.get(id).parent) < l.order.indexOf(id), 'parents first');
  // Children sit on their parent's side, further out.
  for (const p of all) if (p.depth > 1) assert.ok((p.x - l.nodes.get(p.parent).x) * p.dir > 0);
  const folded = lay(M.setNode(m, ids.c, { fold: true }));
  assert.equal(folded.nodes.size, l.nodes.size - 6);
  // The bounds hold every topic.
  for (const p of all) {
    assert.ok(p.x - p.w / 2 >= l.bounds.x - 0.01 && p.x + p.w / 2 <= l.bounds.x + l.bounds.w + 0.01);
    assert.ok(p.y - p.h / 2 >= l.bounds.y - 0.01 && p.y + p.h / 2 <= l.bounds.y + l.bounds.h + 0.01);
  }
});

test('layout is fast enough for a big map', () => {
  let m = M.newMap('Big');
  const level = [m.root];
  for (let i = 0; i < 1500; i++) {
    let id;
    [m, id] = M.addChild(m, level[Math.floor(i / 6)] ?? m.root, `topic ${i}`);
    level.push(id);
  }
  const t = performance.now();
  const l = lay(m);
  assert.equal(l.nodes.size, 1501);
  assert.ok(performance.now() - t < 500, 'under half a second');
});

test('arrow keys move along the tree', () => {
  const { m, ids } = sample();
  const l = lay(m);
  const right = [...l.nodes.values()].filter((p) => p.depth === 1 && p.dir === 1).sort((a, b) => a.y - b.y);
  assert.ok(right.length >= 1);
  const first = right[0].id;
  assert.equal(L.neighbor(l, m.root, 'ArrowRight') !== null, true);
  assert.equal(L.neighbor(l, first, 'ArrowLeft'), m.root);
  if (right.length > 1) assert.equal(L.neighbor(l, first, 'ArrowDown'), right[1].id);
  const a = l.nodes.get(ids.a);
  assert.equal(L.neighbor(l, ids.a, a.dir > 0 ? 'ArrowRight' : 'ArrowLeft') !== null, true);
  assert.equal(L.neighbor(l, 'nope', 'ArrowUp'), null);
});

test('the export scene and SVG hold every visible topic, escaped, inside the image', () => {
  let { m, ids } = sample();
  m = M.setNode(m, ids.b, { text: '<b> & "q"' });
  m = M.setNode(m, ids.c, { text: 'مرحبا بالعالم' });
  const l = lay(m);
  const s = X.scene(l, (id) => !m.nodes[id].text, () => ({ fill: '#fff', ink: '#111', link: '#36f' }), '#eee');
  assert.equal(s.nodes.length, l.nodes.size);
  assert.equal(s.links.length, l.nodes.size - 1);
  for (const n of s.nodes) assert.ok(n.x >= 0 && n.y >= 0 && n.x + n.w <= s.w && n.y + n.h <= s.h);
  assert.equal(s.nodes.find((n) => n.lines.join('').startsWith('مرحبا')).rtl, true);
  assert.equal(s.nodes.find((n) => n.lines[0] === 'a').rtl, false);
  const svg = X.toSvg(s, 'My <map>');
  assert.match(svg, /^<svg xmlns="http:\/\/www.w3.org\/2000\/svg"/);
  assert.ok(svg.includes('&lt;b&gt; &amp; &quot;q&quot;'));
  assert.ok(svg.includes('<title>My &lt;map&gt;</title>'));
  assert.ok(!svg.includes('<b>'));
  assert.equal((svg.match(/<rect /g) || []).length, l.nodes.size + 1);
  assert.equal(X.fileName('a/b: c?', 'png'), 'a b c.png');
  assert.equal(X.fileName('  ', 'svg'), 'Mind map.svg');
});
