// Covers: AMB-006 (custom YouTube sources in the ambient UI: parsing of the bridge's replies, times as typed, the
// status line of a source, the position between two state events) — src/components/ambient/model.ts and youtube.ts.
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
const y = await load('../src/components/ambient/youtube.ts');

const THUMB = 'data:image/jpeg;base64,/9j/4AAQ';
const source = (over = {}) => ({
  id: 3,
  videoId: 'jNQXAC9IVRw',
  name: 'Zoo',
  title: 'Me at the zoo',
  duration: 19,
  thumb: THUMB,
  url: 'https://evil.example/',
  options: { loop: 'section', start: 1, a: 2, b: 5, speed: 1.25, fadeInMs: 500, fadeOutMs: 0, fadeLoop: false },
  ...over,
});

test('parseMix reads YouTube layers and drops malformed ones', () => {
  const mix = m.parseMix({
    master: 0.5,
    layers: [{ sound: 'rain', volume: 0.6 }],
    yt: [
      { source: 3, volume: 0.4, muted: true, solo: false },
      { source: 3, volume: 0.9 }, // Duplicate.
      { source: '4', volume: 0.5 }, // Ids are numbers.
      { source: 0, volume: 0.5 },
      { source: 7, volume: 9, solo: 'yes' },
      'x',
    ],
  });
  assert.deepEqual(mix.yt, [
    { source: '3', volume: 0.4, muted: true, solo: false },
    { source: '7', volume: 1, muted: false, solo: false },
  ]);
  assert.deepEqual(m.parseMix({ master: 1 }).yt, []);
  assert.deepEqual(m.parseMix(null), { master: 0.8, layers: [], yt: [] });
});

test('parseLibrary validates sources and never trusts their link', () => {
  const lib = m.parseLibrary({
    youtube: [
      source(),
      source({ id: 4, videoId: 'short' }),
      source({ id: 5, videoId: 'jNQXAC9IVR<' }),
      source({ id: 'x' }),
      source({ id: 6, name: '', title: '', thumb: 'https://example.com/a.jpg', duration: -5, options: { loop: 'sideways', speed: 99 } }),
      source({ id: 7, thumb: 'data:text/html;base64,PHNjcmlwdD4=' }),
      null,
    ],
  });
  assert.equal(lib.youtube.length, 3);
  const [a, b, c] = lib.youtube;
  assert.equal(a.id, '3');
  assert.equal(a.url, 'https://www.youtube.com/watch?v=jNQXAC9IVRw'); // Built from the id, not taken from the reply.
  assert.equal(a.thumb, THUMB);
  assert.deepEqual(a.options, { loop: 'section', start: 1, a: 2, b: 5, speed: 1.25, fadeInMs: 500, fadeOutMs: 0, fadeLoop: false });
  assert.equal(b.name, 'YouTube video');
  assert.equal(b.thumb, ''); // Only image data: URLs are shown.
  assert.equal(b.duration, 0);
  assert.deepEqual(b.options, { loop: 'all', start: 0, a: 0, b: 0, speed: 2, fadeInMs: 1500, fadeOutMs: 1500, fadeLoop: true });
  assert.equal(c.thumb, '');
  assert.deepEqual(m.parseLibrary({}).youtube, []);
});

test('parseState reads the players of the YouTube layers', () => {
  const s = m.parseState({
    playing: true,
    mix: { master: 1, layers: [], yt: [{ source: 3, volume: 0.6 }] },
    youtube: [
      { source: 3, status: 'playing', error: '', message: '', position: 12.5, duration: 19, speed: 1.25, at: 1000 },
      { source: 4, status: 'dancing', error: 'embed-disabled', message: 'Not allowed.', position: -1, speed: 0 },
      { status: 'playing' },
    ],
  });
  assert.equal(s.youtube.length, 2);
  assert.deepEqual(s.youtube[0], { source: '3', status: 'playing', error: '', message: '', position: 12.5, duration: 19, speed: 1.25, at: 1000 });
  assert.equal(s.youtube[1].status, 'idle');
  assert.equal(s.youtube[1].position, 0);
  assert.equal(s.youtube[1].speed, 0.25);
  assert.deepEqual(m.parseState({}).youtube, []);
  // A mix of YouTube sources only is a mix.
  assert.equal(m.mixTitle(s), 'Custom mix');
  assert.equal(m.mixTitle(m.parseState({})), 'Choose sounds');
});

