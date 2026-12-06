// Covers: mirrored tab groups (docs/bridge/sharedgroups.md): status reply validation, when "Mirror on all devices"
// is offered, the wording of the group header's mark; the Settings → Sync data type.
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

const m = await load('../src/components/sharedgroups/model.ts');

test('status replies are validated', () => {
  assert.deepEqual(m.parseStatus(null), m.NO_MIRROR);
  assert.deepEqual(m.parseStatus('x'), m.NO_MIRROR);
  assert.deepEqual(m.parseStatus({ available: 'yes', syncing: true }), m.NO_MIRROR);
  assert.deepEqual(m.parseStatus({ available: true, syncing: true, count: 3, max: 10 }), {
    available: true,
    syncing: true,
    count: 3,
    max: 10,
  });
  // Odd numbers are clamped, wrong types read as 0 / false.
  assert.deepEqual(m.parseStatus({ available: true, syncing: 1, count: -4, max: 1e9 }), {
    available: true,
    syncing: false,
    count: 0,
    max: 1000,
  });
  assert.equal(m.parseStatus({ available: true, count: 2.5, max: '10' }).count, 0);
});

test('mirroring is offered while there is room', () => {
  assert.equal(m.canMirror({ available: true, syncing: true, count: 9, max: 10 }), true);
  assert.equal(m.canMirror({ available: true, syncing: true, count: 10, max: 10 }), false);
  assert.equal(m.canMirror(m.NO_MIRROR), false);
});

test('the mark says whether the group syncs', () => {
  assert.match(m.markText({ available: true, syncing: true, count: 1, max: 10 }), /Mirrored on all your devices/);
  assert.match(m.markText({ available: true, syncing: false, count: 1, max: 10 }), /paused/);
});

test('Settings → Sync lists mirrored tab groups as a data type', () => {
  const src = readFileSync(new URL('../src/pages/settings/syncApi.ts', import.meta.url), 'utf8');
  assert.match(src, /\{ id: 'sharedgroups', label: 'Mirrored tab groups' \}/);
});
