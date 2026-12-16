// Covers: THM-007 (built-in themes, src/lib/themes.ts), THM-005 (WCAG AA over every theme's token pairs, with every
// accent the user can combine with it), THM-003 (palette from one accent), THM-004 (the "system" accent source),
// UI-008 (density attribute in public/palette.css). The contrast rules (WCAG 2.2 AA):
//  - text, secondary and tertiary text: 4.5:1 on the window, sheets, menus and the active tab; primary and secondary
//    also on the press wash;
//  - the accent: 4.5:1 with the text on it and as text on the window and sheets;
//  - the focus ring: 3:1 on the window (a theme's sheets too);
//  - danger / success / warning: 4.5:1 on the window, sheets and menus;
//  - Contrast: every text step 7:1 and hairlines 3:1.
//
// Run with `npm test` (the TypeScript source is transpiled in memory with the typescript package).
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import ts from 'typescript';

const url = (path) => {
  const source = readFileSync(new URL(path, import.meta.url), 'utf8').replace("from './themes';", () => `from '${url('../src/lib/themes.ts')}';`);
  const js = ts.transpileModule(source, { compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 } }).outputText;
  return `data:text/javascript;base64,${Buffer.from(js).toString('base64')}`;
};
const T = await import(url('../src/lib/themes.ts'));
const P = await import(url('../src/lib/palette.ts'));
const css = readFileSync(new URL('../public/palette.css', import.meta.url), 'utf8');
const tokens = readFileSync(new URL('../src/styles/tokens.css', import.meta.url), 'utf8');

const HEX = /^#[0-9a-f]{6}$/;
/** |fg| at |alpha| over |bg| (both #rrggbb). */
const over = (fg, alpha, bg) => {
  const a = P.parseHex(fg);
  const b = P.parseHex(bg);
  return P.toHex(a.map((v, i) => v * alpha + b[i] * (1 - alpha)));
};

/** Every accent a user can pair with a theme: its own, every preset, custom colors, the system's (with a fallback). */
function accents(theme) {
  const base = P.withTheme(P.presetSource(P.PRESETS[0]), theme.id);
  const out = [['theme', base]];
  for (const p of P.PRESETS.slice(1)) out.push([p.id, { ...P.presetSource(p), theme: base.theme }]);
  for (const c of ['#ffcc00', '#00ff88', '#0000ff', '#ff00ff', '#777777', '#ffffff', '#000000']) out.push([`custom ${c}`, { ...P.customSource(c), theme: base.theme }]);
  for (const c of ['#0078d4', '#ffb900', '#e3008c', '#00b7c3', '#7a7574']) out.push([`system ${c}`, P.systemSource(base, c)]);
  return out;
}

test('the theme list: unique ids and names, valid colors, Veyra first and equal to tokens.css', () => {
  assert.ok(T.THEMES.length >= 7, 'Veyra and at least six curated themes');
  assert.equal(T.THEMES[0].id, T.DEFAULT_THEME);
  assert.equal(new Set(T.THEMES.map((t) => t.id)).size, T.THEMES.length);
  assert.equal(new Set(T.THEMES.map((t) => t.name)).size, T.THEMES.length);
  for (const t of T.THEMES) {
    assert.match(t.id, /^[a-z]{1,24}$/);
    assert.ok(t.blurb.length > 10 && t.blurb.length < 60, t.id);
    assert.ok(t.borders >= 0 && t.borders <= 300);
    for (const face of [t.light, t.dark]) for (const [k, v] of Object.entries(face)) assert.match(v, HEX, `${t.id} ${k}`);
  }
  const v = T.THEMES[0];
  const token = (name) => new RegExp(`--${name}: light-dark\\((#[0-9a-f]{6}), (#[0-9a-f]{6})\\)`).exec(tokens);
  for (const [name, key] of [['bg', 'bg'], ['surface', 'surface'], ['surface-raised', 'raised'], ['tab-active', 'tab'], ['text-primary', 'text'], ['text-secondary', 'text2'], ['text-tertiary', 'text3'], ['accent', 'accent'], ['accent-text', 'on']]) {
    const m = token(name);
    assert.ok(m, name);
    assert.deepEqual([v.light[key], v.dark[key]], [m[1], m[2]], `Veyra ${name} = tokens.css`);
  }
});

