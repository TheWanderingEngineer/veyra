// Covers: NTP-008 (the new tab layouts: the Focus layout's Pomodoro timer, the Agenda's week strip, date lines and
// ISO week), NTP-009 (clock faces: time parts, hand angles that only turn forward, the sweep's start), in
// src/pages/newtab/layouts/model.ts and src/pages/newtab/clock/model.ts.
//
// Run with `npm test` (the TypeScript sources are transpiled in memory with the typescript package).
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { load } from './vault-load.mjs';

const layouts = await load('../src/pages/newtab/layouts/model.ts');
const clock = await load('../src/pages/newtab/clock/model.ts');
const { TIMER_EPOCH } = await load('../src/pages/newtab/config.ts');

const pomodoro = (p = {}) => ({ background: 'midnight', minutes: 25, breakMinutes: 5, until: 0, phase: 'focus', ...p });
const at = (iso) => new Date(iso).getTime();

test('timer: idle, running, done, computed from the wall clock', () => {
  const now = at('2026-12-14T10:00:00Z');
  assert.equal(layouts.timerNow(TIMER_EPOCH * 1000), 0);
  assert.equal(layouts.timerNow(now), Math.floor(now / 1000) - TIMER_EPOCH);

  const idle = layouts.timerView(pomodoro(), now);
  assert.deepEqual(idle, { state: 'idle', phase: 'focus', left: 1500, total: 1500, progress: 0 });

  const start = layouts.startTimer(pomodoro(), 'focus', now);
  assert.deepEqual(start, { phase: 'focus', until: layouts.timerNow(now) + 1500 });
  const running = layouts.timerView(pomodoro(start), now + 300_000);
  assert.equal(running.state, 'running');
  assert.equal(running.left, 1200);
  assert.ok(Math.abs(running.progress - 0.2) < 1e-9);

  // Another tab (or a restart) shows the same countdown: only |until| is stored.
  assert.deepEqual(layouts.timerView(pomodoro(start), now + 300_000), running);
  const done = layouts.timerView(pomodoro(start), now + 1_500_000);
  assert.deepEqual(done, { state: 'done', phase: 'focus', left: 0, total: 1500, progress: 1 });

  const pause = layouts.startTimer(pomodoro({ breakMinutes: 10 }), 'break', now);
  assert.equal(pause.until - layouts.timerNow(now), 600);
  assert.equal(layouts.timerView(pomodoro({ ...pause, breakMinutes: 10 }), now).total, 600);
  assert.deepEqual(layouts.stopTimer(), { phase: 'focus', until: 0 });

  // Shortened while running: never more than full, never negative progress.
  const long = layouts.timerView(pomodoro({ until: layouts.timerNow(now) + 3000, minutes: 25 }), now);
  assert.equal(long.progress, 0);
  // The stored value fits the config's 32-bit range for decades.
  assert.ok(layouts.startTimer(pomodoro({ minutes: 120 }), 'focus', at('2090-01-01T00:00:00Z')).until < 2 ** 31 - 1);
});

test('timer text', () => {
  assert.equal(layouts.formatLeft(1500), '25:00');
  assert.equal(layouts.formatLeft(65), '1:05');
  assert.equal(layouts.formatLeft(9), '0:09');
  assert.equal(layouts.formatLeft(3600), '1:00:00');
  assert.equal(layouts.formatLeft(-4), '0:00');
});

test('week strip: seven days from the locale first day, today marked', () => {
  const sunday = new Date(2026, 11, 13); // Sunday 13 December 2026
  const monday = layouts.weekOf(sunday, 1, 'en-GB');
  assert.equal(monday.length, 7);
  assert.deepEqual(monday.map((d) => d.day), [7, 8, 9, 10, 11, 12, 13]);
  assert.deepEqual(monday.map((d) => d.today), [false, false, false, false, false, false, true]);
  assert.equal(monday[0].name, 'Mon');
  assert.equal(monday[6].key, '2026-12-13');
  const us = layouts.weekOf(sunday, 7, 'en-US');
  assert.deepEqual(us.map((d) => d.day), [13, 14, 15, 16, 17, 18, 19]);
  assert.equal(us[0].today, true);
  // Across a month and a year.
  assert.deepEqual(layouts.weekOf(new Date(2027, 0, 1), 1, 'en-GB').map((d) => d.key), [
    '2026-12-28', '2026-12-29', '2026-12-30', '2026-12-31', '2027-01-01', '2027-01-02', '2027-01-03',
  ]);
  const first = layouts.firstDayOfWeek('en-US');
  assert.ok(first === 7 || first === 1, 'Intl week info (Sunday in the US) or Monday when unknown');
  assert.equal(layouts.firstDayOfWeek('not a locale!!'), 1);
});

test('date lines and the ISO week number', () => {
  const d = layouts.dateLines(new Date(2026, 11, 14), 'en-US');
  assert.equal(d.weekday, 'Monday');
  assert.equal(d.date, 'December 14');
  assert.equal(d.week, 51);
  assert.equal(layouts.dateLines(new Date(2027, 0, 1), 'en-US').week, 53); // 2026 has 53 ISO weeks
  assert.equal(layouts.dateLines(new Date(2026, 0, 1), 'en-US').week, 1);
  assert.equal(layouts.dateLines(new Date(2025, 11, 29), 'en-US').week, 1); // Monday of 2026's week 1
});

test('clock faces: time parts in 12 and 24 hours', () => {
  const d = new Date(2026, 11, 14, 9, 5, 7);
  const h24 = clock.timeParts(d, true, true);
  assert.equal(h24.hh, '09');
  assert.equal(h24.mm, '05');
  assert.equal(h24.ss, '07');
  assert.equal(h24.period, '');
  const pm = clock.timeParts(new Date(2026, 11, 14, 21, 5, 7), false);
  assert.match(pm.hh, /^9$|^09$/);
  assert.notEqual(pm.period, '');
  assert.equal(clock.timeParts(new Date(2026, 11, 14, 0, 0, 0), true, true).hh, '00');
});

test('clock faces: hands, forward-only turns and the sweep start', () => {
  assert.deepEqual(clock.handAngles(new Date(2026, 0, 1, 3, 0, 0)), { hour: 90, minute: 0, second: 0 });
  assert.deepEqual(clock.handAngles(new Date(2026, 0, 1, 15, 30, 15)), { hour: 105, minute: 180, second: 90 });
  // From 354° (minute 59) to 0°: one step forward to 360°, never a turn back.
  assert.equal(clock.forward(354, 0), 360);
  assert.equal(clock.forward(360, 6), 366);
  assert.equal(clock.forward(90, 90), 90);
  assert.equal(clock.forward(720 + 354, 0), 1080);
  assert.equal(clock.sweepOffset(new Date(2026, 0, 1, 1, 2, 42, 500)), 42.5);
  const pose = clock.previewTime();
  assert.deepEqual([pose.getHours(), pose.getMinutes(), pose.getSeconds()], [10, 9, 30]);
});
