// New tab page data layer: typed wrappers around the page bridge. Every reply is untrusted input: shapes are
// validated and strings capped here, so components only ever see well-formed values. Commands owned by other
// features (history.*, session.*) may not exist yet (404): callers treat a rejection as "hide that section".
// Contracts: docs/bridge/newtab.md (and history.md / session.md once those features land).
import { connectPage, type PageEvent } from '../../lib/page-bridge';

export type Style = 'search' | 'minimal' | 'clock';
export type Density = 'comfortable' | 'compact';
export const STYLES: readonly Style[] = ['search', 'minimal', 'clock'];
export const BACKGROUNDS = ['none', 'dusk', 'ocean', 'forest', 'ember', 'graphite'] as const;
export type Background = (typeof BACKGROUNDS)[number];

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
  greetingName: string;
  recentlyClosed: boolean;
  search: TileTweaks;
  minimal: { background: Background };
  clock: TileTweaks & { seconds: boolean; greeting: boolean };
}

export interface Shortcut {
  id: number;
  title: string;
  url: string;
}

export interface Site {
  url: string;
  title: string;
}

export interface LastSession {
  windows: number;
  tabs: number;
  savedAt: number;
  crashed: boolean;
}

export interface ClosedItem {
  id: number;
  kind: 'tab' | 'window';
  url: string;
  title: string;
  tabs: number;
  closedAt: number;
}

export const MAX_SHORTCUTS = 24;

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
    greetingName: '',
    recentlyClosed: false,
    search: tiles(2, 'none'),
    minimal: { background: 'none' },
    clock: { ...tiles(1, 'dusk'), seconds: false, greeting: true },
  };
}

// ---------------------------------------------------------------------------------------------------------
// Validation helpers

type Obj = Record<string, unknown>;
const isObj = (v: unknown): v is Obj => typeof v === 'object' && v !== null && !Array.isArray(v);
const str = (v: unknown, max: number): string | null => (typeof v === 'string' ? v.slice(0, max) : null);
const int = (v: unknown, min: number, max: number): number | null =>
  typeof v === 'number' && Number.isInteger(v) && v >= min && v <= max ? v : null;
const oneOf = <T extends string>(v: unknown, choices: readonly T[]): T | null =>
  typeof v === 'string' && (choices as readonly string[]).includes(v) ? (v as T) : null;

/** http(s) URLs only; anything else is not shown as a tile or link. */
export function httpUrl(v: unknown): string | null {
  if (typeof v !== 'string' || v.length > 4096) return null;
  try {
    const u = new URL(v);
    return u.protocol === 'https:' || u.protocol === 'http:' ? u.href : null;
  } catch {
    return null;
  }
}

function tweaks<T extends TileTweaks>(raw: unknown, base: T): T {
  if (!isObj(raw)) return base;
  return {
    ...base,
    rows: int(raw.rows, 1, 4) ?? base.rows,
    density: oneOf(raw.density, ['comfortable', 'compact'] as const) ?? base.density,
    shortcuts: typeof raw.shortcuts === 'boolean' ? raw.shortcuts : base.shortcuts,
    topSites: typeof raw.topSites === 'boolean' ? raw.topSites : base.topSites,
    background: oneOf(raw.background, BACKGROUNDS) ?? base.background,
  };
}

/** Merges every valid field of |raw| into the defaults. */
export function parseConfig(raw: unknown): Config {
  const d = defaultConfig();
  if (!isObj(raw)) return d;
  const clock = isObj(raw.clock) ? raw.clock : {};
  const minimal = isObj(raw.minimal) ? raw.minimal : {};
  return {
    style: oneOf(raw.style, STYLES) ?? d.style,
    clock24h: typeof raw.clock24h === 'boolean' ? raw.clock24h : d.clock24h,
    greetingName: str(raw.greetingName, 40) ?? d.greetingName,
    recentlyClosed: typeof raw.recentlyClosed === 'boolean' ? raw.recentlyClosed : d.recentlyClosed,
    search: tweaks(raw.search, d.search),
    minimal: { background: oneOf(minimal.background, BACKGROUNDS) ?? d.minimal.background },
    clock: {
      ...tweaks(raw.clock, d.clock),
      seconds: typeof clock.seconds === 'boolean' ? clock.seconds : d.clock.seconds,
      greeting: typeof clock.greeting === 'boolean' ? clock.greeting : d.clock.greeting,
    },
  };
}

function parseList<T>(raw: unknown, max: number, item: (v: Obj) => T | null): T[] | null {
  if (!isObj(raw) || !Array.isArray(raw.items)) return null;
  const out: T[] = [];
  for (const v of raw.items.slice(0, max)) {
    const parsed = isObj(v) ? item(v) : null;
    if (parsed) out.push(parsed);
  }
  return out;
}

