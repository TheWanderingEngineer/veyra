// Covers: WRK-003 (veyra://canvas/): geometry (view transform, hit testing, connectors that stick to shapes and follow
// them, snapping, freehand smoothing), the rich-text model, its editing operations and the HTML sanitizer, the undo
// stack, document validation and the merge of another tab's changes.
//
// Run with `npm test` (the TypeScript source is transpiled in memory, tests/vault-load.mjs).
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { load } from './vault-load.mjs';

const G = await load('../src/pages/canvas/geom.ts');
const M = await load('../src/pages/canvas/model.ts');
const R = await load('../src/pages/canvas/rich.ts');
const O = await load('../src/pages/canvas/richops.ts');
const F = await load('../src/pages/canvas/format.ts');
const H = await load('../src/pages/canvas/history.ts');
const E = await load('../src/pages/canvas/editor.ts');

const near = (a, b, eps = 1e-6) => assert.ok(Math.abs(a - b) <= eps, `${a} != ${b}`);
const rect = (id, x, y, w, h, type = 'rect') => ({ id, type, x, y, w, h, fill: 'accent', stroke: 'accent', sw: 2, text: R.emptyRich() });
const lookup = (objs) => (id) => objs.find((o) => o.id === id);

// ------------------------------------------------------------------------------------------------ geometry

test('view: zoomAt keeps the point under the cursor; fitView centers; clamps', () => {
  const v = { tx: 30, ty: -10, z: 1 };
  const before = G.toWorld(v, 200, 150);
  const z = G.zoomAt(v, 200, 150, 2.5);
  const after = G.toWorld(z, 200, 150);
  near(before.x, after.x);
  near(before.y, after.y);
  assert.equal(G.zoomAt(v, 0, 0, 100).z, G.MAX_Z);
  assert.equal(G.zoomAt(v, 0, 0, 0.0001).z, G.MIN_Z);
  const f = G.fitView({ x: 100, y: 100, w: 400, h: 200 }, 1000, 800, 50, 1);
  assert.equal(f.z, 1);
  const c = G.toScreen(f, 300, 200);
  near(c.x, 500);
  near(c.y, 400);
  const big = G.fitView({ x: 0, y: 0, w: 4000, h: 1000 }, 1000, 800, 50);
  near(big.z, 900 / 4000);
});

test('hit testing: shapes inside, lines and strokes near, top-most first', () => {
  const r = rect('a', 0, 0, 100, 60);
  const e = rect('b', 0, 0, 100, 60, 'ellipse');
  const d = rect('c', 0, 0, 100, 60, 'diamond');
  const get = lookup([r, e, d]);
  assert.ok(G.hit(r, { x: 2, y: 2 }, 0, get));
  assert.ok(!G.hit(e, { x: 2, y: 2 }, 0, get), 'ellipse corner is outside');
  assert.ok(G.hit(e, { x: 50, y: 30 }, 0, get));
  assert.ok(!G.hit(d, { x: 10, y: 10 }, 0, get), 'diamond corner is outside');
  assert.ok(G.hit(d, { x: 50, y: 5 }, 1, get));
  const line = { id: 'l', type: 'line', a: { x: 0, y: 0 }, b: { x: 100, y: 0 }, ha: 'none', hb: 'arrow', stroke: 'ink', sw: 2 };
  assert.ok(G.hit(line, { x: 50, y: 4 }, 4, get));
  assert.ok(!G.hit(line, { x: 50, y: 12 }, 4, get));
  const pen = { id: 'p', type: 'pen', x: 10, y: 10, w: 100, h: 100, pw: 100, ph: 100, pts: [0, 0, 100, 100], stroke: 'ink', sw: 4 };
  assert.ok(G.hit(pen, { x: 60, y: 61 }, 2, get));
  assert.ok(!G.hit(pen, { x: 100, y: 20 }, 2, get));
  // Resized drawings scale their points.
  assert.ok(G.hit({ ...pen, w: 200 }, { x: 110, y: 60 }, 2, get));
  const top = G.topHit([r, { ...rect('z', 50, 30, 100, 60) }], { x: 60, y: 40 }, 0, get);
  assert.equal(top.id, 'z');
});

