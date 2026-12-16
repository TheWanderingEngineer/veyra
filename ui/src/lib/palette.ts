// Color palettes (THM-014): pre-built color sets and a custom accent / gradient for every theme and finish.
//
// One string pref, appearance.palette (docs/bridge/settings.md), holds a palette: what the user chose (the source:
// preset id, accent, gradient stops, angle, where the gradient goes, intensity) AND every color derived from it for
// the light and the dark theme. The derivation lives only here (OKLCH, sRGB gamut mapped, WCAG contrast checked);
// the browser validates the string (app/features/settings/core/palette_spec.h), puts the derived colors on <html> as
// data-fx-p* attributes of every veyra:// page (next to the finish's data-fx-* parameters, so they are there in the
// first frame), and public/palette.css turns them into the tokens of src/styles/tokens.css. An empty string is
// Veyra's own Indigo (tokens.css unchanged). The pref syncs with the other appearance settings.
//
// Contrast (WCAG 2.2 AA): text on the accent (buttons, badges) and the accent as text (links, labels) keep 4.5:1 in
// both themes; the focus ring keeps 3:1 on the window. A chosen color that does not is moved in lightness only (hue
// and as much chroma as the gamut allows are kept) and the result says so (`adjusted`). Neutral surfaces get at most
// a breath of the accent's hue: the text colors of tokens.css stay AA on them (ui/tests/palette.test.mjs).
//
// Built-in themes (THM-007, lib/themes.ts) ride in the same pref: a theme owns the neutrals, the text colors and the
// hairlines, and its own accent unless the user chose another one (a preset, a custom color, or the system's accent,
// THM-004: id "system", which the browser re-derives from the OS accent, app/features/settings/core/accent_derive.h).
//
// Pure functions: imported by the settings page (PaletteControls.svelte, a lazy chunk), the sidebar's translation
// card colors (lib/panel.ts reads the resolved tokens instead) and the tests.
import { DEFAULT_THEME, themeById, type ThemeFace } from './themes';

// ------------------------------------------------------------------------------------------------ color math

/** OKLCH: lightness 0..1, chroma 0..~0.37, hue in degrees. */
export interface Oklch {
  l: number;
  c: number;
  h: number;
}

const clamp01 = (v: number) => Math.min(1, Math.max(0, v));
const toLinear = (v: number) => (v <= 0.04045 ? v / 12.92 : ((v + 0.055) / 1.055) ** 2.4);
const toGamma = (v: number) => (v <= 0.0031308 ? 12.92 * v : 1.055 * v ** (1 / 2.4) - 0.055);

/** "#rrggbb" (or "#rgb") -> [r, g, b] 0..1; null if malformed. */
export function parseHex(hex: string): [number, number, number] | null {
  const m = /^#?([0-9a-f]{3}|[0-9a-f]{6})$/i.exec(hex.trim());
  if (!m) return null;
  let s = m[1]!;
  if (s.length === 3) s = [...s].map((c) => c + c).join('');
  return [0, 2, 4].map((i) => parseInt(s.slice(i, i + 2), 16) / 255) as [number, number, number];
}

export function toHex(rgb: readonly number[]): string {
  return '#' + rgb.map((v) => Math.round(clamp01(v) * 255).toString(16).padStart(2, '0')).join('');
}

/** Linear sRGB of an OKLCH color (may be out of gamut). */
function oklchToLinear({ l, c, h }: Oklch): [number, number, number] {
  const a = c * Math.cos((h * Math.PI) / 180);
  const b = c * Math.sin((h * Math.PI) / 180);
  const l_ = (l + 0.3963377774 * a + 0.2158037573 * b) ** 3;
  const m_ = (l - 0.1055613458 * a - 0.0638541728 * b) ** 3;
  const s_ = (l - 0.0894841775 * a - 1.291485548 * b) ** 3;
  return [
    4.0767416621 * l_ - 3.3077115913 * m_ + 0.2309699292 * s_,
    -1.2684380046 * l_ + 2.6097574011 * m_ - 0.3413193965 * s_,
    -0.0041960863 * l_ - 0.7034186147 * m_ + 1.707614701 * s_,
  ];
}

export function hexToOklch(hex: string): Oklch | null {
  const rgb = parseHex(hex);
  if (!rgb) return null;
  const [r, g, b] = rgb.map(toLinear) as [number, number, number];
  const l = Math.cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b);
  const m = Math.cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b);
  const s = Math.cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
  const L = 0.2104542553 * l + 0.793617785 * m - 0.0040720468 * s;
  const A = 1.9779984951 * l - 2.428592205 * m + 0.4505937099 * s;
  const B = 0.0259040371 * l + 0.7827717662 * m - 0.808675766 * s;
  const c = Math.hypot(A, B);
  const h = c < 1e-4 ? 0 : ((Math.atan2(B, A) * 180) / Math.PI + 360) % 360;
  return { l: L, c, h };
}