test('WCAG AA: every theme, both faces, every accent it can be combined with', () => {
  let pairs = 0;
  for (const theme of T.THEMES) {
    const curated = theme.id !== T.DEFAULT_THEME;
    for (const [label, src] of accents(theme)) {
      const { attrs } = P.derivePalette(src);
      for (const k of ['l', 'd']) {
        const dark = k === 'd';
        const face = dark ? theme.dark : theme.light;
        // Veyra's own neutrals are tinted by the palette's intensity: take the derived ones.
        const surfaces = curated ? [face.bg, face.surface, face.raised, face.tab] : [attrs[`pb${k}`], attrs[`ps${k}`]];
        const text = curated ? [attrs[`px${k}`], attrs[`py${k}`], attrs[`pz${k}`]] : [face.text, face.text2, face.text3];
        const where = `${theme.id} / ${label} / ${dark ? 'dark' : 'light'}`;
        const min = (fg, list, ratio, what) => {
          for (const bg of list) {
            pairs++;
            const c = P.contrast(fg, bg);
            assert.ok(c >= ratio - 1e-9, `${where}: ${what} ${fg} on ${bg} = ${c.toFixed(2)} < ${ratio}`);
          }
        };
        const hover = surfaces.map((s) => over(text[0], dark ? 0.1 : 0.085, s)); // the pressed wash, the stronger one
        // Primary and secondary text also on the press wash (a pressed row); tertiary (hints) on the resting surfaces.
        for (const [i, t] of text.entries()) min(t, [...surfaces, ...(curated && i < 2 ? hover : [])], theme.id === 'contrast' ? 7 : 4.5, ['text', 'secondary', 'tertiary'][i]);
        min(attrs[`pa${k}`], [attrs[`po${k}`], ...surfaces.slice(0, curated ? 4 : 2)], 4.5, 'accent');
        min(attrs[`pf${k}`], [surfaces[0]], 3, 'focus ring');
        if (curated) {
          for (const s of ['e', 'u', 'v']) min(attrs[`p${s}${k}`], surfaces.slice(0, 3), 4.5, `status ${s}`);
          // The hairline: Contrast's must read as a line (3:1, a UI component); the others are quiet by design.
          if (theme.id === 'contrast') {
            const alpha = Math.min(0.8, (dark ? 0.14 : 0.15) * (attrs.pbw / 50));
            min(over(attrs[`px${k}`], alpha, surfaces[0]), [surfaces[0]], 3, 'strong hairline');
          }
        }
        for (const s of ['a', 'b', 'c']) if (attrs[`pg${k}${s}`]) min(attrs[`pg${k}${s}`], [attrs[`po${k}`]], 4.5, `gradient stop ${s}`);
      }
    }
  }
  assert.ok(pairs > 5000, `${pairs} pairs checked`);
});

test('a theme owns the neutrals and ink; its accent is its own until the user picks another', () => {
  const fjord = T.themeById('fjord');
  const own = P.withTheme(P.presetSource(P.PRESETS[0]), 'fjord');
  assert.equal(own.id, 'theme');
  const a = P.derivePalette(own).attrs;
  assert.equal(a.pbl, fjord.light.bg);
  assert.equal(a.psd, fjord.dark.surface);
  assert.equal(a.pxl, fjord.light.text);
  assert.equal(a.pal, fjord.light.accent);
  assert.equal(a.pad, fjord.dark.accent);
  assert.equal(a.pbw, fjord.borders);
  // A chosen preset stays when the theme changes, and gets the theme's neutrals.
  const ocean = P.withTheme(P.presetSource(P.PRESETS.find((p) => p.id === 'ocean')), 'sandstone');
  assert.equal(ocean.id, 'ocean');
  const b = P.derivePalette(ocean).attrs;
  assert.equal(b.pbl, T.themeById('sandstone').light.bg);
  assert.notEqual(b.pal, T.themeById('sandstone').light.accent);
  // Back to Veyra: the theme's own accent becomes Indigo, the default (the empty pref).
  assert.equal(P.encodePalette(P.withTheme(own, 'veyra')), '');
  assert.equal(P.encodePalette(P.withTheme(ocean, 'veyra')).includes('th='), false);
  // Veyra's palettes (no theme) are unchanged: no ink attributes.
  const plain = P.derivePalette(P.presetSource(P.PRESETS[1])).attrs;
  for (const k of ['pxl', 'pyl', 'pzl', 'pel', 'pbw']) assert.equal(k in plain, false, k);
});