test('connectors: bound ends sit on the outline and follow a moved shape', () => {
  const a = rect('a', 0, 0, 100, 100);
  const b = rect('b', 300, 0, 100, 100, 'ellipse');
  const l = { id: 'l', type: 'line', a: { x: 50, y: 50, id: 'a' }, b: { x: 350, y: 50, id: 'b' }, ha: 'none', hb: 'arrow', stroke: 'ink', sw: 2 };
  let e = G.lineEnds(l, lookup([a, b]), 0);
  near(e.a.x, 100);
  near(e.a.y, 50);
  near(e.b.x, 300);
  near(e.b.y, 50);
  // Move b below a: the line now leaves a's bottom edge and enters b's top.
  const moved = { ...b, x: 0, y: 300 };
  e = G.lineEnds(l, lookup([a, moved]), 0);
  near(e.a.x, 50);
  near(e.a.y, 100);
  near(e.b.x, 50);
  near(e.b.y, 300);
  // A gap keeps the arrow head off the outline.
  e = G.lineEnds(l, lookup([a, b]), 6);
  near(e.a.x, 106);
  // Diamond boundary: half way along its edge.
  const d = rect('d', 0, 0, 100, 100, 'diamond');
  const p = G.boundaryPoint(d, { x: 100, y: 100 });
  near(p.x, 75);
  near(p.y, 75);
  // A missing target falls back to the stored point.
  e = G.lineEnds(l, lookup([a]), 0);
  near(e.b.x, 350);
  // Curves: the control point sits off the middle, perpendicular, and the bounds include the bulge.
  const curved = { ...l, a: { x: 0, y: 0 }, b: { x: 100, y: 0 }, bend: 20 };
  const bb = G.bounds(curved, lookup([]));
  assert.ok(Math.abs(bb.y) > 19 || Math.abs(bb.y + bb.h) > 19, JSON.stringify(bb));
});

test('snapping: edges and centers within tolerance, with guides', () => {
  const targets = [{ x: 0, y: 0, w: 100, h: 100 }];
  const s = G.snapRect({ x: 103, y: 47, w: 50, h: 10 }, targets, 6);
  assert.equal(s.dx, -3); // left edge to the target's right edge
  assert.equal(s.dy, -2); // center to center (52 -> 50)
  assert.ok(s.vx.length > 0 && s.hy.length > 0);
  const none = G.snapRect({ x: 300, y: 300, w: 10, h: 10 }, targets, 6);
  assert.deepEqual([none.dx, none.dy, none.vx.length, none.hy.length], [0, 0, 0, 0]);
  // Resizing: only the dragged side snaps (here the right side to the target's right edge), with a guide there.
  const e = G.snapEdges({ x: 20, y: 150, w: 76, h: 30 }, 'e', targets, 6);
  assert.deepEqual(e.r, { x: 20, y: 150, w: 80, h: 30 });
  assert.equal(e.vx.length, 1);
  assert.equal(e.vx[0].at, 100);
  assert.equal(e.hy.length, 0);
  const w = G.snapEdges({ x: 47, y: 150, w: 60, h: 30 }, 'w', targets, 6);
  assert.equal(w.r.x, 50, 'the left side to the center');
  assert.equal(w.r.x + w.r.w, 107, 'the other side stays');
  assert.deepEqual(G.snapEdges({ x: 300, y: 300, w: 10, h: 10 }, 'se', targets, 6).r, { x: 300, y: 300, w: 10, h: 10 });
});

test('resize: handles, minimum size, aspect ratio', () => {
  const r = { x: 0, y: 0, w: 100, h: 50 };
  assert.deepEqual(G.resizeRect(r, 'se', 20, 10), { x: 0, y: 0, w: 120, h: 60 });
  assert.deepEqual(G.resizeRect(r, 'nw', 10, 10), { x: 10, y: 10, w: 90, h: 40 });
  assert.equal(G.resizeRect(r, 'e', -500, 0, false, 8).w, 8);
  const a = G.resizeRect(r, 'se', 100, 0, true);
  near(a.w / a.h, 2);
  const m = G.mapRect({ x: 50, y: 25, w: 10, h: 10 }, r, { x: 0, y: 0, w: 200, h: 100 });
  assert.deepEqual(m, { x: 100, y: 50, w: 20, h: 20 });
});

