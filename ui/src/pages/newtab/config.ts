// New tab page configuration: types, defaults, reply parsing and the background catalog. No imports and no side
// effects, so tests can load it on its own (tests/newtab-config.test.mjs). The browser validates every value as
// well (app/features/newtab/core/newtab_config.cc); this is the page's own guard against a malformed reply.
// Contract: docs/bridge/newtab.md.

export type Density = 'comfortable' | 'compact';
/** The layouts (NTP-003; the last six NTP-008, drawn by the layouts/ chunk). "pomodoro" is the Focus layout. */
export const STYLES = ['search', 'minimal', 'clock', 'pomodoro', 'dashboard', 'zen', 'split', 'agenda', 'cinema'] as const;
export type Style = (typeof STYLES)[number];
/** Clock faces (NTP-009): digital, then analog; every face but "default" is the clock/ chunk. */
export const DIGITAL_FACES = ['default', 'stack', 'bold', 'flip', 'terminal', 'soft'] as const;
export const ANALOG_FACES = ['minimal', 'classic', 'railway', 'ring', 'glass'] as const;
export const CLOCK_FACES = [...DIGITAL_FACES, ...ANALOG_FACES] as const;
export type ClockFace = (typeof CLOCK_FACES)[number];

/** Static gradients and patterns (CSS in newtab.css, class bg-<id>). */
export const STATIC_BACKGROUNDS = [
  'dusk',
  'ocean',
  'forest',
  'ember',
  'graphite',
  'plum',
  'midnight',
  'mist',
  'dune',
  'sage',
  'linen',
] as const;
/** Animated scenes (WebGL, scenes/ chunk), each with a static poster (class bg-<id>) shown until it runs. */
export const ANIMATED_BACKGROUNDS = [
  'aurora',
  'night',
  'rain',
  'snow',
  'fireflies',
  'embers',
  'clouds',
  'waves',
  'lagoon',
  'bokeh',
  'lava',
  'flow',
] as const;
export const BACKGROUNDS = ['none', ...STATIC_BACKGROUNDS, ...ANIMATED_BACKGROUNDS, 'image'] as const;
/** A downloaded video loop (live/ chunk; catalog and files from the browser, newtab.liveList). */
export type LiveBackground = `live:${string}`;
export type Background = (typeof BACKGROUNDS)[number] | LiveBackground;
export type StaticBackground = (typeof STATIC_BACKGROUNDS)[number];
export type AnimatedBackground = (typeof ANIMATED_BACKGROUNDS)[number];

export const isAnimated = (bg: Background): bg is AnimatedBackground =>
  (ANIMATED_BACKGROUNDS as readonly string[]).includes(bg);
export const isLive = (bg: Background): bg is LiveBackground => bg.startsWith('live:');

/**
 * How light a background is, for the text color in "auto" mode: 'dark' backgrounds get light text, 'light' ones
 * dark text, 'adaptive' ones follow the theme (light in the light theme, deep in the dark theme). Every preset is
 * dark except these.
 */
export type Tone = 'dark' | 'light' | 'adaptive';
const ADAPTIVE: readonly Background[] = ['mist', 'dune', 'sage', 'linen', 'flow'];
export const toneOf = (bg: Background): Tone => (ADAPTIVE.includes(bg) ? 'adaptive' : 'dark');

export type Align = 'top' | 'center';
export type SearchBoxStyle = 'solid' | 'glass' | 'outline';
export type Motion = 'normal' | 'slow' | 'off';
export type TextMode = 'auto' | 'light' | 'dark';
export type TileShape = 'rounded' | 'square' | 'circle';
export type ClockWeight = 'thin' | 'light' | 'regular' | 'bold';
export type ClockSize = 'small' | 'medium' | 'large';

export const ALIGNS: readonly Align[] = ['top', 'center'];
export const SEARCH_BOXES: readonly SearchBoxStyle[] = ['solid', 'glass', 'outline'];
export const MOTIONS: readonly Motion[] = ['normal', 'slow', 'off'];
export const TEXT_MODES: readonly TextMode[] = ['auto', 'light', 'dark'];
export const TILE_SHAPES: readonly TileShape[] = ['rounded', 'square', 'circle'];
const DENSITIES: readonly Density[] = ['comfortable', 'compact'];
const TONES = ['dark', 'light'] as const;
export const CLOCK_WEIGHTS: readonly ClockWeight[] = ['thin', 'light', 'regular', 'bold'];
export const CLOCK_SIZES: readonly ClockSize[] = ['small', 'medium', 'large'];

/** Ranges of the backdrop adjustments (same as the browser's spec, newtab_config.cc). */
export const DIM_MAX = 80;
export const BLUR_MAX = 30;
export const BRIGHTNESS_MIN = 50;
export const BRIGHTNESS_MAX = 150;

export interface TileTweaks {
  rows: number;
  density: Density;
  shortcuts: boolean;
  topSites: boolean;
  background: Background;
}

