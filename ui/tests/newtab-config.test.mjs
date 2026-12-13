// Covers: NTP-003 (new tab styles, backgrounds and appearance options), NTP-004 (widget toggles): the page's parsing
// and validation of newtab.getConfig replies in src/pages/newtab/config.ts, patches, the text-color choice over
// backgrounds and the wallpaper data: URL check. Live (video) backgrounds as config values and the background sync
// switch (NTP-003). The layouts of NTP-008 and the clock faces of NTP-009: their keys, defaults and how a reply from an
// older or newer browser is read.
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

const cfg = await load('../src/pages/newtab/config.ts');
const {
  ANIMATED_BACKGROUNDS,
  BACKGROUNDS,
  CLOCK_FACES,
  DIGITAL_FACES,
  ANALOG_FACES,
  STATIC_BACKGROUNDS,
  STYLES,
  TIMER_EPOCH,
  applyPatch,
  dayStamp,
  defaultConfig,
  inkFor,
  isAnimated,
  isLive,
  motionSpeed,
  parseConfig,
  wallpaperUrl,
} = cfg;

test('parseConfig: anything that is not an object gives the defaults', () => {
  for (const raw of [null, undefined, 42, 'x', [], true]) assert.deepEqual(parseConfig(raw), defaultConfig());
});

test('parseConfig: a full valid reply round-trips', () => {
  const full = {
    style: 'clock',
    clock24h: false,
    greetingName: 'Ada',
    recentlyClosed: true,
    syncBackground: false,
    search: { rows: 4, density: 'compact', shortcuts: false, topSites: false, background: 'aurora' },
    minimal: { background: 'linen' },
    clock: {
      rows: 3,
      density: 'compact',
      shortcuts: true,
      topSites: false,
      background: 'image',
      seconds: true,
      greeting: false,
      weight: 'bold',
      size: 'small',
    },
    layout: { align: 'center', searchBox: 'glass' },
    backdrop: { dim: 35, blur: 12, brightness: 80, motion: 'slow', text: 'dark', imageTone: 'light' },
    tiles: { shape: 'circle', labels: false },
    widgets: { focus: true, quote: true, readingList: false, meters: true },
    focus: { text: 'Ship it', done: true, day: 20261123 },
    clockFace: 'railway',
    clockDate: false,
    pomodoro: { background: 'live:rainy-window', minutes: 50, breakMinutes: 10, until: 1_000_000, phase: 'break' },
    dashboard: { background: 'none', shortcuts: false, topSites: false, greeting: false },
    zen: { background: 'image', time: false, search: false, shortcuts: true },
    split: { background: 'rain', rows: 1, density: 'compact', shortcuts: false, topSites: false, greeting: false },
    agenda: { background: 'mist', week: false, sites: false, note: 'Call Ada\nBuy milk' },
    cinema: { background: 'live:night-city', bar: 'top', time: false, search: false },
  };
  assert.deepEqual(parseConfig(full), full);
});

test('layouts and clock faces: the lists, and an older reply gets the new keys as defaults', () => {
  assert.deepEqual(STYLES, ['search', 'minimal', 'clock', 'pomodoro', 'dashboard', 'zen', 'split', 'agenda', 'cinema']);
  assert.deepEqual(CLOCK_FACES, [...DIGITAL_FACES, ...ANALOG_FACES]);
  assert.equal(DIGITAL_FACES.length, 6);
  assert.equal(ANALOG_FACES.length, 5);
  assert.equal(new Set(CLOCK_FACES).size, 11);
  for (const style of STYLES) assert.equal(parseConfig({ style }).style, style);
  for (const face of CLOCK_FACES) assert.equal(parseConfig({ clockFace: face }).clockFace, face);
  // A 0.3.6 browser replies without them: every new key is its default, the rest is kept.
  const d = defaultConfig();
  const old = parseConfig({ style: 'clock', clock: { weight: 'bold' }, search: { background: 'aurora' } });
  assert.equal(old.style, 'clock');
  assert.equal(old.clock.weight, 'bold');
  assert.equal(old.clockFace, 'default');
  assert.equal(old.clockDate, true);
  for (const group of ['pomodoro', 'dashboard', 'zen', 'split', 'agenda', 'cinema']) assert.deepEqual(old[group], d[group], group);
  // A newer browser's layout or face this page does not know: the defaults, not a blank page.
  assert.equal(parseConfig({ style: 'kiosk' }).style, 'search');
  assert.equal(parseConfig({ clockFace: 'sundial' }).clockFace, 'default');
});