test('freehand: simplify keeps the shape, smooth path is valid', () => {
  const pts = [];
  for (let i = 0; i <= 100; i++) pts.push(i, Math.round(Math.sin(i / 10) * 20));
  const s = G.simplify(pts, 0.5);
  assert.ok(s.length < pts.length / 2, `${s.length} of ${pts.length}`);
  assert.deepEqual(s.slice(0, 2), [0, 0]);
  assert.deepEqual(s.slice(-2), pts.slice(-2));
  const d = G.smoothPath(s);
  assert.match(d, /^M0 0(Q[-\d. ]+)+L100 /);
  assert.equal(G.smoothPath([5, 5]), 'M5 5l0.01 0');
  const sm = G.smoothPoints([0, 0, 10, 10, 20, 0, 30, 10]);
  assert.deepEqual(sm.slice(0, 2), [0, 0]);
  assert.deepEqual(sm.slice(-2), [30, 10]);
});

// ------------------------------------------------------------------------------------------------ rich text

const P = (t, k = 'p', extra = {}) => ({ k, r: t ? [{ t }] : [], ...extra });

test('rich model: validation drops bad parts and never throws', () => {
  assert.equal(R.parseRich('nope'), null);
  assert.deepEqual(R.parseRich([]), R.emptyRich());
  const r = R.parseRich([
    { k: 'h9', r: [{ t: 'a', b: true, sz: 9999, c: 'javascript:', f: 'comic' }, { t: 5 }, null, { t: 'b', b: true }] },
    7,
    { k: 'ul', l: 99, a: 'x', r: [{ t: 'line\nbreak', h: '#ABCDEF', i: 'yes' }] },
  ]);
  assert.deepEqual(r, [
    { k: 'p', r: [{ t: 'a', b: true, sz: 200 }, { t: 'b', b: true }] },
    { k: 'ul', l: 4, r: [{ t: 'line break' }] },
  ]);
  assert.ok(R.isColor('red') && R.isColor('#a0b1c2') && !R.isColor('#ABC') && !R.isColor('url(x)'));
});

test('rich ops: marks toggle, set and read back', () => {
  let rich = [P('hello world')];
  rich = O.toggleMark(rich, { b: 0, o: 0 }, { b: 0, o: 5 }, 'b');
  assert.deepEqual(rich[0].r, [{ t: 'hello', b: true }, { t: ' world' }]);
  assert.deepEqual(O.marksIn(rich, { b: 0, o: 0 }, { b: 0, o: 5 }), { b: true });
  assert.deepEqual(O.marksIn(rich, { b: 0, o: 0 }, { b: 0, o: 8 }), {});
  assert.deepEqual(O.marksIn(rich, { b: 0, o: 3 }, { b: 0, o: 3 }), { b: true }, 'typing marks at a caret');
  rich = O.toggleMark(rich, { b: 0, o: 0 }, { b: 0, o: 5 }, 'b');
  assert.deepEqual(rich[0].r, [{ t: 'hello world' }], 'toggled off and merged');
  rich = O.setMark(rich, { b: 0, o: 6 }, { b: 0, o: 11 }, 'c', 'red');
  rich = O.setMark(rich, { b: 0, o: 6 }, { b: 0, o: 11 }, 'sz', 500);
  assert.deepEqual(rich[0].r[1], { t: 'world', c: 'red', sz: 200 });
  assert.equal(O.setMark(rich, { b: 0, o: 0 }, { b: 0, o: 1 }, 'c', 'url(evil)'), rich, 'invalid values change nothing');
  // Across blocks.
  const two = O.toggleMark([P('abc'), P('def')], { b: 0, o: 1 }, { b: 1, o: 2 }, 'i');
  assert.deepEqual(two, [{ k: 'p', r: [{ t: 'a' }, { t: 'bc', i: true }] }, { k: 'p', r: [{ t: 'de', i: true }, { t: 'f' }] }]);
});