const inGamut = (lin: readonly number[]) => lin.every((v) => v >= -1e-4 && v <= 1 + 1e-4);

/** The OKLCH color as #rrggbb, its chroma reduced (hue and lightness kept) until it fits sRGB. */
export function oklchToHex(color: Oklch): string {
  const l = clamp01(color.l);
  let lin = oklchToLinear({ ...color, l });
  if (!inGamut(lin)) {
    let lo = 0;
    let hi = color.c;
    for (let i = 0; i < 24; i++) {
      const mid = (lo + hi) / 2;
      if (inGamut(oklchToLinear({ l, c: mid, h: color.h }))) lo = mid;
      else hi = mid;
    }
    lin = oklchToLinear({ l, c: lo, h: color.h });
  }
  return toHex(lin.map((v) => toGamma(clamp01(v))));
}

/** WCAG relative luminance of #rrggbb. */
export function luminance(hex: string): number {
  const rgb = parseHex(hex);
  if (!rgb) return 0;
  const [r, g, b] = rgb.map(toLinear) as [number, number, number];
  return 0.2126 * r + 0.7152 * g + 0.0722 * b;
}

/** WCAG contrast ratio of two #rrggbb colors (1..21). */
export function contrast(a: string, b: string): number {
  const [x, y] = [luminance(a), luminance(b)].sort((p, q) => q - p) as [number, number];
  return (x + 0.05) / (y + 0.05);
}

// ------------------------------------------------------------------------------------------------ derivation

/** The fixed colors of tokens.css that palettes keep: text on the accent and the text colors. */
export const INK = { onLight: '#ffffff', onDark: '#13121a', textLight: '#5d5c6c', textDark: '#a3a2b3' } as const;
export const AA = 4.5;

/**
 * |hex| moved in lightness (darker for the light theme, lighter for the dark one) until every color in |against|
 * has at least |min|:1 with it. Hue kept; chroma as the gamut allows. Returns the color and whether it moved.
 */
export function fitContrast(hex: string, against: readonly string[], dark: boolean, min = AA): { hex: string; adjusted: boolean } {
  const ok = (h: string) => against.every((x) => contrast(h, x) >= min);
  const start = oklchToHex(hexToOklch(hex) ?? { l: 0.5, c: 0, h: 0 });
  if (ok(start)) return { hex: start, adjusted: false };
  const o = hexToOklch(start)!;
  for (let step = 1; step <= 100; step++) {
    const l = dark ? o.l + step * 0.005 : o.l - step * 0.005;
    if (l < 0 || l > 1) break;
    const h = oklchToHex({ ...o, l });
    if (ok(h)) return { hex: h, adjusted: true };
  }
  return { hex: dark ? '#ffffff' : '#000000', adjusted: true };
}

export interface PaletteSource {
  /** The accent: a preset id (PRESETS), "custom", "theme" (the theme's own) or "system" (the OS accent, THM-004). */
  id: string;
  /** The built-in theme (lib/themes.ts); absent or "veyra": Veyra's own neutrals, tinted by |intensity|. */
  theme?: string;
  /** The accent for the light theme and the dark theme (presets choose both; custom derives dark from light). */
  light: string;
  dark: string;
  /** Gradient stops (none, 2 or 3), from the start of the angle. */
  stops: string[];
  /** CSS angle in degrees (0 = to top, 90 = to the right). */
  angle: number;
  /** The gradient fills accent surfaces (primary buttons, switches, the active tab marker). */
  accentGradient: boolean;
  /** The gradient washes the window background of Veyra's pages and the sidebar, very lightly. */
  surfaceGradient: boolean;
  /** 0..100: how much of the accent's hue the neutral surfaces take (0 = plain gray). */
  intensity: number;
}

/** Attribute name (without "data-fx-") -> value, as the browser puts them on <html>. */
export type PaletteAttrs = Record<string, string | number>;

export interface DerivedPalette {
  attrs: PaletteAttrs;
  /** A chosen color was moved so text stays readable. */
  adjusted: { light: boolean; dark: boolean };
}