test('layout options: defaults, ranges and choices', () => {
  const d = defaultConfig();
  assert.deepEqual(d.pomodoro, { background: 'midnight', minutes: 25, breakMinutes: 5, until: 0, phase: 'focus' });
  assert.deepEqual(d.zen, { background: 'clouds', time: true, search: true, shortcuts: false });
  assert.deepEqual(d.cinema, { background: 'aurora', bar: 'bottom', time: true, search: true });
  assert.equal(d.split.rows, 3);
  assert.equal(d.agenda.note, '');
  const c = parseConfig({
    pomodoro: { minutes: 4, breakMinutes: 61, until: -1, phase: 'nap' },
    split: { rows: 5, density: 'tight' },
    cinema: { bar: 'left', time: 'yes' },
    agenda: { note: 7, week: 1 },
    zen: { background: 'url(x)' },
  });
  assert.deepEqual(c.pomodoro, d.pomodoro);
  assert.equal(c.split.rows, 3);
  assert.equal(c.split.density, 'comfortable');
  assert.deepEqual(c.cinema, d.cinema);
  assert.equal(c.agenda.note, '');
  assert.equal(c.agenda.week, true);
  assert.equal(c.zen.background, 'clouds');
  assert.equal(parseConfig({ pomodoro: { minutes: 120, breakMinutes: 1 } }).pomodoro.minutes, 120);
  assert.equal(parseConfig({ pomodoro: { until: 2_147_483_647 } }).pomodoro.until, 2_147_483_647);
  assert.equal(parseConfig({ pomodoro: { until: 2_147_483_648 } }).pomodoro.until, 0);
  // The note keeps its line breaks and is capped at 400 characters.
  assert.equal(parseConfig({ agenda: { note: 'a\nb' } }).agenda.note, 'a\nb');
  assert.equal(parseConfig({ agenda: { note: 'n'.repeat(500) } }).agenda.note.length, 400);
  // Seconds since 2026-01-01T00:00Z fit a 32-bit integer for 68 years.
  assert.equal(TIMER_EPOCH, Date.UTC(2026, 0, 1) / 1000);
});

test('parseConfig: invalid values fall back per key, valid neighbours are kept', () => {
  const d = defaultConfig();
  const c = parseConfig({
    style: 'fancy',
    clock24h: 1,
    greetingName: 7,
    search: { rows: 9, density: 'cozy', background: 'url(evil)', topSites: false },
    clock: { weight: 'heavy', size: 'large', rows: 2.5 },
    layout: { align: 'bottom', searchBox: 'outline' },
    backdrop: { dim: 81, blur: -1, brightness: 49, motion: 'fast', text: 'auto', imageTone: 'grey' },
    tiles: { shape: 'hexagon', labels: 'no' },
    widgets: { focus: 'yes', quote: true, readingList: 0, meters: 'on' },
    focus: { text: 42, done: true, day: 100_000_000 },
  });
  assert.equal(c.style, d.style);
  assert.equal(c.clock24h, d.clock24h);
  assert.equal(c.greetingName, '');
  assert.equal(c.search.rows, 2);
  assert.equal(c.search.density, 'comfortable');
  assert.equal(c.search.background, 'none');
  assert.equal(c.search.topSites, false);
  assert.equal(c.clock.weight, 'light');
  assert.equal(c.clock.size, 'large');
  assert.equal(c.clock.rows, 1);
  assert.deepEqual(c.layout, { align: 'top', searchBox: 'outline' });
  assert.deepEqual(c.backdrop, { dim: 0, blur: 0, brightness: 100, motion: 'normal', text: 'auto', imageTone: 'dark' });
  assert.deepEqual(c.tiles, { shape: 'rounded', labels: true });
  assert.deepEqual(c.widgets, { focus: false, quote: true, readingList: true, meters: false });
  assert.deepEqual(c.focus, { text: '', done: true, day: 0 });
});

