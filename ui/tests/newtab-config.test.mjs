// Covers: NTP-003 (new tab styles, backgrounds and appearance options), NTP-004 (widget toggles): the page's parsing
// and validation of newtab.getConfig replies in src/pages/newtab/config.ts, patches, the text-color choice over
// backgrounds and the wallpaper data: URL check. Live (video) backgrounds as config values and the background sync
// switch (NTP-003).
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
  STATIC_BACKGROUNDS,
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
  };
  assert.deepEqual(parseConfig(full), full);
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
    const c = parseConfig({ search: { background: bg }, minimal: { background: bg }, clock: { background: bg } });
    assert.equal(c.search.background, bg);
    assert.equal(c.minimal.background, bg);
    assert.equal(c.clock.background, bg);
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
