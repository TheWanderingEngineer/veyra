// The Dashboard document (WRK-005; docs/bridge/dashboard.md): the widget kinds with their sizes and the shape of
// the document (data.v = 1); what the page needs at once. Validation of stored data: schema.ts; starter layouts:
// starters.ts (both lazy chunks). Pure (unit tested in tests/dashboard.test.mjs); no imports.

export type WidgetType =
  | 'clock'
  | 'calendar'
  | 'countdown'
  | 'notes'
  | 'todo'
  | 'links'
  | 'watch'
  | 'feed'
  | 'json'
  | 'weather'
  | 'currency'
  | 'crypto'
  | 'meters'
  | 'readinglist';

export type Cfg = Record<string, unknown>;

export interface Widget {
  id: string;
  /** A WidgetType, or a kind from a newer version (kept as it is, shown as "not supported"). */
  type: string;
  x: number;
  y: number;
  w: number;
  h: number;
  /** The name the user gave it ("" = the kind's name). */
  title: string;
  /** Settings and content (notes, to-dos, links). */
  cfg: Cfg;
  /** What a live widget last showed (paints at once on load, detects changes). Never undone. */
  cache: Cfg;
}

export interface DashData {
  v: 1;
  widgets: Widget[];
}

/** A kind's name and sizes in grid cells (what it is about, its group and services: kinds.ts, lazy). */
export interface WidgetSpec {
  type: WidgetType;
  name: string;
  w: number;
  h: number;
  minW: number;
  minH: number;
  maxW: number;
  maxH: number;
  /** Fetches from the web (an address the user gives or a fixed service). */
  live: boolean;
}

// [w, h, minW, minH, maxW, maxH]
const spec = (type: WidgetType, name: string, [w, h, minW, minH, maxW = 12, maxH = 12]: number[], live = false): WidgetSpec => ({
  type,
  name,
  w: w!,
  h: h!,
  minW: minW!,
  minH: minH!,
  maxW,
  maxH,
  live,
});

export const SPECS: Record<WidgetType, WidgetSpec> = {
  clock: spec('clock', 'Clock', [3, 2, 2, 2, 8, 6]),
  calendar: spec('calendar', 'Calendar', [3, 4, 3, 3, 6, 6]),
  countdown: spec('countdown', 'Countdown', [3, 2, 2, 2, 6, 4]),
  notes: spec('notes', 'Notes', [4, 4, 2, 2]),
  todo: spec('todo', 'To-do list', [3, 4, 2, 2]),
  links: spec('links', 'Quick links', [4, 2, 2, 2]),
  watch: spec('watch', 'Watch a page', [3, 2, 2, 2, 8, 6], true),
  feed: spec('feed', 'News feed', [4, 4, 3, 3], true),
  json: spec('json', 'Live number', [3, 2, 2, 2, 6, 4], true),
  weather: spec('weather', 'Weather', [4, 3, 3, 2, 8, 5], true),
  currency: spec('currency', 'Currencies', [3, 3, 2, 2, 6, 6], true),
  crypto: spec('crypto', 'Crypto prices', [3, 3, 2, 2, 6, 6], true),
  meters: spec('meters', 'Veyra right now', [4, 2, 3, 2, 8, 3]),
  readinglist: spec('readinglist', 'Reading list', [4, 4, 3, 2, 8, 8]),
};

export const TYPES = Object.keys(SPECS) as WidgetType[];
export const isWidgetType = (t: unknown): t is WidgetType => typeof t === 'string' && t in SPECS;

export const MAX_WIDGETS = 60;

/** Refresh every live widget now (the toolbar's Refresh, the background alarm; live.ts every()). */
export const REFRESH_EVENT = 'dash:refresh';

export function newId(): string {
  const b = crypto.getRandomValues(new Uint8Array(5));
  return Array.from(b, (x) => x.toString(16).padStart(2, '0')).join('');
}

/** The data as stored (the same shape; a fresh copy). */
export const toStored = (d: DashData): Record<string, unknown> => JSON.parse(JSON.stringify(d)) as Record<string, unknown>;