test('parseConfig: range edges, text caps and unknown keys', () => {
  const c = parseConfig({
    greetingName: 'x'.repeat(100),
    backdrop: { dim: 80, blur: 30, brightness: 150 },
    focus: { text: 'y'.repeat(200), day: 99991231 },
    extra: { anything: 1 },
    search: { unknownKey: true },
  });
  assert.equal(c.greetingName.length, 40);
  assert.equal(c.backdrop.dim, 80);
  assert.equal(c.backdrop.blur, 30);
  assert.equal(c.backdrop.brightness, 150);
  assert.equal(c.focus.text.length, 80);
  assert.equal(c.focus.day, 99991231);
  assert.equal('extra' in c, false);
  assert.equal('unknownKey' in c.search, false);
  assert.equal(parseConfig({ backdrop: { brightness: 50 } }).backdrop.brightness, 50);
  assert.equal(parseConfig({ backdrop: 'dim' }).backdrop.dim, 0);
});

test('every background id is accepted for every style, and only those', () => {
  assert.equal(BACKGROUNDS.length, 1 + STATIC_BACKGROUNDS.length + ANIMATED_BACKGROUNDS.length + 1);
  for (const bg of BACKGROUNDS) {
    const c = parseConfig(Object.fromEntries(STYLES.map((s) => [s, { background: bg }])));
    for (const s of STYLES) assert.equal(c[s].background, bg, `${s} ${bg}`);
  }
  assert.equal(new Set(BACKGROUNDS).size, BACKGROUNDS.length);
  for (const bg of ANIMATED_BACKGROUNDS) assert.equal(isAnimated(bg), true);
  for (const bg of [...STATIC_BACKGROUNDS, 'none', 'image']) assert.equal(isAnimated(bg), false);
});

test('live backgrounds: "live:<id>" values on the background keys only', () => {
  const c = parseConfig({
    search: { background: 'live:rainy-window' },
    minimal: { background: 'live:a' },
    clock: { background: 'live:9-lives' },
    style: 'live:rainy-window',
    backdrop: { motion: 'live:x' },
  });
  assert.equal(c.search.background, 'live:rainy-window');
  assert.equal(c.minimal.background, 'live:a');
  assert.equal(c.clock.background, 'live:9-lives');
  assert.equal(c.style, 'search');
  assert.equal(c.backdrop.motion, 'normal');
  for (const bad of ['live:', 'live:Rain', 'live:-rain', 'live:../x', 'live:a b', `live:${'a'.repeat(33)}`, 'LIVE:rain', 42]) {
    assert.equal(parseConfig({ search: { background: bad } }).search.background, 'none', String(bad));
  }
  assert.equal(parseConfig({ search: { background: `live:${'a'.repeat(32)}` } }).search.background, `live:${'a'.repeat(32)}`);
  assert.equal(isLive('live:rain'), true);
  assert.equal(isLive('rain'), false);
  assert.equal(isAnimated('live:rain'), false);
});

test('background sync switch: on by default, a boolean only', () => {
  assert.equal(defaultConfig().syncBackground, true);
  assert.equal(parseConfig({ syncBackground: false }).syncBackground, false);
  assert.equal(parseConfig({ syncBackground: 'no' }).syncBackground, true);
  assert.equal(parseConfig({ syncBackground: 0 }).syncBackground, true);
});

test('the page and the browser agree on keys, choices and ranges', () => {
  // newtab_config.cc is the browser's spec: every key the page parses must exist there with the same rule.
  const spec = readFileSync(new URL('../../app/features/newtab/core/newtab_config.cc', import.meta.url), 'utf8');
  const flat = (o, prefix = '') =>
    Object.entries(o).flatMap(([k, v]) =>
      typeof v === 'object' && v !== null ? flat(v, `${prefix}${k}.`) : [[`${prefix}${k}`, v]],
    );
  for (const [key] of flat(defaultConfig())) assert.match(spec, new RegExp(`"${key.replace('.', '\\.')}"`), key);
  for (const bg of BACKGROUNDS) assert.match(spec, new RegExp(`"${bg}"`), `background ${bg}`);
  assert.match(spec, /Int\("backdrop\.dim", 0, 0, 80\)/);
  assert.match(spec, /Int\("backdrop\.blur", 0, 0, 30\)/);
  assert.match(spec, /Int\("backdrop\.brightness", 100, 50, 150\)/);
  assert.match(spec, /Text\("focus\.text", 80\)/);
  for (const style of STYLES) assert.match(spec, new RegExp(`"${style}"`), `layout ${style}`);
  for (const face of CLOCK_FACES) assert.match(spec, new RegExp(`"${face}"`), `clock face ${face}`);
  assert.match(spec, /Int\("pomodoro\.minutes", 25, 5, 120\)/);
  assert.match(spec, /Int\("pomodoro\.breakMinutes", 5, 1, 60\)/);
  assert.match(spec, /Note\("agenda\.note", 400\)/);
  const header = readFileSync(new URL('../../app/features/newtab/core/newtab_config.h', import.meta.url), 'utf8');
  assert.match(header, new RegExp(`kTimerEpochSeconds = ${TIMER_EPOCH}`), 'timer epoch');
});