/** The dark-theme accent for a custom light-theme accent: the same hue, lifted to read on the dark window. */
export function darkAccentFor(light: string): string {
  const o = hexToOklch(light) ?? { l: 0.5, c: 0.15, h: 280 };
  return oklchToHex({ l: Math.max(o.l, 0.76), c: Math.min(o.c, 0.17), h: o.h });
}

/** Neutral surfaces of a theme with a breath of |hue| (0..1 |amount|). Lightness as tokens.css. */
function neutrals(hue: number, amount: number, dark: boolean) {
  const t = (l: number, c: number) => oklchToHex({ l, c: c * amount, h: hue });
  return dark
    ? { bg: t(0.172, 0.022), surface: t(0.215, 0.026), raised: t(0.255, 0.028), tab: t(0.28, 0.028) }
    : { bg: t(0.966, 0.016), surface: t(0.998, 0.004), raised: t(0.998, 0.004), tab: t(0.998, 0.004) };
}

/** Veyra's danger / success / warning (tokens.css), moved in lightness until they read on a theme's surfaces. */
export const STATUS = {
  e: ['#c4281c', '#ff8f85'],
  u: ['#18763a', '#81c995'],
  v: ['#9a5b00', '#e8b45c'],
} as const;

/** The theme of |src| when it is not Veyra's own (which is tokens.css plus the tint). */
export function sourceTheme(src: Pick<PaletteSource, 'theme'>) {
  const t = themeById(src.theme);
  return t && t.id !== DEFAULT_THEME ? t : undefined;
}

/** Every derived color of |src|. Pure; the same source always gives the same attributes. */
export function derivePalette(src: PaletteSource): DerivedPalette {
  const attrs: PaletteAttrs = {};
  const amount = Math.min(100, Math.max(0, Math.round(src.intensity))) / 100;
  const adjusted = { light: false, dark: false };
  const theme = sourceTheme(src);
  for (const dark of [false, true]) {
    const k = dark ? 'd' : 'l';
    const face: ThemeFace | undefined = theme && (dark ? theme.dark : theme.light);
    const seed = face && src.id === 'theme' ? face.accent : dark ? src.dark : src.light;
    const hue = hexToOklch(seed)?.h ?? 285;
    const n = face ? { bg: face.bg, surface: face.surface, raised: face.raised, tab: face.tab } : neutrals(hue, amount, dark);
    const on = face ? face.on : dark ? INK.onDark : INK.onLight;
    // The accent carries text (on it) and is text (on the window and on sheets; a theme's menus and tab too).
    const accent = fitContrast(seed, face ? [on, n.bg, n.surface, n.raised, n.tab] : [on, n.bg, n.surface], dark);
    if (accent.adjusted) adjusted[dark ? 'dark' : 'light'] = true;
    attrs[`pa${k}`] = accent.hex;
    attrs[`po${k}`] = on;
    attrs[`pb${k}`] = n.bg;
    attrs[`ps${k}`] = n.surface;
    attrs[`pr${k}`] = n.raised;
    attrs[`pt${k}`] = n.tab;
    if (face) {
      // THM-007: the theme's ink (text roles, and through it the washes and hairlines) and Veyra's states fitted to it.
      attrs[`px${k}`] = face.text;
      attrs[`py${k}`] = face.text2;
      attrs[`pz${k}`] = face.text3;
      for (const [s, pair] of Object.entries(STATUS)) attrs[`p${s}${k}`] = fitContrast(pair[dark ? 1 : 0], [n.bg, n.surface, n.raised], dark).hex;
    }
    // Focus ring: a lighter (light theme) or brighter (dark) step of the accent, 3:1 on the window (a theme's sheets
    // too). A grey accent (Onyx) keeps a grey ring.
    const a = hexToOklch(accent.hex)!;
    const ring = oklchToHex({ ...a, l: dark ? Math.min(0.85, a.l + 0.03) : Math.min(0.62, a.l + 0.08), c: a.c < 0.02 ? a.c : Math.max(a.c, 0.12) });
    attrs[`pf${k}`] = fitContrast(ring, face ? [n.bg, n.surface, n.raised] : [n.bg], dark, 3).hex;
    // The gradient's stops as accent fills: each carries text too.
    if (src.stops.length >= 2) {
      src.stops.slice(0, 3).forEach((stop, i) => {
        const base = dark ? darkAccentFor(stop) : stop;
        const fit = fitContrast(base, [on], dark);
        if (fit.adjusted && src.accentGradient) adjusted[dark ? 'dark' : 'light'] = true;
        attrs[`pg${k}${'abc'[i]}`] = fit.hex;
      });
    }
  }
  if (src.stops.length >= 2) {
    // Raw stops for the surface wash (very low alpha in palette.css), the angle in 0..100 (x 3.6 deg).
    src.stops.slice(0, 3).forEach((stop, i) => (attrs[`pw${'abc'[i]}`] = oklchToHex(hexToOklch(stop)!)));
    attrs.pang = Math.round((((src.angle % 360) + 360) % 360) / 3.6);
    attrs.pgx = src.accentGradient ? 1 : 0;
    attrs.pgs = src.surfaceGradient ? 1 : 0;
  }
  attrs.pint = Math.round(amount * 100);
  if (theme) attrs.pbw = theme.borders;
  return { attrs, adjusted };
}

