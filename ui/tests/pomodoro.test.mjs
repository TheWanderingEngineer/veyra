// Covers: WRK-006 (the Pomodoro page's logic, ui/src/pages/pomodoro/model.ts: the document's data checked and
// filled, time left from timestamps, start/pause/skip/reset, the end of a phase and "long break every N",
// auto-start, the title, today's sessions, totals and the day strip)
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

const m = await load('../src/pages/pomodoro/model.ts');
const MIN = 60_000;
// 10:00 local time today.
const T0 = (() => {
  const d = new Date();
  d.setHours(10, 0, 0, 0);
  return d.getTime();
})();

test('parseData fills defaults and drops what is wrong', () => {
  const d = m.parseData(null);
  assert.equal(d.settings.focus, 25);
  assert.equal(d.run.state, 'idle');
  const p = m.parseData({
    settings: { focus: 500, short: 0, long: 'x', every: 3.4, mood: 'neon', volume: 3, sounds: { start: 'custom', break: 'bowl', end: 42 }, tick: 'yes' },
    run: { phase: 'long', state: 'running' }, // Running without an end: idle.
    log: [{ kind: 'focus', start: T0, end: T0 + 25 * MIN, ms: 25 * MIN, full: true }, { kind: 'nap', start: 1, end: 2 }, { kind: 'short', start: 5, end: 1 }],
    custom: { name: 'x', b64: 'not base64!' },
  });
  assert.equal(p.settings.focus, 180);
  assert.equal(p.settings.short, 1);
  assert.equal(p.settings.long, 15);
  assert.equal(p.settings.every, 3);
  assert.equal(p.settings.mood, 'ember');
  assert.equal(p.settings.volume, 1);
  assert.equal(p.settings.sounds.start, 'soft', 'no custom sound: "Your sound" falls back');
  assert.equal(p.settings.sounds.break, 'bowl');
  assert.equal(p.settings.sounds.end, 'chime');
  assert.equal(p.settings.tick, false);
  assert.deepEqual(p.run, m.idleRun('long'));
  assert.equal(p.log.length, 1);
  assert.equal(p.custom, null);
  const c = m.parseData({ custom: { name: 'Gong', type: 'audio/ogg', b64: 'T2dnUw==' }, settings: { sounds: { end: 'custom' } } });
  assert.equal(c.custom.name, 'Gong');
  assert.equal(c.settings.sounds.end, 'custom');
  assert.equal(m.parseData({ custom: { b64: 'A'.repeat(3_000_000) } }).custom, null, 'over 2 MB');
});

test('time left comes from timestamps: start, pause, resume', () => {
  let d = m.defaultData();
  assert.equal(m.remaining(d, T0), 25 * MIN);
  d = m.start(d, T0);
  assert.equal(d.run.state, 'running');
  assert.equal(d.run.endMs, T0 + 25 * MIN);
  assert.equal(m.remaining(d, T0 + 10 * MIN), 15 * MIN);
  assert.ok(Math.abs(m.progress(d, T0 + 5 * MIN) - 0.2) < 1e-9);
  d = m.pause(d, T0 + 10 * MIN);
  assert.equal(d.run.state, 'paused');
  assert.equal(m.remaining(d, T0 + 60 * MIN), 15 * MIN, 'paused: the time stands still');
  d = m.toggle(d, T0 + 30 * MIN);
  assert.equal(d.run.endMs, T0 + 45 * MIN);
  assert.equal(d.run.startMs, T0, 'the session keeps its first start');
  assert.equal(m.isDue(d, T0 + 45 * MIN - 1), false, 'never early');
  assert.equal(m.isDue(d, T0 + 45 * MIN), true);
  assert.equal(m.isDue(d, T0 + 45 * MIN - 15, 20), true, 'the browser alarm: a few ms of grace');
});

test('the end of focus: a short break, a long one every N, auto-start, the log', () => {
  let d = m.parseData({ settings: { every: 2, autoBreak: true, autoFocus: false } });
  d = m.start(d, T0);
  // The alarm comes 2 s late: the break starts when focus ended.
  d = m.advance(d, T0 + 25 * MIN + 2000, true);
  assert.equal(d.run.phase, 'short');
  assert.equal(d.run.state, 'running');
  assert.equal(d.run.endMs, T0 + 30 * MIN);
  assert.equal(d.run.cycle, 1);
  assert.deepEqual(d.log.at(-1), { kind: 'focus', start: T0, end: T0 + 25 * MIN, ms: 25 * MIN, full: true });
  d = m.advance(d, T0 + 30 * MIN, true);
  assert.equal(d.run.phase, 'focus');
  assert.equal(d.run.state, 'idle', 'autoFocus off');
  d = m.advance(m.start(d, T0 + 31 * MIN), T0 + 56 * MIN, true);
  assert.equal(d.run.phase, 'long', 'every 2nd focus: a long break');
  assert.equal(d.run.cycle, 2);
  d = m.advance(d, T0 + 71 * MIN, true);
  assert.equal(d.run.phase, 'focus');
  assert.equal(d.run.cycle, 0, 'a long break starts the count again');
  assert.equal(d.log.length, 4);
});

