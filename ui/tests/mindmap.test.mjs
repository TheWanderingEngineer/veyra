// Covers: WRK-004 (veyra://mindmap/): the map schema and its validation (bad data never crashes, cycles and
// unreachable nodes are dropped), every edit (add child / sibling, rename, fold, delete, re-parent, reorder), the
// balanced tidy layout (no overlaps, both sides used), every tree shape / connector / topic style (no overlaps, no
// connector through a topic, one path structure to animate between), free placement and clearance, fixed widths that
// rewrap, word wrap, the arrow-key neighbors and the SVG export.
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

/** A deeper map with long, wrapping topics, for the shape tests. */
function bigSample() {
  let { m, ids } = sample();
  for (let i = 0; i < 5; i++) [m] = M.addChild(m, ids.c, `c${i} with a longer name to wrap around the line`);
  let d1;
  [m, d1] = M.addChild(m, ids.d, 'd1');
  for (let i = 0; i < 3; i++) [m] = M.addChild(m, d1, `deep ${i}`);
  return { m, ids };
}
const overlaps = (l) => {
  const all = [...l.nodes.values()];
  const bad = [];
  for (let i = 0; i < all.length; i++)
    for (let j = i + 1; j < all.length; j++) {
      const a = all[i], b = all[j];
      if (Math.abs(a.x - b.x) < (a.w + b.w) / 2 - 0.01 && Math.abs(a.y - b.y) < (a.h + b.h) / 2 - 0.01) bad.push(`${a.id}/${b.id}`);
    }
  return bad;
};
/** Points along a connector (its path: "M x y" then cubic "C" segments). */
function samples(d) {
  const v = d.match(/-?[\d.]+(e-?\d+)?/g).map(Number);
  const out = [];
  for (let s = 2; s + 6 <= v.length; s += 6)
    for (let t = 0; t <= 1; t += 0.05) {
      const u = 1 - t;
      out.push([u * u * u * v[s - 2] + 3 * u * u * t * v[s] + 3 * u * t * t * v[s + 2] + t * t * t * v[s + 4], u * u * u * v[s - 1] + 3 * u * u * t * v[s + 1] + 3 * u * t * t * v[s + 3] + t * t * t * v[s + 5]]);
    }
  return out;
}
/** Connectors that run through a topic other than their own two. */
const crossings = (l) => {
  const bad = [];
  for (const p of l.nodes.values()) {
    if (!p.parent) continue;
    for (const [x, y] of samples(p.edge))
      for (const q of l.nodes.values())
        if (q.id !== p.id && q.id !== p.parent && Math.abs(x - q.x) < q.w / 2 - 2 && Math.abs(y - q.y) < q.h / 2 - 2) bad.push(`${p.id} through ${q.id}`);
  }
  return [...new Set(bad)];
};

test('every tree shape, connector and topic style: no overlaps, no connector through a topic, same path structure', () => {
  const { m } = bigSample();
  let structure = null;
  for (const kind of L.KINDS)
    for (const edge of L.EDGES)
      for (const style of L.NODE_STYLES) {
        const l = L.layout(m, (n, depth) => L.boxFor(n, depth, width), kind, edge, style);
        const what = `${kind}/${edge}/${style}`;
        assert.equal(l.nodes.size, Object.keys(m.nodes).length, what);
        assert.deepEqual(overlaps(l), [], `${what}: overlaps`);
        assert.deepEqual(crossings(l), [], `${what}: crossings`);
        for (const p of l.nodes.values()) {
          if (!p.parent) continue;
          // Every connector has the same commands (M + 9 C), so a shape change can animate between any two.
          const s = p.edge.replace(/-?[\d.]+(e-?\d+)?/g, '#');
          structure ??= s;
          assert.equal(s, structure, `${what}: path structure of ${p.id}`);
          assert.ok(!/NaN|Infinity/.test(p.edge), `${what}: ${p.edge}`);
        }
      }
  // The checks themselves catch a clash (a topic put on another's connector).
  const ctl = lay(m, 'map');
  const [p0, q0] = [...ctl.nodes.values()].filter((p) => p.depth === 2);
  const [mx, my] = samples(p0.edge)[40];
  ctl.nodes.set(q0.id, { ...q0, x: mx, y: my });
  assert.ok(crossings(ctl).length > 0 && overlaps(ctl).length >= 0);
  // Down / up: children below / above their parents; right: everything right of the root.
  const down = lay(m, 'down');
  const up = lay(m, 'up');
  const right = lay(m, 'right');
  for (const p of down.nodes.values()) if (p.parent) assert.ok(p.y > down.nodes.get(p.parent).y, 'down');
  for (const p of up.nodes.values()) if (p.parent) assert.ok(p.y < up.nodes.get(p.parent).y, 'up');
  for (const p of right.nodes.values()) if (p.parent) assert.ok(p.x > right.nodes.get(p.parent).x, 'right');
  // Timeline: main topics alternate above and below the line.
  const tl = lay(m, 'timeline');
  const mains = m.nodes[m.root].kids.map((k) => tl.nodes.get(k));
  assert.ok(mains.some((p) => p.y < 0) && mains.some((p) => p.y > 0), 'timeline uses both sides');
  for (let i = 1; i < mains.length; i++) assert.ok(mains[i].x > mains[i - 1].x, 'timeline runs left to right');
});