// ------------------------------------------------------------------------------------------------ presets

export interface Preset {
  id: string;
  name: string;
  light: string;
  dark: string;
  stops?: string[];
  angle?: number;
  intensity: number;
}

/** Veyra's own Indigo is the default (the empty pref); the others in display order. */
export const PRESETS: readonly Preset[] = [
  { id: 'veyra', name: 'Indigo', light: '#4b3fd1', dark: '#a49bff', intensity: 30 },
  { id: 'ocean', name: 'Ocean', light: '#0b63b6', dark: '#7cc0ff', intensity: 45 },
  { id: 'lagoon', name: 'Lagoon', light: '#007a78', dark: '#5fd6cf', intensity: 40 },
  { id: 'forest', name: 'Forest', light: '#2f7a3d', dark: '#8fd49b', intensity: 40 },
  { id: 'amber', name: 'Amber', light: '#9a5800', dark: '#f3bd62', intensity: 45 },
  { id: 'ember', name: 'Ember', light: '#c2410c', dark: '#ff9d70', intensity: 40 },
  { id: 'rose', name: 'Rose', light: '#be185d', dark: '#ff8fc0', intensity: 40 },
  { id: 'plum', name: 'Plum', light: '#8a3fb8', dark: '#d6a2ff', intensity: 45 },
  { id: 'graphite', name: 'Graphite', light: '#44475a', dark: '#c6c8d6', intensity: 0 },
  { id: 'aurora', name: 'Aurora', light: '#0f766e', dark: '#6ee7d6', stops: ['#0f766e', '#4f46e5', '#9333ea'], angle: 135, intensity: 45 },
  { id: 'sunset', name: 'Sunset', light: '#c2410c', dark: '#ffa06b', stops: ['#c2410c', '#be123c', '#a21caf'], angle: 120, intensity: 40 },
  { id: 'nebula', name: 'Nebula', light: '#5b3fd6', dark: '#b3a6ff', stops: ['#4f46e5', '#7e22ce', '#be185d'], angle: 150, intensity: 45 },
];

export const DEFAULT_ID = 'veyra';

export function presetSource(p: Preset): PaletteSource {
  const stops = p.stops ?? [];
  return {
    id: p.id,
    light: p.light,
    dark: p.dark,
    stops,
    angle: p.angle ?? 135,
    accentGradient: stops.length >= 2,
    surfaceGradient: stops.length >= 2,
    intensity: p.intensity,
  };
}

/**
 * THM-007: |src| with the theme |id|. The accent the user chose stays (a preset, custom, the system's); Veyra's default
 * Indigo becomes the new theme's own accent ("theme"), and back.
 */
export function withTheme(src: PaletteSource, id: string): PaletteSource {
  const t = themeById(id);
  const theme = t && t.id !== DEFAULT_THEME ? t.id : undefined;
  const own = src.id === DEFAULT_ID || src.id === 'theme';
  if (!own) return { ...src, theme };
  if (!theme) return { ...presetSource(PRESETS[0]!) };
  return { ...src, id: 'theme', theme, light: t!.light.accent, dark: t!.dark.accent, stops: [], accentGradient: false, surfaceGradient: false };
}

/** The pref value that selects theme |id| with its own accent (the welcome screen's theme step). */
export function themePref(id: string): string {
  return encodePalette(withTheme(presetSource(PRESETS[0]!), id));
}

/** THM-004: follow the system's accent; |fallback| (the OS accent now, if known) until the browser derives it. */
export function systemSource(src: PaletteSource, fallback?: string): PaletteSource {
  const light = oklchToHex(hexToOklch(fallback ?? src.light) ?? { l: 0.5, c: 0.15, h: 280 });
  return { ...src, id: 'system', light, dark: darkAccentFor(light), stops: [], accentGradient: false, surfaceGradient: false };
}