test('applyPatch merges nested groups and leaves the rest alone', () => {
  const d = defaultConfig();
  const p = applyPatch(d, { style: 'minimal', backdrop: { dim: 20 }, clock: { weight: 'thin' } });
  assert.equal(p.style, 'minimal');
  assert.equal(p.backdrop.dim, 20);
  assert.equal(p.backdrop.motion, 'normal');
  assert.equal(p.clock.weight, 'thin');
  assert.equal(p.clock.rows, 1);
  assert.deepEqual(p.search, d.search);
  assert.equal(d.backdrop.dim, 0, 'the original is not mutated');
});

test('inkFor: text color over backgrounds', () => {
  const b = defaultConfig().backdrop;
  assert.equal(inkFor('none', b, false), 'none');
  assert.equal(inkFor('aurora', b, false), 'light');
  assert.equal(inkFor('dusk', b, false), 'light');
  assert.equal(inkFor('mist', b, false), 'adaptive');
  assert.equal(inkFor('flow', b, false), 'adaptive');
  // An adaptive background dimmed far enough is dark in both themes.
  assert.equal(inkFor('mist', { ...b, dim: 50 }, false), 'light');
  // Image: none stored yet -> normal page colors; then the measured tone decides.
  assert.equal(inkFor('image', b, false), 'none');
  assert.equal(inkFor('image', b, true), 'light');
  assert.equal(inkFor('image', { ...b, imageTone: 'light' }, true), 'dark');
  assert.equal(inkFor('image', { ...b, imageTone: 'light', dim: 60 }, true), 'light');
  assert.equal(inkFor('image', { ...b, imageTone: 'light', dim: 45 }, true), 'light', 'mid tones get light text');
  assert.equal(inkFor('image', { ...b, imageTone: 'light', dim: 30 }, true), 'dark');
  // A dark background brightened a lot needs dark text.
  assert.equal(inkFor('dusk', { ...b, brightness: 150 }, false), 'light');
  // Live: the clip's tone from the catalog (dark unless the browser says light).
  assert.equal(inkFor('live:rain', b, false), 'light');
  assert.equal(inkFor('live:rain', b, false, 'light'), 'dark');
  assert.equal(inkFor('live:rain', { ...b, dim: 40 }, false, 'light'), 'light');
  // Forced choices win.
  assert.equal(inkFor('aurora', { ...b, text: 'dark' }, false), 'dark');
  assert.equal(inkFor('live:rain', { ...b, text: 'dark' }, false), 'dark');
  assert.equal(inkFor('mist', { ...b, text: 'light' }, false), 'light');
});

test('motion speed and the focus note day stamp', () => {
  assert.equal(motionSpeed('normal'), 1);
  assert.equal(motionSpeed('slow'), 0.5);
  assert.equal(motionSpeed('off'), 0);
  assert.equal(dayStamp(new Date(2026, 10, 23, 23, 59)), 20261123);
  assert.equal(dayStamp(new Date(2027, 0, 1, 0, 0)), 20270101);
});

test('wallpaperUrl only lets through base64 image data URLs', () => {
  assert.equal(wallpaperUrl('data:image/webp;base64,UklGRg=='), 'data:image/webp;base64,UklGRg==');
  assert.equal(wallpaperUrl('data:image/jpeg;base64,/9j/4AAQ'), 'data:image/jpeg;base64,/9j/4AAQ');
  for (const bad of [
    null,
    42,
    '',
    'https://example.com/a.jpg',
    'data:image/svg+xml;base64,PHN2Zz4=',
    'data:text/html;base64,PGI+',
    'data:image/png;base64,AA==") ; background:url(x',
    'data:image/png,raw',
    'data:image/png;base64,AA===',
    `data:image/png;base64,${'A'.repeat(7 * 1024 * 1024)}`,
  ]) {
    assert.equal(wallpaperUrl(bad), null, String(bad).slice(0, 40));
  }
});