test('free layout: stored places are kept, new topics placed by their parent, clearance pushes a dropped branch clear', () => {
  const { m, ids } = bigSample();
  const auto = lay(m, 'map');
  const places = new Map([...auto.nodes.values()].map((p) => [p.id, { x: p.x, y: p.y }]));
  places.set(ids.a, { x: 900, y: -400 });
  let f = { ...M.place(m, places), layout: 'free' };
  let l = lay(f);
  assert.deepEqual([l.nodes.get(ids.a).x, l.nodes.get(ids.a).y], [900, -400]);
  assert.equal(l.nodes.get(ids.b).x, auto.nodes.get(ids.b).x);
  // A topic without a place goes next to its parent, not on top of anything.
  let k;
  [f, k] = M.addChild(f, ids.a, 'new one');
  l = lay(f);
  assert.ok(l.nodes.get(k).x > 900, 'beside its parent');
  assert.deepEqual(overlaps(l), []);
  // Dropped right on top of b: clearance moves it off.
  const b = l.nodes.get(ids.b);
  const moved = new Map([[ids.d, { x: b.x + 5, y: b.y + 3 }]]);
  const g = { ...M.place(f, moved), layout: 'free' };
  const lg = lay(g);
  const c = L.clearance(lg, M.branch(g, ids.d));
  assert.ok(Math.hypot(c.dx, c.dy) > 0, 'a push');
  const branch = M.branch(g, ids.d);
  const shifted = new Map([...branch].map((id) => [id, { x: lg.nodes.get(id).x + c.dx, y: lg.nodes.get(id).y + c.dy }]));
  const after = lay({ ...M.place(g, shifted), layout: 'free' });
  const dn = after.nodes.get(ids.d);
  for (const q of after.nodes.values()) {
    if (branch.has(q.id)) continue;
    assert.ok(Math.abs(dn.x - q.x) >= (dn.w + q.w) / 2 || Math.abs(dn.y - q.y) >= (dn.h + q.h) / 2, `d clear of ${q.id}`);
  }
  // shifted() moves a branch live and keeps the others where they are.
  const live = L.shifted(l, M.branch(f, ids.a), 30, 40, 'curve', 'rounded');
  assert.equal(live.nodes.get(ids.a).x, l.nodes.get(ids.a).x + 30);
  assert.equal(live.nodes.get(k).y, l.nodes.get(k).y + 40);
  assert.equal(live.nodes.get(ids.b).x, l.nodes.get(ids.b).x);
});

test('a fixed width rewraps the text; font size scales the box', () => {
  const text = 'a topic with enough words to wrap onto several lines';
  const free = L.boxFor({ text }, 2, width);
  const narrow = L.boxFor({ text, w: 120 }, 2, width);
  assert.equal(narrow.w, 120);
  assert.ok(narrow.lines.length > free.lines.length, 'more lines when narrower');
  assert.ok(narrow.h > free.h);
  for (const line of narrow.lines) assert.ok(width(line) <= 120, line);
  const big = L.boxFor({ text: 'Big', fs: 1.6 }, 1, (s) => s.length * 8);
  assert.ok(big.h > L.boxFor({ text: 'Big' }, 1, (s) => s.length * 8).h);
});

test('parseMap keeps valid shape fields and drops bad ones', () => {
  const { m, ids } = sample();
  const raw = JSON.parse(JSON.stringify(m));
  raw.layout = 'down';
  raw.edge = 'elbow';
  raw.style = 'pill';
  Object.assign(raw.nodes[ids.a], { w: 200, fs: 1.25, x: 10, y: -20 });
  Object.assign(raw.nodes[ids.b], { w: 9999, fs: 'x', x: 5 });
  const p = M.parseMap(raw);
  assert.deepEqual([p.layout, p.edge, p.style], ['down', 'elbow', 'pill']);
  assert.deepEqual([p.nodes[ids.a].w, p.nodes[ids.a].fs, p.nodes[ids.a].x, p.nodes[ids.a].y], [200, 1.25, 10, -20]);
  assert.ok(p.nodes[ids.b].w === undefined || p.nodes[ids.b].w <= L.MAX_W, 'width clamped or dropped');
  assert.equal(p.nodes[ids.b].fs, undefined);
  assert.equal(p.nodes[ids.b].x, undefined, 'x without y is dropped');
  const junk = M.parseMap({ ...raw, layout: 'spiral', edge: 7, style: null });
  assert.deepEqual([junk.layout, junk.edge, junk.style], [undefined, undefined, undefined]);
});

test('arrow keys follow a top-down tree', () => {
  const { m, ids } = sample();
  const l = lay(m, 'down');
  assert.ok([ids.a, ids.b, ids.c, ids.d].includes(L.neighbor(l, m.root, 'ArrowDown')));
  assert.equal(L.neighbor(l, ids.a, 'ArrowUp'), m.root);
  const row = [ids.a, ids.b, ids.c, ids.d].map((id) => l.nodes.get(id)).sort((a, b) => a.x - b.x);
  assert.equal(L.neighbor(l, row[0].id, 'ArrowRight'), row[1].id);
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