/** A custom palette from one accent color (the dark theme's accent follows it). */
export function customSource(accent: string, opts: Partial<Omit<PaletteSource, 'id' | 'light' | 'dark'>> = {}): PaletteSource {
  const light = oklchToHex(hexToOklch(accent) ?? { l: 0.5, c: 0.15, h: 280 });
  return {
    id: 'custom',
    light,
    dark: darkAccentFor(light),
    stops: opts.stops ?? [],
    angle: opts.angle ?? 135,
    accentGradient: opts.accentGradient ?? false,
    surfaceGradient: opts.surfaceGradient ?? false,
    intensity: opts.intensity ?? 35,
  };
}

// ------------------------------------------------------------------------------------------------ the pref string

const HEX = /^#[0-9a-f]{6}$/;
const KEY = /^[a-z]{1,8}$/;

/**
 * The pref value: "k=v;k=v" (no spaces). Source keys: id, th (theme, THM-007), la (light accent), da (dark accent),
 * ga gb gc (stops), ang (0..360), gx gs (0/1), i (0..100); every derived attribute (keys starting with "p") follows.
 * The default palette (Veyra's theme with Indigo) is "" (no attributes at all).
 */
export function encodePalette(src: PaletteSource): string {
  const theme = sourceTheme(src);
  if (!theme && (src.id === DEFAULT_ID || src.id === 'theme')) return '';
  const { attrs } = derivePalette(src);
  const parts: [string, string | number][] = [
    ['id', src.id],
    ...(theme ? [['th', theme.id] as [string, string]] : []),
    ['la', oklchToHex(hexToOklch(src.light)!)],
    ['da', oklchToHex(hexToOklch(src.dark)!)],
  ];
  src.stops.slice(0, 3).forEach((s, i) => parts.push([`g${'abc'[i]}`, oklchToHex(hexToOklch(s)!)]));
  parts.push(['ang', Math.round((((src.angle % 360) + 360) % 360))], ['gx', src.accentGradient ? 1 : 0], ['gs', src.surfaceGradient ? 1 : 0]);
  parts.push(['i', Math.round(Math.min(100, Math.max(0, src.intensity)))]);
  for (const [k, v] of Object.entries(attrs)) parts.push([k, v]);
  return parts.map(([k, v]) => `${k}=${v}`).join(';');
}

/** "k=v;..." -> map; null if malformed (the browser checks the same rules). */
export function parsePairs(spec: string): Map<string, string> | null {
  const out = new Map<string, string>();
  if (!spec) return out;
  for (const part of spec.split(';')) {
    const eq = part.indexOf('=');
    if (eq < 1) return null;
    const k = part.slice(0, eq);
    const v = part.slice(eq + 1);
    if (!KEY.test(k) || out.has(k) || !/^[a-z0-9#-]{1,24}$/.test(v)) return null;
    out.set(k, v);
  }
  return out;
}

/** The source of a stored palette (null: the default, or malformed). */
export function decodePalette(spec: unknown): PaletteSource | null {
  if (typeof spec !== 'string' || !spec) return null;
  const m = parsePairs(spec);
  if (!m) return null;
  const color = (k: string) => (HEX.test(m.get(k) ?? '') ? m.get(k)! : null);
  const num = (k: string, max: number, fallback: number) => {
    const v = Number(m.get(k));
    return Number.isInteger(v) && v >= 0 && v <= max ? v : fallback;
  };
  const light = color('la');
  const dark = color('da');
  if (!light || !dark) return null;
  const stops = ['ga', 'gb', 'gc'].map(color).filter((s): s is string => !!s);
  return {
    id: m.get('id') ?? 'custom',
    ...(sourceTheme({ theme: m.get('th') }) ? { theme: m.get('th') } : {}),
    light,
    dark,
    stops: stops.length >= 2 ? stops : [],
    angle: num('ang', 360, 135),
    accentGradient: num('gx', 1, 0) === 1,
    surfaceGradient: num('gs', 1, 0) === 1,
    intensity: num('i', 100, 35),
  };
}

/** The attributes (data-fx-<key>) a stored palette puts on <html>: its "p*" entries. */
export function paletteAttrs(spec: unknown): PaletteAttrs {
  const out: PaletteAttrs = {};
  const m = typeof spec === 'string' ? parsePairs(spec) : null;
  if (!m) return out;
  for (const [k, v] of m) {
    if (!k.startsWith('p')) continue;
    out[k] = HEX.test(v) ? v : Number(v);
  }
  return out;
}

/** CSS of the accent gradient for previews ("" without one). */
export function gradientCss(stops: readonly string[], angle: number): string {
  return stops.length >= 2 ? `linear-gradient(${angle}deg, ${stops.join(', ')})` : '';
}
