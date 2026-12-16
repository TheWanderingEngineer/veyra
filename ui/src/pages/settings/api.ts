// Data layer of veyra://settings/: typed wrappers around the page bridge. Every reply is untrusted input and is
// validated here. Contracts: docs/bridge/settings.md, history.md, session.md, newtab.md, about.md. Commands of
// features that are not built yet fail (404); the page then hides or disables that part.
import { connectPage, type PageEvent } from '../../lib/page-bridge';

export type PrefValue = boolean | number | string;

export interface Pref {
  key: string;
  value: PrefValue;
  default: PrefValue;
  type: 'bool' | 'int' | 'string';
  editable: boolean;
  choices: string[] | null;
}

export interface AllSettings {
  prefs: Map<string, Pref>;
}

export type StartupMode = 'newtab' | 'restore' | 'pages';

export interface Startup {
  mode: StartupMode;
  pages: string[];
}

export interface HistorySettings {
  retentionDays: number;
  excludedHosts: string[];
}

/** The new tab layouts (NTP-001, NTP-008; "pomodoro" is the Focus layout). */
export const NTP_STYLES = ['search', 'minimal', 'clock', 'pomodoro', 'dashboard', 'zen', 'split', 'agenda', 'cinema'] as const;
export type NtpStyle = (typeof NTP_STYLES)[number];
/** The layouts with shortcut tiles of their own. */
export type NtpTileStyle = 'search' | 'clock' | 'split' | 'dashboard';
export const isNtpTileStyle = (s: NtpStyle): s is NtpTileStyle => s === 'search' || s === 'clock' || s === 'split' || s === 'dashboard';

/** The new tab page options this page edits (newtab.getConfig has more). */
export interface NtpConfig {
  style: NtpStyle;
  clock24h: boolean;
  greetingName: string;
  recentlyClosed: boolean;
  /** This device shares and follows the account's new tab background (device-local switch). */
  syncBackground: boolean;
  /** shortcuts/topSites of the layouts with tiles. */
  tiles: Record<NtpTileStyle, { shortcuts: boolean; topSites: boolean }>;
}

export interface Version {
  veyra: string;
  chromium: string;
  cef: string;
}

type Obj = Record<string, unknown>;
const isObj = (v: unknown): v is Obj => typeof v === 'object' && v !== null && !Array.isArray(v);
const isPrefValue = (v: unknown): v is PrefValue =>
  typeof v === 'boolean' || typeof v === 'string' || (typeof v === 'number' && Number.isFinite(v));
const str = (v: unknown, max: number): string => (typeof v === 'string' ? v.slice(0, max) : '');
const bool = (v: unknown, fallback: boolean): boolean => (typeof v === 'boolean' ? v : fallback);

function parsePref(v: unknown): Pref | null {
  if (!isObj(v) || typeof v.key !== 'string' || v.key.length === 0 || v.key.length > 128) return null;
  if (!isPrefValue(v.value)) return null;
  const type = v.type === 'bool' || v.type === 'int' || v.type === 'string' ? v.type : null;
  if (!type) return null;
  const choices = Array.isArray(v.choices)
    ? v.choices.filter((c): c is string => typeof c === 'string' && c.length <= 64)
    : null;
  return {
    key: v.key,
    value: v.value,
    default: isPrefValue(v.default) ? v.default : v.value,
    type,
    editable: v.editable === true,
    choices,
  };
}

export function parseAll(reply: unknown): AllSettings {
  if (!isObj(reply) || !Array.isArray(reply.items)) throw new Error('malformed settings.getAll reply');
  const prefs = new Map<string, Pref>();
  for (const raw of reply.items) {
    const p = parsePref(raw);
    if (p) prefs.set(p.key, p);
  }
  return { prefs };
}

function parseKeyValue(reply: unknown): { key: string; value: PrefValue } {
  if (!isObj(reply) || typeof reply.key !== 'string' || !isPrefValue(reply.value)) {
    throw new Error('malformed settings reply');
  }
  return { key: reply.key, value: reply.value };
}

function parseStartup(reply: unknown): Startup {
  if (!isObj(reply)) throw new Error('malformed session.getStartup reply');
  const mode = reply.mode === 'newtab' || reply.mode === 'pages' ? reply.mode : 'restore'; // SES-001: restore is the default.
  const pages = Array.isArray(reply.pages)
    ? reply.pages.filter((p): p is string => typeof p === 'string' && p.length > 0 && p.length <= 2048).slice(0, 20)
    : [];
  return { mode, pages };
}

/** macOS "Keep Veyra running when its last window closes" (docs/bridge/profiles.md); not supported elsewhere. */
export interface KeepRunning {
  supported: boolean;
  enabled: boolean;
}

export function parseKeepRunning(reply: unknown): KeepRunning {
  if (!isObj(reply)) throw new Error('malformed profiles.getKeepRunning reply');
  const supported = reply.supported === true;
  return { supported, enabled: supported && reply.enabled === true };
}