export interface Config {
  style: Style;
  clock24h: boolean;
  clockFace: ClockFace;
  clockDate: boolean;
  greetingName: string;
  recentlyClosed: boolean;
  syncBackground: boolean; // this device follows the account's background (and shares its own)
  search: TileTweaks;
  minimal: { background: Background };
  clock: TileTweaks & { seconds: boolean; greeting: boolean; weight: ClockWeight; size: ClockSize };
  layout: { align: Align; searchBox: SearchBoxStyle };
  backdrop: {
    dim: number; // 0..DIM_MAX percent of black over the background
    blur: number; // 0..BLUR_MAX px (images and animated scenes)
    brightness: number; // BRIGHTNESS_MIN..BRIGHTNESS_MAX percent
    motion: Motion;
    text: TextMode;
    imageTone: 'dark' | 'light'; // measured when the image was chosen
  };
  tiles: { shape: TileShape; labels: boolean };
  widgets: { focus: boolean; quote: boolean; readingList: boolean; meters: boolean };
  focus: { text: string; done: boolean; day: number }; // day = yyyymmdd it was set (0 = never)
  // NTP-008 (layouts/). pomodoro.until: the running phase ends, seconds from TIMER_EPOCH (0 = idle).
  pomodoro: { background: Background; minutes: number; breakMinutes: number; until: number; phase: 'focus' | 'break' };
  dashboard: { background: Background; shortcuts: boolean; topSites: boolean; greeting: boolean };
  zen: { background: Background; time: boolean; search: boolean; shortcuts: boolean };
  split: TileTweaks & { greeting: boolean };
  agenda: { background: Background; week: boolean; sites: boolean; note: string };
  cinema: { background: Background; bar: 'bottom' | 'top'; time: boolean; search: boolean };
}

/** pomodoro.until counts seconds from 2026-01-01 00:00 UTC (newtab_config.h kTimerEpochSeconds). */
export const TIMER_EPOCH = 1_767_225_600;

export function defaultConfig(): Config {
  const tiles = (rows: number, background: Background): TileTweaks => ({
    rows,
    density: 'comfortable',
    shortcuts: true,
    topSites: true,
    background,
  });
  return {
    style: 'search',
    clock24h: true,
    clockFace: 'default',
    clockDate: true,
    greetingName: '',
    recentlyClosed: false,
    syncBackground: true,
    search: tiles(2, 'none'),
    minimal: { background: 'none' },
    clock: { ...tiles(1, 'dusk'), seconds: false, greeting: true, weight: 'light', size: 'large' },
    layout: { align: 'top', searchBox: 'solid' },
    backdrop: { dim: 0, blur: 0, brightness: 100, motion: 'normal', text: 'auto', imageTone: 'dark' },
    tiles: { shape: 'rounded', labels: true },
    widgets: { focus: false, quote: false, readingList: true, meters: false },
    focus: { text: '', done: false, day: 0 },
    pomodoro: { background: 'midnight', minutes: 25, breakMinutes: 5, until: 0, phase: 'focus' },
    dashboard: { background: 'graphite', shortcuts: true, topSites: true, greeting: true },
    zen: { background: 'clouds', time: true, search: true, shortcuts: false },
    split: { ...tiles(3, 'plum'), greeting: true },
    agenda: { background: 'linen', week: true, sites: true, note: '' },
    cinema: { background: 'aurora', bar: 'bottom', time: true, search: true },
  };
}

// ---------------------------------------------------------------------------------------------------------
// Validation helpers

type Obj = Record<string, unknown>;
export const isObj = (v: unknown): v is Obj => typeof v === 'object' && v !== null && !Array.isArray(v);
export const str = (v: unknown, max: number): string | null => (typeof v === 'string' ? v.slice(0, max) : null);
export const int = (v: unknown, min: number, max: number): number | null =>
  typeof v === 'number' && Number.isInteger(v) && v >= min && v <= max ? v : null;
export const oneOf = <T extends string>(v: unknown, choices: readonly T[]): T | null =>
  typeof v === 'string' && (choices as readonly string[]).includes(v) ? (v as T) : null;

/**
 * Rules of the keys that are not booleans ("group.key" for nested ones): allowed choices, an integer range, or the
 * maximum length of a text. The shape and the defaults come from defaultConfig().
 */
const RULES: Record<string, readonly string[] | readonly [number, number] | number> = {
  style: STYLES,
  greetingName: 40,
  'search.rows': [1, 4],
  'search.density': DENSITIES,
  'clock.rows': [1, 4],
  'clock.density': DENSITIES,
  'clock.weight': CLOCK_WEIGHTS,
  'clock.size': CLOCK_SIZES,
  'layout.align': ALIGNS,
  'layout.searchBox': SEARCH_BOXES,
  'backdrop.dim': [0, DIM_MAX],
  'backdrop.blur': [0, BLUR_MAX],
  'backdrop.brightness': [BRIGHTNESS_MIN, BRIGHTNESS_MAX],
  'backdrop.motion': MOTIONS,
  'backdrop.text': TEXT_MODES,
  'backdrop.imageTone': TONES,
  'tiles.shape': TILE_SHAPES,
  'focus.text': 80,
  'focus.day': [0, 99_991_231],
  clockFace: CLOCK_FACES,
  'pomodoro.minutes': [5, 120],
  'pomodoro.breakMinutes': [1, 60],
  'pomodoro.until': [0, 2_147_483_647],
  'pomodoro.phase': ['focus', 'break'],
  'split.rows': [1, 4],
  'split.density': DENSITIES,
  'agenda.note': 400,
  'cinema.bar': ['bottom', 'top'],
};

