// Covers: THM-014 (color palettes: src/lib/palette.ts derives every token in OKLCH, keeps WCAG AA for text on the
// accent and the accent as text in both themes and says when it moved a color; the pref string round-trips and only
// its "p*" entries become attributes; public/palette.css reads every attribute palette.ts writes, with tokens.css's
// own values as fallbacks; theme.ts accepts the colors next to the finish parameters).
//
// Run with `npm test` (the TypeScript source is transpiled in memory with the typescript package).
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import ts from 'typescript';

const url = (path) => {
  const source = readFileSync(new URL(path, import.meta.url), 'utf8')
    .replace(/^import \{ connectPage \} from '\.\/page-bridge';$/m, 'const connectPage = () => { throw new Error("no bridge in tests"); };')
    // lib/palette.ts reads the built-in themes (THM-007).
    .replace("from './themes';", () => `from '${url('../src/lib/themes.ts')}';`);
  const js = ts.transpileModule(source, { compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 } }).outputText;
  return `data:text/javascript;base64,${Buffer.from(js).toString('base64')}`;
};
const load = (path) => import(url(path));

const P = await load('../src/lib/palette.ts');

test('OKLCH round trip and known values', () => {
  for (const hex of ['#4b3fd1', '#a49bff', '#ffffff', '#000000', '#13121a', '#f4f4f8', '#0b63b6', '#c2410c', '#808080']) {
    const o = P.hexToOklch(hex);
    assert.equal(P.oklchToHex(o), hex, hex);
  }
  const white = P.hexToOklch('#ffffff');
  assert.ok(Math.abs(white.l - 1) < 1e-3 && white.c < 1e-3);
  const red = P.hexToOklch('#ff0000');
  assert.ok(Math.abs(red.l - 0.628) < 0.002 && Math.abs(red.c - 0.2577) < 0.002 && Math.abs(red.h - 29.23) < 0.1);
});