test('formatTime and parseTime', () => {
  assert.equal(y.formatTime(0), '0:00');
  assert.equal(y.formatTime(75.9), '1:15');
  assert.equal(y.formatTime(3723), '1:02:03');
  assert.equal(y.formatTime(-4), '0:00');
  for (const [text, seconds] of [
    ['', 0], ['  ', 0], ['90', 90], ['1:30', 90], ['01:30', 90], ['1:02:03', 3723], ['1:30.5', 90.5], ['12.25', 12.3],
    ['1m30s', 90], ['30s', 30], ['1m', 60], ['2h', 7200], ['1h2m3s', 3723], ['1M30', 90],
  ]) {
    assert.equal(y.parseTime(text), seconds, text);
  }
  for (const bad of ['abc', '1:75', '1:2:3:4', '-5', '1:', ':30', 's', '99h', '1e3']) {
    assert.equal(y.parseTime(bad), null, bad);
  }
});

test('positionAt moves on while playing, at the source\'s speed', () => {
  const playing = { source: '3', status: 'playing', error: '', message: '', position: 10, duration: 19, speed: 1.5, at: 1000 };
  assert.equal(y.positionAt(playing, 1000), 10);
  assert.equal(y.positionAt(playing, 3000), 13);
  assert.equal(y.positionAt(playing, 500), 10); // A clock that is behind never moves it back.
  assert.equal(y.positionAt(playing, 60000), 19); // Never past the end.
  assert.equal(y.positionAt({ ...playing, status: 'paused' }, 9000), 10);
  assert.equal(y.positionAt({ ...playing, duration: 0 }, 61000), 100); // A live stream has no end.
  assert.equal(y.positionAt(undefined, 5), 0);
});

test('sourceLine says what a source does', () => {
  const [src] = m.parseLibrary({ youtube: [source()] }).youtube;
  const st = (over) => ({ source: '3', status: 'playing', error: '', message: '', position: 3, duration: 19, speed: 1, at: 1000, ...over });
  // Not in the mix: its length and how it loops.
  assert.equal(y.sourceLine(src, undefined, false, 0), '0:19 · Loops 0:02-0:05 · 1.25×');
  assert.equal(y.sourceLine(src, st({}), true, 2000), '0:04 / 0:19');
  assert.equal(y.sourceLine(src, st({ status: 'loading', position: 0 }), true, 2000), 'Starting…');
  assert.equal(y.sourceLine(src, st({ status: 'buffering' }), true, 2000), 'Buffering… 0:03 / 0:19');
  assert.equal(y.sourceLine(src, st({ status: 'ended' }), false, 2000), 'Ended');
  assert.equal(y.sourceLine(src, st({ status: 'paused' }), false, 2000), 'Paused at 0:03');
  // Playing reported, but the whole player is paused (fading out).
  assert.equal(y.sourceLine(src, st({}), false, 2000), 'Paused at 0:03');
  assert.equal(y.sourceLine(src, st({ status: 'error', error: 'embed-disabled', message: 'Not allowed here.' }), true, 0), 'Not allowed here.');
  assert.match(y.sourceLine(src, st({ status: 'error', message: '' }), true, 0), /could not play/);
  const [live] = m.parseLibrary({ youtube: [source({ duration: 0, options: { loop: 'off' } })] }).youtube;
  assert.equal(y.sourceLine(live, undefined, false, 0), 'Live · Plays once');
  assert.equal(y.loopText({ ...src.options, loop: 'all', speed: 1 }, 19), 'Loops');
  assert.equal(y.loopText({ ...src.options, b: 0, speed: 1 }, 19), 'Loops 0:02-0:19');
  assert.equal(y.loopText({ ...src.options, b: 0, speed: 1 }, 0), 'Loops 0:02-end');
});

test('errorText and looksLikeYoutubeLink', () => {
  assert.equal(y.errorText(new Error('ambient.addYoutube failed (422): The owner does not allow it.')), 'The owner does not allow it.');
  assert.equal(y.errorText(new Error('plain')), 'plain');
  assert.equal(y.errorText('text'), 'text');
  for (const ok of ['https://www.youtube.com/watch?v=jNQXAC9IVRw', 'youtu.be/jNQXAC9IVRw', ' https://music.youtube.com/watch?v=x ', 'm.youtube.com/shorts/abc']) {
    assert.equal(y.looksLikeYoutubeLink(ok), true, ok);
  }
  for (const no of ['', 'jNQXAC9IVRw', 'https://example.com/watch?v=x', 'https://youtube.com.evil.example/x', 'youtube.com', 'https://youtu.be/']) {
    assert.equal(y.looksLikeYoutubeLink(no), false, no);
  }
});