/** |v| if valid for |key| (whose default is |def|), else |def|. */
function valid(key: string, def: unknown, v: unknown): unknown {
  if (typeof def === 'boolean') return typeof v === 'boolean' ? v : def;
  // Every layout's background ("<layout>.background") takes the same values.
  const rule = key.endsWith('.background') ? BACKGROUNDS : RULES[key];
  if (typeof def === 'number') return int(v, ...(rule as [number, number])) ?? def;
  if (typeof rule === 'number') return str(v, rule) ?? def;
  if (rule === BACKGROUNDS && typeof v === 'string' && /^live:[a-z0-9][a-z0-9-]{0,31}$/.test(v)) return v;
  return oneOf(v, rule as readonly string[]) ?? def;
}

/** Merges every valid field of |raw| into the defaults; anything malformed or unknown keeps its default. */
export function parseConfig(raw: unknown): Config {
  const d = defaultConfig() as unknown as Obj;
  if (!isObj(raw)) return d as unknown as Config;
  const out: Obj = {};
  for (const [key, def] of Object.entries(d)) {
    if (isObj(def)) {
      const src = isObj(raw[key]) ? (raw[key] as Obj) : {};
      out[key] = Object.fromEntries(Object.entries(def).map(([k, dv]) => [k, valid(`${key}.${k}`, dv, src[k])]));
    } else {
      out[key] = valid(key, def, raw[key]);
    }
  }
  return out as unknown as Config;
}

// ---------------------------------------------------------------------------------------------------------
// Patches (newtab.setConfig takes any subset of the Config shape)

export type ConfigPatch = {
  [K in keyof Config]?: Config[K] extends object ? Partial<Config[K]> : Config[K];
};

/** Local (optimistic) application of a patch. */
export function applyPatch(config: Config, patch: ConfigPatch): Config {
  const out = { ...config } as Record<string, unknown>;
  for (const [key, value] of Object.entries(patch)) {
    if (value === undefined) continue;
    const current = out[key];
    out[key] = isObj(value) && isObj(current) ? { ...current, ...value } : value;
  }
  return out as unknown as Config;
}

// ---------------------------------------------------------------------------------------------------------
// Derived looks

/** yyyymmdd of |date| in local time (the focus note's day). */
export const dayStamp = (date: Date): number => date.getFullYear() * 10_000 + (date.getMonth() + 1) * 100 + date.getDate();

/**
 * Text color over the background: 'light' (white text), 'dark' (near-black text) or 'adaptive' (follows the
 * theme, for adaptive backgrounds). 'none' means the page's normal colors (no background).
 */
export function inkFor(
  background: Background,
  backdrop: Config['backdrop'],
  hasImage: boolean,
  liveTone: 'dark' | 'light' = 'dark',
): 'none' | 'light' | 'dark' | 'adaptive' {
  if (background === 'none' || (background === 'image' && !hasImage)) return 'none';
  if (backdrop.text !== 'auto') return backdrop.text;
  const tone: Tone = background === 'image' ? backdrop.imageTone : isLive(background) ? liveTone : toneOf(background);
  // Estimated luminance after the adjustments: light backgrounds count as 0.8, dark ones as 0.2.
  const base = tone === 'light' ? 0.8 : tone === 'dark' ? 0.2 : null;
  const factor = (backdrop.brightness / 100) * (1 - backdrop.dim / 100);
  if (base === null) {
    // Adaptive: deep in the dark theme already; in the light theme it turns dark once dimmed far enough.
    return factor < 0.6 ? 'light' : 'adaptive';
  }
  // Mid tones get light text (with its shadow): it holds up better than dark text over a dimmed photo.
  return base * factor >= 0.55 ? 'dark' : 'light';
}

/** Animation speed factor for a motion setting; 0 = a still frame. */
export const motionSpeed = (motion: Motion): number => (motion === 'off' ? 0 : motion === 'slow' ? 0.5 : 1);

/** A stored wallpaper as a data: URL, or null when |v| is anything else (never put unchecked text into CSS/DOM). */
export function wallpaperUrl(v: unknown): string | null {
  if (typeof v !== 'string' || v.length > 6 * 1024 * 1024) return null;
  return /^data:image\/(?:jpeg|png|webp);base64,[A-Za-z0-9+/]+={0,2}$/.test(v) ? v : null;
}