test('rich ops: blocks, lists, enter, backspace, indent, markdown shortcuts', () => {
  let rich = [P('one'), P('two')];
  rich = O.setKind(rich, 0, 1, 'ul');
  assert.deepEqual(rich.map((b) => b.k), ['ul', 'ul']);
  rich = O.setKind(rich, 0, 1, 'ul');
  assert.deepEqual(rich.map((b) => b.k), ['p', 'p'], 'the same list again turns it off');
  rich = O.setKind([P('a', 'ul'), P('b', 'ul')], 1, 1, 'ol');
  assert.deepEqual(rich.map((b) => b.k), ['ul', 'ol']);
  // Enter.
  let r = O.splitBlock([P('title', 'h1')], { b: 0, o: 5 });
  assert.deepEqual(r.rich.map((b) => b.k), ['h1', 'p'], 'a new line after a heading is a paragraph');
  r = O.splitBlock([P('item', 'ul')], { b: 0, o: 2 });
  assert.deepEqual(r.rich, [P('it', 'ul'), P('em', 'ul')]);
  assert.deepEqual(r.pos, { b: 1, o: 0 });
  r = O.splitBlock([P('x', 'ul'), P('', 'ul', { l: 2 })], { b: 1, o: 0 });
  assert.deepEqual(r.rich[1], P('', 'ul', { l: 1 }), 'enter on an empty nested item moves it out one level');
  r = O.splitBlock(r.rich, { b: 1, o: 0 });
  assert.deepEqual(r.rich[1], P('', 'ul'), 'and out to the top level');
  r = O.splitBlock(r.rich, { b: 1, o: 0 });
  assert.deepEqual(r.rich[1], P('', 'p'), 'enter on an empty top-level item leaves the list');
  // Backspace at a block start.
  r = O.joinBackward([P('ab'), P('cd', 'ul')], 1);
  assert.equal(r.rich[1].k, 'p', 'first the list item becomes a paragraph');
  r = O.joinBackward(r.rich, 1);
  assert.deepEqual(r.rich, [P('abcd')]);
  assert.deepEqual(r.pos, { b: 0, o: 2 });
  // Indent.
  assert.equal(O.indent([P('a')], 0, 0, 1), null);
  assert.deepEqual(O.indent([P('a', 'ul')], 0, 0, 1)[0].l, 1);
  assert.equal(O.indent([P('a', 'ul', { l: 4 })], 0, 0, 1)[0].l, 4);
  assert.equal(O.indent([P('a', 'ul', { l: 1 })], 0, 0, -1)[0].l, undefined);
  // "- " / "1. " / "## " at the start of a paragraph.
  assert.deepEqual(O.autoFormat([P('- ')], { b: 0, o: 2 }), { rich: [P('', 'ul')], pos: { b: 0, o: 0 } });
  assert.equal(O.autoFormat([P('1. rest')], { b: 0, o: 3 }).rich[0].k, 'ol');
  assert.equal(O.autoFormat([P('## ')], { b: 0, o: 3 }).rich[0].k, 'h2');
  assert.equal(O.autoFormat([P('x - ')], { b: 0, o: 4 }), null);
  // Every list trigger as the space is typed.
  for (const m of ['- ', '* ', '+ ', '• ', '– ']) assert.equal(O.autoFormat([P(m)], { b: 0, o: 2 })?.rich[0].k, 'ul', JSON.stringify(m));
  for (const m of ['1. ', '1) ', '1- ']) assert.deepEqual(O.autoFormat([P(m)], { b: 0, o: 3 }), { rich: [P('', 'ol')], pos: { b: 0, o: 0 } }, JSON.stringify(m));
  assert.equal(O.autoFormat([P('3. ')], { b: 0, o: 3 }), null, 'a number other than 1 does not start a list');
  assert.equal(O.autoFormat([P('a', 'ol'), P('2. ')], { b: 1, o: 3 })?.rich[1].k, 'ol', 'but continues one');
  assert.equal(O.autoFormat([P('a', 'ul', { l: 1 }), P('- ')], { b: 1, o: 2 })?.rich[1].l, 1, 'a new item takes the level of the one above');
  assert.equal(O.autoFormat([P('-x ')], { b: 0, o: 3 }), null);
  assert.equal(O.autoFormat([P('12- ')], { b: 0, o: 4 }), null);
  // Enter after a line typed with a marker (the shortcut did not run): it becomes an item and the list continues.
  r = O.listOnEnter([P('1- milk')], { b: 0, o: 7 });
  assert.deepEqual(r, { rich: [P('milk', 'ol'), P('', 'ol')], pos: { b: 1, o: 0 } });
  assert.deepEqual(O.listOnEnter([P('- eggs')], { b: 0, o: 6 }).rich.map((b) => b.k), ['ul', 'ul']);
  assert.equal(O.listOnEnter([P('- eggs')], { b: 0, o: 3 }), null, 'only at the end of the line');
  assert.equal(O.listOnEnter([P('-eggs')], { b: 0, o: 5 }), null);
  assert.equal(O.listOnEnter([P('5. later')], { b: 0, o: 8 }), null);
  assert.equal(O.listOnEnter([P('x', 'ul')], { b: 0, o: 1 }), null, 'a list item already');
});