function parseHistorySettings(reply: unknown): HistorySettings {
  if (!isObj(reply) || typeof reply.retentionDays !== 'number' || !Array.isArray(reply.excludedHosts)) {
    throw new Error('malformed history.getSettings reply');
  }
  return {
    retentionDays: reply.retentionDays,
    excludedHosts: reply.excludedHosts.filter((h): h is string => typeof h === 'string' && h.length <= 253),
  };
}

function parseNtp(reply: unknown): NtpConfig {
  if (!isObj(reply)) throw new Error('malformed newtab.getConfig reply');
  const tiles = (raw: unknown, fallback: boolean) => {
    const o = isObj(raw) ? raw : {};
    return { shortcuts: bool(o.shortcuts, fallback), topSites: bool(o.topSites, fallback) };
  };
  return {
    style: (NTP_STYLES as readonly unknown[]).includes(reply.style) ? (reply.style as NtpStyle) : 'search',
    clock24h: bool(reply.clock24h, true),
    greetingName: str(reply.greetingName, 40),
    recentlyClosed: bool(reply.recentlyClosed, false),
    syncBackground: bool(reply.syncBackground, true),
    tiles: {
      search: tiles(reply.search, true),
      clock: tiles(reply.clock, true),
      split: tiles(reply.split, true),
      dashboard: tiles(reply.dashboard, true),
    },
  };
}

function parseVersion(reply: unknown): Version {
  if (!isObj(reply)) throw new Error('malformed about.version reply');
  return { veyra: str(reply.veyra, 64), chromium: str(reply.chromium, 64), cef: str(reply.cef, 128) };
}

// The dev mock is a separate chunk, only fetched outside CEF (`npm run dev`).
const bridge = connectPage(async (cmd, args) => (await import('./devMock')).devMock(cmd, args));

export const isMock = bridge.mock;

export const api = {
  all: async () => parseAll(await bridge.call('settings.getAll')),
  set: async (key: string, value: PrefValue) => parseKeyValue(await bridge.call('settings.set', { key, value })),
  reset: async (key: string) => parseKeyValue(await bridge.call('settings.reset', { key })),
  /** THM-004: the look as the browser serves it ({params, systemAccent}): a palette that follows the OS accent. */
  look: () => bridge.call('settings.getTheme') as Promise<{ params?: Record<string, number | string>; systemAccent?: string } | null>,
  clearBrowsingData: (what: { cookies: boolean; cache: boolean }) => bridge.call('settings.clearBrowsingData', what),
  /** Every saved password becomes a tombstone (docs/bridge/passwords.md, HIS-003); `{deleted}`, validated by the
   *  caller (passwordsModel.ts parseCleared, kept out of the page's eager JS). */
  clearPasswords: () => bridge.call('passwords.clearAll'),

  startup: async () => parseStartup(await bridge.call('session.getStartup')),
  setStartup: (mode: StartupMode, pages?: string[]) =>
    bridge.call('session.setStartup', pages ? { mode, pages } : { mode }),
  keepRunning: async () => parseKeepRunning(await bridge.call('profiles.getKeepRunning')),
  setKeepRunning: (enabled: boolean) => bridge.call('profiles.setKeepRunning', { enabled }),

  history: async () => parseHistorySettings(await bridge.call('history.getSettings')),
  setRetention: (days: number) => bridge.call('history.setRetention', { days }),
  excludeHost: (host: string) => bridge.call('history.addExcludedHost', { host }),
  includeHost: (host: string) => bridge.call('history.removeExcludedHost', { host }),
  clearHistory: () => bridge.call('history.clearAll'),
  /** hostLists: Chromium's hidden lists of visited sites go too, at the next start (PRIV-022). */
  deleteHistoryRange: (from: number, to: number) => bridge.call('history.deleteRange', { from, to, hostLists: true }),

  newtab: async () => parseNtp(await bridge.call('newtab.getConfig')),
  setNewtab: async (partial: Record<string, unknown>) => parseNtp(await bridge.call('newtab.setConfig', partial)),

  version: async () => parseVersion(await bridge.call('about.version')),

  /** Raw command for lazily loaded sections with their own data layer (./shieldsApi.ts). */
  call: (cmd: string, args?: Record<string, unknown>) => bridge.call(cmd, args),

  /**
   * Sets the route's main listener; the page's single event subscription opens on the first call (the settings
   * and site settings routes each set theirs, main.ts). Sections add listeners with `onPageEvent`.
   */
  onEvent(listener: (e: PageEvent) => void): void {
    primary = listener;
    if (subscribed) return;
    subscribed = true;
    bridge.subscribe((e) => {
      primary(e);
      for (const l of extra) l(e);
    });
  },
};

let subscribed = false;
let primary: (e: PageEvent) => void = () => {};
const extra = new Set<(e: PageEvent) => void>();
/** Listens for page events in a lazily loaded section. Returns the unsubscribe function. */
export function onPageEvent(listener: (e: PageEvent) => void): () => void {
  extra.add(listener);
  return () => extra.delete(listener);
}