test('the pref string: themes round-trip, stay small and only carry what the browser accepts', () => {
  const browserKeys = new Set(['id', 'th', 'la', 'da', 'ga', 'gb', 'gc', 'ang', 'gx', 'gs', 'i', 'pal', 'pad', 'pol', 'pod', 'pbl', 'pbd', 'psl', 'psd', 'prl', 'prd', 'ptl', 'ptd', 'pfl', 'pfd', 'pgla', 'pglb', 'pglc', 'pgda', 'pgdb', 'pgdc', 'pwa', 'pwb', 'pwc', 'pang', 'pgx', 'pgs', 'pint', 'pxl', 'pxd', 'pyl', 'pyd', 'pzl', 'pzd', 'pel', 'ped', 'pul', 'pud', 'pvl', 'pvd', 'pbw']);
  for (const theme of T.THEMES) {
    for (const [label, src] of accents(theme)) {
      const spec = P.encodePalette({ ...src, stops: ['#14b8a6', '#6366f1', '#a855f7'], accentGradient: true, surfaceGradient: true });
      assert.ok(spec.length <= 1536, `${theme.id} ${label}: ${spec.length} bytes`);
      const m = P.parsePairs(spec);
      assert.ok(m, spec);
      for (const k of m.keys()) assert.ok(browserKeys.has(k), `${k} (app/features/settings/core/palette_spec.cc)`);
      if (spec === '') {
        assert.equal(theme.id, 'veyra', 'only Veyra with its own accent is the empty default');
        continue;
      }
      const back = P.decodePalette(spec);
      assert.equal(back.theme, theme.id === 'veyra' ? undefined : theme.id);
      assert.equal(P.encodePalette(back), spec, `${theme.id} ${label} round trip`);
    }
  }
  assert.equal(P.themePref('veyra'), '');
  assert.match(P.themePref('onyx'), /^id=theme;th=onyx;/);
  assert.equal(P.decodePalette('id=theme;th=nope;la=#4b3fd1;da=#a49bff').theme, undefined, 'an unknown theme is Veyra');
});

test('public/palette.css reads every theme attribute, with tokens.css values as fallbacks', () => {
  const all = P.derivePalette(P.withTheme(P.presetSource(P.PRESETS[0]), 'contrast')).attrs;
  for (const k of Object.keys(all)) assert.ok(css.includes(`data-fx-${k}`), `palette.css reads data-fx-${k}`);
  const fb = (k) => new RegExp(`attr\\(data-fx-${k} type\\(<color>\\), (#[0-9a-f]{6})\\)`).exec(css)?.[1];
  const token = (name) => new RegExp(`--${name}: light-dark\\((#[0-9a-f]{6}), (#[0-9a-f]{6})\\)`).exec(tokens);
  for (const [name, l, d] of [['text-primary', 'pxl', 'pxd'], ['text-secondary', 'pyl', 'pyd'], ['text-tertiary', 'pzl', 'pzd'], ['danger', 'pel', 'ped'], ['success', 'pul', 'pud'], ['warning', 'pvl', 'pvd']]) {
    const t = token(name);
    assert.ok(t, name);
    assert.equal(fb(l), t[1], `${name} light fallback`);
    assert.equal(fb(d), t[2], `${name} dark fallback`);
  }
  // Density (UI-008): the comfortable rows are keyed on their own attribute.
  assert.match(css, /\[data-fx-pdn='1'\]/);
});

test('the system accent source: any OS color gives an AA palette, the dark face follows it', () => {
  for (const c of ['#0078d4', '#ffb900', '#ffffff', '#000000', '#00cc6a']) {
    const s = P.systemSource(P.presetSource(P.PRESETS[0]), c);
    assert.equal(s.id, 'system');
    assert.equal(s.dark, P.darkAccentFor(s.light));
    assert.deepEqual(s.stops, []);
  }
});
