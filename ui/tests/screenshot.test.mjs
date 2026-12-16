// Covers: PG-007 (the screenshot tool's arithmetic: regions, the overlay → picture pixel mapping on HiDPI screens,
// the size readout, the editor's steps (crop composition, minimum drags, arrow heads, redaction block size), the
// base64 helpers for large pictures and the init reply check; src/pages/screenshot/shot.ts)
//
// Run with `npm test` (the TypeScript source is transpiled in memory with the typescript package).
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import ts from 'typescript';

const source = readFileSync(new URL('../src/pages/screenshot/shot.ts', import.meta.url), 'utf8');
const js = ts.transpileModule(source, { compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 } }).outputText;
const S = await import(`data:text/javascript;base64,${Buffer.from(js).toString('base64')}`);

test('a region from a drag in any direction, clipped to the view', () => {
  assert.deepEqual(S.fromPoints(50, 40, 10, 100), { x: 10, y: 40, width: 40, height: 60 });
  assert.deepEqual(S.clip({ x: -5, y: 10, width: 30, height: 500 }, 100, 200), { x: 0, y: 10, width: 25, height: 190 });
  assert.deepEqual(S.clip({ x: 150, y: 10, width: 30, height: 5 }, 100, 200), { x: 100, y: 10, width: 0, height: 5 });
});

test('overlay CSS px map to whole picture pixels, rounded outwards (HiDPI)', () => {
  // A 1280x720 view captured at 1.5x: 1920x1080.
  assert.deepEqual(S.toImagePixels({ x: 10.2, y: 20.7, width: 100, height: 50 }, 1280, 720, 1920, 1080), { x: 15, y: 31, width: 151, height: 76 });
  // 2x Retina, exact.
  assert.deepEqual(S.toImagePixels({ x: 10, y: 20, width: 100, height: 50 }, 1280, 720, 2560, 1440), { x: 20, y: 40, width: 200, height: 100 });
  // Never past the picture.
  assert.deepEqual(S.toImagePixels({ x: 1200, y: 700, width: 500, height: 500 }, 1280, 720, 1280, 720), { x: 1200, y: 700, width: 80, height: 20 });
  assert.deepEqual(S.toImagePixels({ x: 0, y: 0, width: 10, height: 10 }, 0, 0, 10, 10), { x: 0, y: 0, width: 0, height: 0 });
  assert.equal(S.sizeLabel(1919.6, 1080), '1920 × 1080');
});

test('an element fully on screen is cut from the frozen picture', () => {
  assert.ok(S.inside({ x: 0, y: 0, width: 100, height: 50 }, 100, 50));
  assert.ok(!S.inside({ x: 0, y: -40, width: 100, height: 50 }, 100, 50));
  assert.ok(!S.inside({ x: 0, y: 10, width: 100, height: 900 }, 100, 50));
});

test('editor steps: crops narrow each other, tiny drags are clicks, undo is dropping the last step', () => {
  const steps = [
    S.stepFrom('crop', 10, 10, 210, 110, 4),
    S.stepFrom('box', 20, 20, 60, 60, 4),
    S.stepFrom('crop', 0, 0, 100, 1000, 4),
  ];
  assert.ok(steps.every(Boolean));
  assert.deepEqual(S.cropOf(steps, 400, 300), { x: 10, y: 10, width: 90, height: 100 });
  assert.deepEqual(S.cropOf(steps.slice(0, 1), 400, 300), { x: 10, y: 10, width: 200, height: 100 });
  assert.deepEqual(S.cropOf([], 400, 300), { x: 0, y: 0, width: 400, height: 300 });
  // A crop outside the current one is ignored (nothing left).
  assert.deepEqual(S.cropOf([...steps, S.stepFrom('crop', 300, 250, 390, 290, 4)], 400, 300), { x: 10, y: 10, width: 90, height: 100 });
  assert.equal(S.stepFrom('box', 5, 5, 7, 40, 4), null);
  assert.equal(S.stepFrom('arrow', 5, 5, 6, 6, 4), null);
  assert.deepEqual(S.stepFrom('arrow', 5, 5, 50, 5, 4), { tool: 'arrow', x0: 5, y0: 5, x1: 50, y1: 5 });
});

test('arrow heads point along the arrow; redaction and line sizes follow the screen density', () => {
  const [tip, a, b] = S.arrowHead(0, 0, 100, 0, 10);
  assert.deepEqual(tip, [100, 0]);
  assert.ok(a[0] < 100 && b[0] < 100 && Math.sign(a[1]) === -Math.sign(b[1]));
  assert.equal(S.redactBlock(1), 12);
  assert.equal(S.redactBlock(2), 24);
  assert.equal(S.strokeWidth(1), 3);
  assert.equal(S.strokeWidth(2), 6);
});

test('base64 round trip of a large picture', () => {
  const bytes = new Uint8Array(300_000).map((_, i) => (i * 31) & 255);
  const b64 = S.toBase64(bytes);
  assert.equal(b64, Buffer.from(bytes).toString('base64'));
  assert.deepEqual(S.fromBase64(b64), bytes);
});

test('the init reply is checked', () => {
  assert.equal(S.parseInit(null), null);
  assert.equal(S.parseInit({ png: '', width: 1, height: 1, viewWidth: 1, viewHeight: 1 }), null);
  assert.equal(S.parseInit({ png: 'x', width: 0, height: 1, viewWidth: 1, viewHeight: 1 }), null);
  const ok = S.parseInit({ png: 'x', width: 2560, height: 1440, viewWidth: 1280, viewHeight: 720, zoom: 1.25, name: 'Shot', vault: true });
  assert.equal(ok.zoom, 1.25);
  assert.equal(ok.vault, true);
  assert.equal(ok.private, false);
  assert.equal(S.parseInit({ png: 'x', width: 2, height: 2, viewWidth: 1, viewHeight: 1, zoom: 'big' }).zoom, 1);
});
