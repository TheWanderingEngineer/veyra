// Covers: UI-060 (the Quick Wheel's drawing geometry, every action has an icon, the settings data layer validates
// replies)
//
// Run with `npm test` (the TypeScript source is transpiled in memory with the typescript package).
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import ts from 'typescript';

const load = async (path, replace = (s) => s) => {
  const source = replace(readFileSync(new URL(path, import.meta.url), 'utf8'));
  const js = ts.transpileModule(source, {
    compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 },
  }).outputText;
  return import(`data:text/javascript;base64,${Buffer.from(js).toString('base64')}`);
};

const G = await load('../src/pages/wheel/geometry.ts');
const { WHEEL_ICONS } = await load('../src/pages/wheel/icons.ts');
// The data layer without the page bridge (only its pure helpers are tested).
const A = await load('../src/pages/settings/wheelApi.ts', (s) =>
  s.replace("import { api } from './api';", 'const api = { call: async () => ({}) };'));

const near = (a, b, eps = 1e-6) => Math.abs(a - b) < eps;

test('polar: 0 degrees is up, 90 is right (y grows downwards)', () => {
  const up = G.polar(10, 0);
  assert.ok(near(up.x, 0) && near(up.y, -10));
  const right = G.polar(10, 90);
  assert.ok(near(right.x, 10) && near(right.y, 0));
});

test('wedges are centred clockwise from the top and leave a gap between neighbours', () => {
  assert.equal(G.wedgeCenter(0, 8), 0);
  assert.equal(G.wedgeCenter(2, 8), 90);
  assert.equal(G.wedgeCenter(6, 8), 270);
  const [a0, a1] = G.wedgeSpan(0, 8, 3, 100);
  assert.ok(a0 > -22.5 && a1 < 22.5 && near(a0, -a1));
  const [b0] = G.wedgeSpan(1, 8, 3, 100);
  assert.ok(b0 > a1, 'neighbours do not touch');
  assert.deepEqual(G.wedgeSpan(0, 1, 3, 100), [0, 360]);
});

test('the highlight turns the short way round', () => {
  assert.equal(G.nearestRotation(0, 90), 90);
  assert.equal(G.nearestRotation(0, 315), -45);
  assert.equal(G.nearestRotation(-45, 0), 0);
  assert.equal(G.nearestRotation(350, 0), 360);
  assert.equal(G.nearestRotation(720, 45), 765);
});

test('sector paths are closed and finite, with and without rounded corners; a full ring is a donut', () => {
  for (const corner of [0, 7]) {
    const d = G.sectorPath(50, 140, -20, 20, corner);
    assert.match(d, /^M/);
    assert.match(d, /Z$/);
    assert.doesNotMatch(d, /NaN|Infinity/);
  }
  const donut = G.sectorPath(50, 140, 0, 360);
  assert.equal(donut.split('Z').length - 1, 2);
});