test('skip and reset: kept in the log after a minute, the task carried on', () => {
  let d = m.start(m.defaultData(), T0);
  d = { ...d, run: { ...d.run, task: 'Write the report' } };
  const early = m.advance(d, T0 + 30_000, false);
  assert.equal(early.log.length, 0, 'under a minute: not kept');
  assert.equal(early.run.phase, 'short');
  assert.equal(early.run.cycle, 0, 'not counted');
  assert.equal(early.run.state, 'idle', 'a skip never starts the next phase');
  const later = m.advance(d, T0 + 10 * MIN, false);
  assert.equal(later.log[0].ms, 10 * MIN);
  assert.equal(later.log[0].full, false);
  assert.equal(later.log[0].task, 'Write the report');
  assert.equal(later.run.cycle, 1);
  assert.equal(later.run.task, 'Write the report');
  const r = m.reset(d, T0 + 5 * MIN);
  assert.equal(r.run.state, 'idle');
  assert.equal(r.run.phase, 'focus');
  assert.equal(r.log.length, 1);
  const c = m.choose(m.defaultData(), 'long', T0);
  assert.equal(c.run.phase, 'long');
  assert.equal(m.remaining(c, T0), 15 * MIN);
});

test('the title and the time format', () => {
  assert.equal(m.fmt(25 * MIN), '25:00');
  assert.equal(m.fmt(754_000), '12:34');
  assert.equal(m.fmt(1), '0:01');
  assert.equal(m.fmt(0), '0:00');
  assert.equal(m.fmt(90 * MIN), '1:30:00');
  assert.equal(m.fmtSpan(100 * MIN), '1h 40m');
  assert.equal(m.fmtSpan(25 * MIN), '25m');
  const d = m.start(m.defaultData(), T0);
  assert.equal(m.titleFor(d, T0 + 25 * MIN - 754_000, 'Deep work'), '12:34 · Focus');
  assert.equal(m.titleFor(m.pause(d, T0 + MIN), T0 + 5 * MIN, 'Deep work'), '24:00 · Paused');
  assert.equal(m.titleFor(m.defaultData(), T0, 'Deep work'), 'Deep work');
  assert.equal(m.ringSlot('focus'), 'break');
  assert.equal(m.ringSlot('long'), 'end');
});

test('today: sessions, totals and the day strip', () => {
  const yesterday = { kind: 'focus', start: T0 - 86_400_000, end: T0 - 86_400_000 + 25 * MIN, ms: 25 * MIN, full: true };
  const log = [
    yesterday,
    { kind: 'focus', start: T0, end: T0 + 25 * MIN, ms: 25 * MIN, full: true },
    { kind: 'short', start: T0 + 25 * MIN, end: T0 + 30 * MIN, ms: 5 * MIN, full: true },
    { kind: 'focus', start: T0 + 30 * MIN, end: T0 + 42 * MIN, ms: 12 * MIN, full: false },
  ];
  const today = m.todaySessions(log, T0 + 60 * MIN);
  assert.equal(today.length, 3);
  assert.deepEqual(m.totals(today), { focusMs: 37 * MIN, breakMs: 5 * MIN, sessions: 1 });
  const s = m.dayStrip(today, T0 + 60 * MIN, null);
  const day = m.startOfDay(T0);
  assert.equal(s.from, day + 8 * 3_600_000, 'from 8:00');
  assert.equal(s.to, day + 18 * 3_600_000, 'to 18:00 at least');
  assert.equal(s.hours.length, 11);
  assert.equal(s.blocks.length, 3);
  assert.ok(Math.abs(s.blocks[0].left - 0.2) < 1e-9, '10:00 is 20 % into 8:00..18:00');
  assert.ok(s.now > 0.2 && s.now < 0.35);
  // A live session is drawn too; a night owl's strip ends after now.
  const late = T0 + 13 * 3_600_000; // 23:00
  const run = m.start(m.defaultData(), late - 5 * MIN);
  const live = m.liveSession(run, late);
  assert.equal(live.ms, 5 * MIN);
  const s2 = m.dayStrip([], late, live);
  assert.equal(s2.to, day + 24 * 3_600_000);
  assert.equal(s2.blocks[0].s, null);
  // The log keeps 14 days.
  assert.equal(m.trimLog([{ ...yesterday, start: T0 - 20 * 86_400_000, end: T0 - 20 * 86_400_000 + 1 }, ...log], T0).length, 4);
});

test('actions from outside the page (applyAction, for the browser)', () => {
  const d = m.defaultData();
  const running = m.applyAction(d, 'start', T0);
  assert.equal(running.run.state, 'running');
  assert.equal(running.run.endMs, T0 + 25 * MIN);
  assert.equal(m.applyAction(running, 'start', T0 + MIN), running, 'start while running changes nothing');
  const paused = m.applyAction(running, 'pause', T0 + 5 * MIN);
  assert.equal(paused.run.state, 'paused');
  assert.equal(paused.run.leftMs, 20 * MIN);
  assert.equal(m.applyAction(paused, 'pause', T0 + 6 * MIN), paused, 'pause while paused changes nothing');
  assert.equal(m.applyAction(paused, 'toggle', T0 + 6 * MIN).run.endMs, T0 + 26 * MIN, 'toggle resumes');
  const skipped = m.applyAction(running, 'skip', T0 + 10 * MIN);
  assert.equal(skipped.run.phase, 'short');
  assert.equal(skipped.run.state, 'idle');
  assert.equal(skipped.log.length, 1, 'a skip after ten minutes is logged');
  assert.equal(m.applyAction(d, 'skip', T0), d, 'skip does nothing while idle');
  assert.equal(m.applyAction(running, 'reset', T0 + 2 * MIN).run.state, 'idle');
  assert.equal(m.applyAction(running, 'explode', T0), running, 'unknown actions change nothing');
});