test('rich ops: delete and insert ranges, fragments, plain text', () => {
  const rich = [P('hello'), { k: 'p', r: [{ t: 'big', b: true }, { t: ' world' }] }];
  const d = O.deleteRange(rich, { b: 0, o: 2 }, { b: 1, o: 3 });
  assert.deepEqual(d.rich, [P('he world')]);
  const frag = O.fragment(rich, { b: 0, o: 3 }, { b: 1, o: 2 });
  assert.deepEqual(frag, [P('lo'), { k: 'p', r: [{ t: 'bi', b: true }] }]);
  const ins = O.insertFragment([P('ac')], { b: 0, o: 1 }, [P('X'), P('Y', 'ul'), P('Z')]);
  assert.deepEqual(ins.rich, [P('aX'), P('Y', 'ul'), P('Zc')]);
  assert.deepEqual(ins.pos, { b: 2, o: 1 });
  const t = O.insertText([P('ab', 'ul')], { b: 0, o: 1 }, 'X\nY', { i: true });
  assert.deepEqual(t.rich, [{ k: 'ul', r: [{ t: 'a' }, { t: 'X', i: true }] }, { k: 'ul', r: [{ t: 'Y', i: true }, { t: 'b' }] }]);
  assert.deepEqual(O.fromPlain('Intro\n- one\n  - two\n1. first'), [P('Intro'), P('one', 'ul'), P('two', 'ul', { l: 1 }), P('first', 'ol')]);
  assert.equal(R.plainText([P('a'), P('b')]), 'a\nb');
});

// A tiny DOM stand-in for the sanitizer (it reads nodeType, nodeName, nodeValue, childNodes, getAttribute).
const txt = (t) => ({ nodeType: 3, nodeName: '#text', nodeValue: t, childNodes: [] });
const el = (name, attrs = {}, ...kids) => ({
  nodeType: 1, nodeName: name.toUpperCase(), nodeValue: null,
  childNodes: kids.map((k) => (typeof k === 'string' ? txt(k) : k)), getAttribute: (n) => attrs[n] ?? null,
});