export function parseShortcuts(raw: unknown): Shortcut[] | null {
  return parseList(raw, MAX_SHORTCUTS, (v) => {
    const id = int(v.id, 1, Number.MAX_SAFE_INTEGER);
    const url = httpUrl(v.url);
    return id && url ? { id, url, title: str(v.title, 80) ?? '' } : null;
  });
}

export function parseSites(raw: unknown): Site[] | null {
  return parseList(raw, 24, (v) => {
    const url = httpUrl(v.url);
    return url ? { url, title: str(v.title, 200) ?? '' } : null;
  });
}

export function parseLastSession(raw: unknown): LastSession | null {
  if (!isObj(raw) || raw.available !== true) return null;
  return {
    windows: int(raw.windows, 0, 10_000) ?? 0,
    tabs: int(raw.tabs, 0, 1_000_000) ?? 0,
    savedAt: int(raw.savedAt, 0, Number.MAX_SAFE_INTEGER) ?? 0,
    crashed: raw.crashed === true,
  };
}

export function parseClosed(raw: unknown): ClosedItem[] | null {
  return parseList(raw, 25, (v) => {
    const id = int(v.id, 0, Number.MAX_SAFE_INTEGER);
    const kind = oneOf(v.kind, ['tab', 'window'] as const);
    if (id === null || !kind) return null;
    return {
      id,
      kind,
      url: str(v.url, 2048) ?? '',
      title: str(v.title, 200) ?? '',
      tabs: int(v.tabs, 0, 100_000) ?? 0,
      closedAt: int(v.closedAt, 0, Number.MAX_SAFE_INTEGER) ?? 0,
    };
  });
}

// ---------------------------------------------------------------------------------------------------------
// Bridge

// The dev mock lives in its own lazily loaded chunk: never part of the page budget, never used inside CEF.
const bridge = connectPage((cmd, args) => import('./dev-mock').then((m) => m.devMock(cmd, args)));

export const isMock = bridge.mock;
export const call = (cmd: string, args: Record<string, unknown> = {}) => bridge.call(cmd, args);
export const subscribe = (fn: (e: PageEvent) => void) => bridge.subscribe(fn);

/** Bridge error code (404 = command does not exist yet), or 0 if unknown. */
export function errorCode(e: unknown): number {
  return isObj(e) && typeof e.code === 'number' ? e.code : 0;
}

export function errorText(e: unknown): string {
  if (isObj(e) && typeof e.message === 'string') {
    // "cmd failed (400): invalid url" -> "invalid url"
    const m = /\(\d+\): (.*)$/.exec(e.message);
    return (m ? m[1] : e.message) ?? '';
  }
  return String(e);
}

/** Opens |url|: in this tab, or in a background tab (middle-click, Ctrl/Cmd+click). */
export function openUrl(url: string, background: boolean): Promise<unknown> {
  return background ? call('tabs.new', { url, background: true }) : call('nav.go', { text: url });
}

// ---------------------------------------------------------------------------------------------------------
// Display helpers

export function hostOf(url: string): string {
  try {
    return new URL(url).hostname.replace(/^www\./, '');
  } catch {
    return '';
  }
}

export function label(title: string, url: string): string {
  return title.trim() || hostOf(url) || url;
}

export function monogram(title: string, url: string): string {
  const source = hostOf(url) || title.trim();
  return source ? [...source][0]!.toUpperCase() : '·';
}

/** Stable 0..5 bucket for the muted placeholder tints (tokens.css --mono-N-*). */
export function tint(key: string): number {
  let h = 0;
  for (let i = 0; i < key.length; i++) h = (h * 31 + key.charCodeAt(i)) | 0;
  return Math.abs(h) % 6;
}

// ---------------------------------------------------------------------------------------------------------
// Config patches (newtab.setConfig takes any subset of the Config shape)

export interface ConfigPatch {
  style?: Style;
  clock24h?: boolean;
  greetingName?: string;
  recentlyClosed?: boolean;
  search?: Partial<TileTweaks>;
  minimal?: Partial<Config['minimal']>;
  clock?: Partial<Config['clock']>;
}

/** Local (optimistic) application of a patch. */
export function applyPatch(config: Config, patch: ConfigPatch): Config {
  return {
    ...config,
    ...patch,
    search: { ...config.search, ...patch.search },
    minimal: { ...config.minimal, ...patch.minimal },
    clock: { ...config.clock, ...patch.clock },
  };
}

/** Same page for de-duplication: ignores a trailing slash and "www.". */
export function sameSite(a: string, b: string): boolean {
  const norm = (u: string) => u.replace(/^(https?:\/\/)www\./, '$1').replace(/\/$/, '');
  return norm(a) === norm(b);
}