test('gamut mapping keeps hue and lightness, reduces chroma', () => {
  const hex = P.oklchToHex({ l: 0.9, c: 0.4, h: 140 });
  assert.match(hex, /^#[0-9a-f]{6}$/);
  const o = P.hexToOklch(hex);
  assert.ok(Math.abs(o.l - 0.9) < 0.01, `l ${o.l}`);
  assert.ok(Math.abs(o.h - 140) < 3, `h ${o.h}`);
  assert.ok(o.c < 0.4);
});

test('WCAG contrast', () => {
  assert.ok(Math.abs(P.contrast('#ffffff', '#000000') - 21) < 1e-9);
  assert.equal(P.contrast('#777777', '#777777'), 1);
  assert.ok(Math.abs(P.contrast('#4b3fd1', '#ffffff') - 7.07) < 0.1);
});

test('fitContrast darkens for the light theme, lightens for the dark one, and says so', () => {
  const pale = P.fitContrast('#ffd166', ['#ffffff'], false);
  assert.ok(pale.adjusted);
  assert.ok(P.contrast(pale.hex, '#ffffff') >= 4.5);
  assert.ok(Math.abs(P.hexToOklch(pale.hex).h - P.hexToOklch('#ffd166').h) < 6, 'hue kept');
  const deep = P.fitContrast('#1e1b4b', ['#13121a'], true);
  assert.ok(deep.adjusted && P.contrast(deep.hex, '#13121a') >= 4.5);
  const fine = P.fitContrast('#4b3fd1', ['#ffffff'], false);
  assert.equal(fine.adjusted, false);
  assert.equal(fine.hex, '#4b3fd1');
});

const light = (a) => ({ accent: a.pal, on: a.pol, bg: a.pbl, surface: a.psl, raised: a.prl, ring: a.pfl });
const dark = (a) => ({ accent: a.pad, on: a.pod, bg: a.pbd, surface: a.psd, raised: a.prd, ring: a.pfd });

function assertReadable(attrs, label) {
  for (const [theme, t, text] of [['light', light(attrs), P.INK.textLight], ['dark', dark(attrs), P.INK.textDark]]) {
    for (const v of Object.values(t)) assert.match(v, /^#[0-9a-f]{6}$/, `${label} ${theme} hex`);
    assert.ok(P.contrast(t.accent, t.on) >= 4.5, `${label} ${theme}: text on accent ${P.contrast(t.accent, t.on).toFixed(2)}`);
    assert.ok(P.contrast(t.accent, t.bg) >= 4.5, `${label} ${theme}: accent on the window`);
    assert.ok(P.contrast(t.accent, t.surface) >= 4.5, `${label} ${theme}: accent on sheets`);
    assert.ok(P.contrast(t.ring, t.bg) >= 3, `${label} ${theme}: focus ring`);
    // tokens.css's secondary text stays AA on the tinted neutrals.
    for (const s of [t.bg, t.surface, t.raised]) assert.ok(P.contrast(text, s) >= 4.5, `${label} ${theme}: secondary text ${P.contrast(text, s).toFixed(2)}`);
    for (const k of ['a', 'b', 'c']) {
      const stop = attrs[`pg${theme[0]}${k}`];
      if (stop) assert.ok(P.contrast(stop, t.on) >= 4.5, `${label} ${theme}: text on gradient stop ${k}`);
    }
  }
}

test('every preset is readable in both themes at every intensity', () => {
  assert.ok(P.PRESETS.length >= 8 && P.PRESETS.length <= 12);
  assert.ok(P.PRESETS.filter((p) => p.stops).length >= 3, 'a few with gradients');
  assert.equal(new Set(P.PRESETS.map((p) => p.id)).size, P.PRESETS.length);
  for (const p of P.PRESETS) {
    assert.match(p.id, /^[a-z]{1,16}$/);
    for (const intensity of [0, p.intensity, 100]) {
      const d = P.derivePalette({ ...P.presetSource(p), intensity });
      assertReadable(d.attrs, `${p.id}@${intensity}`);
    }
    // Curated colors need no adjustment.
    const d = P.derivePalette(P.presetSource(p));
    assert.deepEqual(d.adjusted, { light: false, dark: false }, p.id);
  }
});

test('any custom accent is made readable (random sweep)', () => {
  let seed = 7;
  const rnd = () => ((seed = (seed * 16807) % 2147483647) / 2147483647);
  let moved = 0;
  for (let i = 0; i < 300; i++) {
    const hex = P.toHex([rnd(), rnd(), rnd()]);
    const stops = i % 3 ? [] : [P.toHex([rnd(), rnd(), rnd()]), P.toHex([rnd(), rnd(), rnd()]), P.toHex([rnd(), rnd(), rnd()])];
    const src = P.customSource(hex, { stops, accentGradient: stops.length > 0, intensity: Math.round(rnd() * 100) });
    const d = P.derivePalette(src);
    assertReadable(d.attrs, hex);
    if (d.adjusted.light || d.adjusted.dark) moved++;
  }
  assert.ok(moved > 0, 'some random colors needed a move');
});

test('neutrals: intensity 0 is plain gray, more intensity takes the hue', () => {
  const gray = P.derivePalette({ ...P.presetSource(P.PRESETS.find((p) => p.id === 'ocean')), intensity: 0 }).attrs;
  assert.ok(P.hexToOklch(gray.pbl).c < 0.002 && P.hexToOklch(gray.pbd).c < 0.002);
  const tinted = P.derivePalette({ ...P.presetSource(P.PRESETS.find((p) => p.id === 'ocean')), intensity: 100 }).attrs;
  const o = P.hexToOklch(tinted.pbd);
  assert.ok(o.c > 0.012, `chroma ${o.c}`);
  assert.ok(Math.abs(o.h - P.hexToOklch('#7cc0ff').h) < 12, 'hue of the accent');
  // Lightness like tokens.css (the window one step quieter than sheets).
  assert.ok(Math.abs(P.hexToOklch(gray.pbl).l - P.hexToOklch('#f4f4f8').l) < 0.01);
  assert.ok(Math.abs(P.hexToOklch(gray.pbd).l - P.hexToOklch('#111016').l) < 0.012);
});

test('custom: the dark accent follows the light one', () => {
  const s = P.customSource('#0b63b6');
  assert.equal(s.id, 'custom');
  const d = P.hexToOklch(s.dark);
  assert.ok(d.l >= 0.75 && Math.abs(d.h - P.hexToOklch('#0b63b6').h) < 4);
});

test('the pref string round-trips and carries only valid entries', () => {
  assert.equal(P.encodePalette(P.presetSource(P.PRESETS[0])), '', 'Indigo is the default (empty)');
  for (const p of P.PRESETS.slice(1)) {
    const spec = P.encodePalette(P.presetSource(p));
    assert.ok(spec.length < 1024, `${p.id} ${spec.length} bytes`);
    assert.match(spec, /^([a-z]{1,8}=[a-z0-9#-]{1,24})(;[a-z]{1,8}=[a-z0-9#-]{1,24})*$/);
    const back = P.decodePalette(spec);
    assert.equal(back.id, p.id);
    assert.equal(back.light, p.light);
    assert.equal(back.dark, p.dark);
    assert.deepEqual(back.stops, p.stops ?? []);
    assert.equal(P.encodePalette(back), spec, 'stable');
    const attrs = P.paletteAttrs(spec);
    assert.ok(Object.keys(attrs).every((k) => /^p[a-z]{1,15}$/.test(k)));
    assert.deepEqual(attrs, P.derivePalette(back).attrs);
  }
  const custom = P.customSource('#e11d48', { stops: ['#f97316', '#e11d48'], angle: 200, accentGradient: true, intensity: 60 });
  const back = P.decodePalette(P.encodePalette(custom));
  assert.deepEqual({ ...back }, { ...custom });
  for (const bad of ['x', 'id=ocean;id=ocean', 'la=#12345;da=#123456', 'la=red;da=#000000', 'LA=#000000', 'la=#000000;da=#000000;x=a b']) {
    assert.equal(P.decodePalette(bad), null, bad);
  }
  assert.deepEqual(P.paletteAttrs('id=ocean;la=#000000'), {});
  assert.deepEqual(P.paletteAttrs(42), {});
});

test('public/palette.css reads every attribute palette.ts writes, with tokens.css values as fallbacks', () => {
  const css = readFileSync(new URL('../public/palette.css', import.meta.url), 'utf8');
  const tokens = readFileSync(new URL('../src/styles/tokens.css', import.meta.url), 'utf8');
  const all = P.derivePalette(P.customSource('#0b63b6', { stops: ['#14b8a6', '#6366f1', '#a855f7'], accentGradient: true, surfaceGradient: true })).attrs;
  for (const k of Object.keys(all)) assert.ok(css.includes(`data-fx-${k}`), `palette.css reads data-fx-${k}`);
  // The fallbacks are the theme's own colors (the default palette looks exactly like tokens.css).
  const fb = (k) => new RegExp(`attr\\(data-fx-${k} type\\(<color>\\), (#[0-9a-f]{6})\\)`).exec(css)?.[1];
  const token = (name) => new RegExp(`--${name}: light-dark\\((#[0-9a-f]{6}), (#[0-9a-f]{6})\\)`).exec(tokens);
  for (const [name, l, d] of [['accent', 'pal', 'pad'], ['bg', 'pbl', 'pbd'], ['surface', 'psl', 'psd'], ['focus-ring', 'pfl', 'pfd'], ['tab-active', 'ptl', 'ptd']]) {
    const t = token(name);
    assert.ok(t, name);
    assert.equal(fb(l), t[1], `${name} light fallback`);
    assert.equal(fb(d), t[2], `${name} dark fallback`);
  }
  // Only under a palette: the default leaves every token alone.
  for (const rule of css.match(/^[^\s/@}][^{]*\{/gm) ?? []) assert.ok(rule.includes('data-fx-p'), `selector keyed on a palette attribute: ${rule}`);
  // Reduced motion: no crossfade.
  assert.ok(css.includes('prefers-reduced-motion'));
});

test('theme.ts takes the palette colors next to the finish parameters', async () => {
  const T = await load('../src/lib/theme.ts');
  assert.deepEqual(T.parseFinishParams({ grain: 30, pal: '#0b63b6', pad: '#ZZZZZZ', pang: 37, x: 'red', pint: 140 }), {
    grain: 30,
    pal: '#0b63b6',
    pang: 37,
    pint: 100,
  });
});