test('sanitizer: pasted HTML keeps only allowed formatting', () => {
  const html = el('body', {},
    el('script', {}, 'alert(1)'), el('style', {}, 'p{}'),
    el('h1', {}, 'Title'),
    el('p', { style: 'text-align: center' }, 'Plain ', el('strong', {}, 'bold'), ' and ', el('span', { style: 'font-style:italic; color: rgb(220, 20, 60); font-size: 18pt' }, 'red'), el('img', { src: 'x' })),
    // Google Docs wraps everything in <b style="font-weight:normal">.
    el('b', { style: 'font-weight:normal' }, el('span', { style: 'color:#000000;font-family:Arial' }, 'not bold, no color')),
    el('ul', {}, el('li', {}, 'one', el('ul', {}, el('li', {}, 'nested'))), el('li', {}, el('u', {}, 'two'))),
    el('ol', {}, el('li', {}, el('mark', {}, 'hl'))),
    el('p', {}, el('a', { href: 'javascript:x' }, 'link text'), el('code', {}, 'x = 1')),
  );
  const { rich } = O.fromDom(html, { external: true });
  assert.deepEqual(rich, [
    P('Title', 'h1'),
    { k: 'p', a: 'c', r: [{ t: 'Plain ' }, { t: 'bold', b: true }, { t: ' and ' }, { t: 'red', i: true, c: '#dc143c', sz: 24 }] },
    P('not bold, no color'),
    P('one', 'ul'),
    P('nested', 'ul', { l: 1 }),
    { k: 'ul', r: [{ t: 'two', u: true }] },
    { k: 'ol', r: [{ t: 'hl', h: 'yellow' }] },
    { k: 'p', r: [{ t: 'link text' }, { t: 'x = 1', f: 'mono' }] },
  ]);
  assert.ok(!JSON.stringify(rich).includes('alert'));
});

test('sanitizer: the editor\'s own DOM round-trips with positions', () => {
  const t1 = txt('Hello ');
  const t2 = txt('there');
  const root = el('div', {},
    el('p', {}, t1, el('span', { style: 'font-weight: 700; color: var(--cv-red); background-color: var(--hl-yellow); font-family: var(--cf-serif); font-size: 32px;' }, t2)),
    el('p', {}, el('br')),
    el('ul', {}, el('li', { style: 'text-align: end;' }, 'item')),
  );
  const { rich, pos } = O.fromDom(root, { points: [{ node: t2, offset: 2 }, { node: t1, offset: 0 }] });
  assert.deepEqual(rich, [
    { k: 'p', r: [{ t: 'Hello ' }, { t: 'there', b: true, c: 'red', h: 'yellow', f: 'serif', sz: 32 }] },
    P(''),
    P('item', 'ul', { a: 'e' }),
  ]);
  assert.deepEqual(pos, [{ b: 0, o: 8 }, { b: 0, o: 0 }]);
  // Line breaks: text<br>text splits; a trailing <br> is the browser's placeholder.
  const br = O.fromDom(el('div', {}, el('p', {}, 'a', el('br'), 'b', el('br'))));
  assert.deepEqual(br.rich, [P('a'), P('b')]);
  assert.deepEqual(O.fromDom(el('div', {})).rich, R.emptyRich());
  // Bare text in the root (everything was deleted and retyped).
  assert.deepEqual(O.fromDom(el('div', {}, 'loose')).rich, [P('loose')]);
});

test('sanitizer helpers: styles and colors', () => {
  assert.deepEqual(O.parseStyle('Color: red;; font-weight :700'), { color: 'red', 'font-weight': '700' });
  assert.equal(O.cssColorToHex('#ABC'), '#aabbcc');
  assert.equal(O.cssColorToHex('rgba(0, 0, 0, 0)'), null);
  assert.equal(O.cssColorToHex('rgb(255 0 128 / 50%)'), '#ff0080');
  assert.equal(O.cssColorToHex('expression(alert(1))'), null);
});

test('format: commands, size steps, bar state', () => {
  const rich = [P('abc')];
  const all = F.allRange(rich);
  let r = F.applyFormat(rich, all[0], all[1], { size: 1 }, 16);
  assert.equal(r[0].r[0].sz, 18);
  r = F.applyFormat(r, all[0], all[1], { size: -1 }, 16);
  assert.equal(r[0].r[0].sz, 16);
  assert.equal(F.stepSize(96, 1), 96);
  assert.equal(F.stepSize(10, -1), 10);
  r = F.applyFormat(rich, all[1], all[0], { kind: 'h2' });
  assert.equal(r[0].k, 'h2', 'reversed ranges work');
  r = F.applyFormat(r, all[0], all[0], { align: 'c' });
  assert.deepEqual(F.formatState(r, all[0], all[1]), { marks: {}, kind: 'h2', align: 'c' });
  assert.equal(F.kindSize('h1', 20), 38);
});

