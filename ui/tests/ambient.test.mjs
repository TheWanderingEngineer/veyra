// Covers: AMB-002 (mini-player state and status line), AMB-004 (mix and library parsing), AMB-007 (sleep timer
// countdown), AMB-008 (ducking status) — the data layer src/components/ambient/model.ts.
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

const m = await load('../src/components/ambient/model.ts');

test('parseState validates every field', () => {
  const s = m.parseState({
    playing: true,
    pausedBy: 'nonsense',
    mix: { master: 3, layers: [{ sound: 'rain', volume: 0.6 }, { sound: 'rain', volume: 0.1 }, { volume: 1 }, 'x'] },
    source: 'preset:focus',
    name: 'Focus',
    ducked: true,
    timer: { endsAt: 120000, minutes: 30 },
    showButton: false,
  });
  assert.equal(s.playing, true);
  assert.equal(s.pausedBy, '');
  assert.deepEqual(s.mix, { master: 1, layers: [{ sound: 'rain', volume: 0.6 }], yt: [] });
  assert.equal(s.name, 'Focus');
  assert.deepEqual(s.timer, { endsAt: 120000, minutes: 30 });
  assert.equal(s.showButton, false);
  const empty = m.parseState(null);
  assert.equal(empty.playing, false);
  assert.equal(empty.timer, null);
  assert.equal(empty.showButton, true);
  assert.deepEqual(empty.mix.layers, []);
});

test('parseLibrary keeps well-formed sounds, presets and saved mixes', () => {
  const lib = m.parseLibrary({
    sounds: [{ id: 'rain', name: 'Rain', group: 'nature' }, { name: 'no id' }],
    presets: [{ id: 'focus', name: 'Focus', mix: { master: 0.8, layers: [{ sound: 'pink', volume: 0.4 }] } }, { id: 'x' }],
    mixes: [{ id: 3, name: 'Mine', mix: {} }, { id: '4', name: 'String id' }, { id: 0, name: 'Zero' }],
  });
  assert.deepEqual(lib.sounds, [{ id: 'rain', name: 'Rain', group: 'nature' }]);
  assert.equal(lib.presets.length, 1);
  assert.equal(lib.presets[0].mix.layers[0].sound, 'pink');
  assert.deepEqual(lib.mixes.map((x) => x.id), ['3']);
});

test('parseSettings clamps to the documented ranges', () => {
  const s = m.parseSettings({ duckMode: 'pause', duckLevel: 95, fadeInMs: 500, fadeOutMs: -1, timerFadeSec: 60 });
  assert.equal(s.duckMode, 'pause');
  assert.equal(s.duckLevel, 20); // Out of range: default.
  assert.equal(s.fadeInMs, 500);
  assert.equal(s.fadeOutMs, 1500);
  assert.equal(s.timerFadeSec, 60);
  assert.equal(s.showButton, true);
  assert.equal(s.startOnLaunch, false);
  assert.throws(() => m.parseSettings('nope'));
});

test('status line and title', () => {
  const base = m.parseState({ playing: true, mix: { master: 1, layers: [{ sound: 'rain', volume: 1 }] } });
  assert.equal(m.statusText(base, 0), 'Playing');
  assert.equal(m.mixTitle(base), 'Custom mix');
  assert.equal(m.statusText({ ...base, ducked: true }, 0), 'Lowered while a tab plays sound');
  assert.equal(m.statusText({ ...base, timer: { endsAt: 30 * 60000, minutes: 30 } }, 61_000), 'Stops in 29 min');
  assert.equal(m.statusText({ ...base, playing: false, pausedBy: 'ducking' }, 0), 'Paused while a tab plays sound');
  assert.equal(m.statusText({ ...base, playing: false, pausedBy: 'timer' }, 0), 'Stopped by the sleep timer');
  assert.equal(m.statusText({ ...base, error: 'No audio output device' }, 0), 'No audio output device');
  assert.equal(m.mixTitle({ ...base, name: 'Focus' }), 'Focus');
  assert.equal(m.mixTitle(m.parseState({})), 'Choose sounds');
});

test('minutes formatting and countdown', () => {
  assert.equal(m.formatMinutes(45), '45 min');
  assert.equal(m.formatMinutes(60), '1 h');
  assert.equal(m.formatMinutes(90), '1 h 30 min');
  assert.equal(m.minutesLeft(null, 0), 0);
  assert.equal(m.minutesLeft({ endsAt: 1000, minutes: 1 }, 5000), 0);
  assert.equal(m.minutesLeft({ endsAt: 60001, minutes: 1 }, 0), 1);
  assert.equal(m.minutesLeft({ endsAt: 30 * 60000 + 200, minutes: 30 }, 0), 30);
  assert.equal(m.minutesLeft({ endsAt: 62000, minutes: 1 }, 0), 2);
});

test('every catalog sound has an icon and a short label', () => {
  for (const id of ['rain', 'storm', 'wind', 'waves', 'stream', 'crickets', 'fire', 'fan', 'white', 'pink', 'brown']) {
    assert.ok(m.SOUND_ICONS[id]?.length, id);
    assert.ok(m.SHORT[id], id);
  }
});

test('throttle sends the first call at once and the latest one after the pause', async () => {
  const calls = [];
  const t = m.throttle((v) => calls.push(v), 30);
  t(1);
  t(2);
  t(3);
  assert.deepEqual(calls, [1]);
  await new Promise((r) => setTimeout(r, 60));
  assert.deepEqual(calls, [1, 3]);
});