test('the selected wedge grown out of the hub: one closed shape from the hub\'s rim, a rim arc', () => {
  // The comfortable ring: hub 47, wedges' fill from 54 to 142 (main.ts: inner + 4 + 3, outer - 4), 8 wedges.
  const [, half] = G.wedgeSpan(0, 8, 3, (51 + 146) / 2);
  const l = G.linkShape(47, 54, 142, half, 7);
  assert.match(l.lit, /^M/);
  assert.match(l.lit, /Z$/);
  assert.equal(l.lit.split('M').length - 1, 1, 'one shape');
  assert.doesNotMatch(l.lit + l.arc, /NaN|Infinity/);
  assert.ok(l.start > 44 && l.start < 47, 'the stem starts just under the hub\'s rim (clear of the Fold mark and a centred label)');
  assert.ok(l.flare >= 54 && l.flare < 60, 'it flares into the wedge at its inner edge');
  const px = (r, deg) => r * deg * (Math.PI / 180);
  assert.ok(px(l.start, l.root) < px(l.flare, l.spread) * 0.5, 'slim at the hub, the wedge\'s width where it meets it (no arrow)');
  assert.ok(l.arcHalf > l.root, 'the lit arc of the rim reaches past the stem\'s root');
  // Drawn pointing up: every point lies above the centre, between the wedge's edges.
  // Points of a path: each command's coordinates (an arc's only its end point, after radii and flags).
  const points = (d) =>
    [...d.matchAll(/([MCLAQ])([^MCLAQZ]*)/g)].flatMap(([, cmd, args]) => {
      const n = args.trim().split(/[\s,]+/).map(Number);
      const xy = cmd === 'A' ? n.slice(5) : n;
      const out = [];
      for (let i = 0; i + 1 < xy.length; i += 2) out.push([xy[i], xy[i + 1]]);
      return out;
    });
  const check = (shape, span) => {
    for (const d of [shape.lit, shape.arc]) {
      for (const [x, y] of points(d)) {
        assert.ok(y < 0, `point ${x},${y} lies above the centre`);
        assert.ok(Math.abs(Math.atan2(x, -y)) * (180 / Math.PI) <= span + 0.01, `point ${x},${y} within the wedge's span`);
        assert.ok(Math.hypot(x, y) <= 142.01, `point ${x},${y} inside the ring`);
      }
    }
  };
  check(l, half);
  // Two to four wide wedges: the flare lands on the inner edge (capped), the shape stays closed and inside the wedge.
  for (const n of [2, 3, 4]) {
    const [, wide] = G.wedgeSpan(0, n, 3, 100);
    const w = G.linkShape(47, 54, 142, wide, 7);
    assert.ok(w.spread <= 24 && w.flare === 54, `${n} wedges: a fillet onto the inner edge`);
    assert.doesNotMatch(w.lit, /NaN|Infinity/);
    check(w, wide);
  }
  // The compact ring (hub 38).
  const c = G.linkShape(38, 45, 112, G.wedgeSpan(0, 8, 3, (42 + 116) / 2)[1], 7);
  assert.doesNotMatch(c.lit, /NaN|Infinity/);
  assert.ok(c.root < c.spread, 'compact: narrower at the hub');
});

test('icons sit nearer the centre than labels, both inside the ring', () => {
  for (const count of [2, 3, 5, 8]) {
    for (let i = 0; i < count; i++) {
      const p = G.itemPosition(i, count, 51, 146, true);
      const ri = Math.hypot(p.icon.x, p.icon.y);
      const rl = Math.hypot(p.label.x, p.label.y);
      assert.ok(ri > 51 && ri < 146 && rl > 51 && rl < 146, `${i}/${count}`);
    }
  }
  const top = G.itemPosition(0, 8, 51, 146, true);
  assert.ok(top.icon.y < top.label.y, 'icon above the label');
});

test('every action of the catalog has an icon (app/features/wheel/core/wheel_model.cc)', () => {
  const model = readFileSync(new URL('../../app/features/wheel/core/wheel_model.cc', import.meta.url), 'utf8');
  const icons = [...model.matchAll(/\{"[a-zA-Z]+", "[^"]+", "([a-z]+)",/g)].map((m) => m[1]);
  assert.ok(icons.length >= 40, `catalog read (${icons.length})`);
  for (const name of icons) assert.ok(WHEEL_ICONS[name], `icon ${name}`);
});

test('settings data layer: replies are validated, labels and moves', () => {
  const s = A.parseWheel({
    enabled: true,
    holdMs: 500,
    activation: 'bogus',
    size: 'compact',
    contexts: { page: { actions: [{ id: 'newTab', on: true, label: 'New tab', icon: 'plus' }, { id: 'newTab', on: false }, { id: '<x>', on: true }], defaults: ['newTab'] } },
  });
  assert.equal(s.activation, 'release');
  assert.equal(s.size, 'compact');
  assert.equal(s.contexts.page.actions.length, 1, 'repeated and malformed ids dropped');
  assert.deepEqual(s.contexts.link.actions, []);
  assert.deepEqual(s.holdChoices, [250, 500, 700, 1000, 1500, 2000]);
  assert.equal(s.fingers, true, 'the trackpad gesture is on unless the reply says false');
  assert.equal(A.parseWheel({ fingers: false }).fingers, false);
  assert.throws(() => A.parseWheel(null));
  assert.equal(A.holdLabel(250), '250 ms');
  assert.equal(A.holdLabel(1000), '1 s');
  assert.equal(A.holdLabel(1500), '1.5 s');
  assert.deepEqual(A.moveItem(['a', 'b', 'c', 'd'], 0, 2), ['b', 'c', 'a', 'd']);
  assert.deepEqual(A.moveItem(['a', 'b', 'c'], 2, 0), ['c', 'a', 'b']);
  assert.deepEqual(A.moveItem(['a', 'b'], 5, 0), ['a', 'b']);
  assert.equal(A.enabledCount([{ on: true }, { on: false }, { on: true }]), 2);
});