// ------------------------------------------------------------------------------------------------ undo

test('history: undo, redo, merging by key, limit', () => {
  const h = new H.History(3, 1000);
  h.push('a', null, '', 0);
  h.push('b', null, 'type', 10);
  h.push('b2', null, 'type', 500); // merged into the previous step
  assert.equal(h.undo('c').state, 'b');
  assert.equal(h.undo('b').state, 'a');
  assert.equal(h.undo('a'), null);
  assert.equal(h.redo('a').state, 'b');
  assert.equal(h.redo('b').state, 'c');
  assert.ok(!h.canRedo);
  h.push('x', null, 'type', 5000);
  h.push('y', null, 'type', 5100);
  h.seal();
  h.push('z', null, 'type', 5200);
  assert.equal(h.undo('now').state, 'z', 'sealed: a new step');
  const lim = new H.History(2);
  for (const s of ['1', '2', '3']) lim.push(s);
  assert.equal(lim.undo('4').state, '3');
  assert.equal(lim.undo('3').state, '2');
  assert.equal(lim.undo('2'), null, 'only the newest 2 kept');
  const d = new H.History();
  d.push(['x']);
  d.dropIf((s) => s.length === 1);
  assert.ok(!d.canUndo);
  d.push('a', ['sel'], '');
  assert.deepEqual(d.undo('b').meta, ['sel']);
  // A new note (step without it) and the text typed into it (steps with it): one step.
  const q = new H.History();
  q.push(['old']);
  q.push(['old', 'note']);
  q.push(['old', 'note2']);
  q.squashWhile((s) => s.length === 2);
  assert.deepEqual(q.undo(['old', 'note3']).state, ['old']);
  assert.ok(!q.canUndo);
});

// ------------------------------------------------------------------------------------------------ document

test('document: validation repairs or drops bad objects and never throws', () => {
  for (const bad of [null, 7, 'x', [], { objects: 'no' }, { objects: [null, 1, 'a'] }]) assert.deepEqual(M.parseData(bad).objects, []);
  const p = M.parseData({
    v: 1,
    objects: [
      { id: 'a1', type: 'rect', x: 'no', y: 5, w: -3, h: 1e9, fill: 'url(x)', stroke: null, sw: 900, text: 'html<b>' },
      { id: 'a1', type: 'rect' }, // duplicate id
      { id: 'BAD ID', type: 'text' },
      { id: 'l1', type: 'line', a: { x: 0, y: 0, id: 'gone' }, b: { x: 5, y: 5, id: 'a1' }, ha: 'zap' },
      { id: 'i1', type: 'image', x: 0, y: 0, w: 10, h: 10, src: 'javascript:alert(1)' },
      { id: 'i2', type: 'image', x: 0, y: 0, w: 10, h: 10, src: 'data:image/png;base64,iVBORw0KGgo=' },
      { id: 'p1', type: 'pen', x: 0, y: 0, w: 10, h: 10, pts: [1, 2, 3] },
      { id: 'u1', type: 'unknown' },
    ],
  });
  assert.equal(p.dropped, 5);
  assert.deepEqual(p.objects.map((o) => o.id), ['a1', 'l1', 'i2']);
  const a = p.objects[0];
  assert.deepEqual([a.x, a.y, a.w, a.h, a.fill, a.stroke, a.sw], [0, 5, 1, 1e5, 'accent', null, 40]);
  assert.deepEqual(a.text, R.emptyRich());
  const l = p.objects[1];
  assert.deepEqual(l.a, { x: 0, y: 0 }, 'binding to a missing object let go');
  assert.equal(l.b.id, 'a1');
  assert.equal(l.ha, 'none');
  assert.equal(M.parseData({ v: 2, objects: [] }).future, true);
  assert.equal(M.parseData({ objects: [] }).future, false);
});

test('merge: another tab\'s changes and this tab\'s edits both survive', () => {
  const a = rect('a', 0, 0, 10, 10);
  const b = rect('b', 20, 0, 10, 10);
  const c = rect('c', 40, 0, 10, 10);
  const base = [a, b, c];
  // Here: moved a, deleted c, added d. There: changed b, added e, deleted... nothing.
  const a2 = { ...a, x: 5 };
  const d = rect('d', 60, 0, 10, 10);
  const local = [a2, b, d];
  const b3 = { ...b, fill: 'red' };
  const e = rect('e', 80, 0, 10, 10);
  const remote = [{ ...a }, b3, { ...c }, e];
  const m = M.merge(base, local, remote);
  assert.deepEqual(m.map((o) => o.id), ['a', 'b', 'd', 'e']);
  assert.equal(m[0], a2);
  assert.equal(m[1], b3);
  // Deleted there, changed here: the edit brings it back.
  const m2 = M.merge(base, [a2, b, c], [b, c]);
  assert.deepEqual(m2.map((o) => o.id), ['a', 'b', 'c']);
  // Deleted there, untouched here: stays deleted; a line bound to it lets go.
  const line = { id: 'l', type: 'line', a: { x: 0, y: 0, id: 'a' }, b: { x: 9, y: 9 }, ha: 'none', hb: 'arrow', stroke: 'ink', sw: 2 };
  const m3 = M.merge([a, line], [a, line], [line]);
  assert.deepEqual(m3.map((o) => o.id), ['l']);
  assert.equal(m3[0].a.id, undefined);
  assert.deepEqual([...M.changedIds(base, local)].sort(), ['a', 'c', 'd']);
});

test('clone: new ids, bindings and groups inside the copy follow', () => {
  const a = { ...rect('a', 0, 0, 10, 10), g: 'g1' };
  const b = { ...rect('b', 50, 0, 10, 10), g: 'g1' };
  const l = { id: 'l', type: 'line', a: { x: 0, y: 0, id: 'a' }, b: { x: 90, y: 90, id: 'zz' }, ha: 'none', hb: 'arrow', stroke: 'ink', sw: 2 };
  const [a2, b2, l2] = M.cloneObjects([a, b, l], 10, 20);
  assert.notEqual(a2.id, 'a');
  assert.equal(a2.x, 10);
  assert.equal(a2.g, b2.g);
  assert.notEqual(a2.g, 'g1');
  assert.equal(l2.a.id, a2.id, 'bound to the copy');
  assert.equal(l2.b.id, 'zz', 'binding to an object outside the copy kept');
  assert.ok(/^[a-z0-9]{1,24}$/.test(M.newId()));
});

test('editor helpers: moving lets a line go of objects that stay; resizing text changes width only', () => {
  const a = rect('a', 0, 0, 100, 100);
  const l = { id: 'l', type: 'line', a: { x: 50, y: 50, id: 'a' }, b: { x: 300, y: 50 }, ha: 'none', hb: 'arrow', stroke: 'ink', sw: 2 };
  const get = lookup([a, l]);
  const moved = E.moveObj(l, 10, 0, new Set(['l']), get);
  assert.equal(moved.a.id, undefined);
  near(moved.a.x, 100 + 6 + 10); // its drawn place (outline + gap), moved
  assert.equal(moved.b.x, 310);
  const both = E.moveObj(l, 10, 0, new Set(['l', 'a']), get);
  assert.equal(both.a.id, 'a', 'moving with its shape keeps the binding');
  const t = { id: 't', type: 'text', x: 0, y: 0, w: 100, h: 30, wrap: false, text: R.emptyRich() };
  const box = { x: 0, y: 0, w: 100, h: 30 };
  const r = E.resizeObj(t, box, { x: 0, y: 0, w: 200, h: 90 }, 'se', get);
  assert.deepEqual([r.w, r.h, r.wrap], [200, 30, true]);
  assert.equal(E.resizeObj(t, box, { x: 0, y: 0, w: 100, h: 90 }, 's', get), t);
});
