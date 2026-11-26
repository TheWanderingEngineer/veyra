// Data for the command palette (veyra://palette/, KEY-003/KEY-004/TAB-009): the bridge calls it may make
// (docs/bridge/palette.md), reply validation (every reply is untrusted input) and the result rows.
import { connectPage } from '../../lib/page-bridge';
import { fuzzyScore, rank, type RankField } from '../../lib/fuzzy';
// The dev mock (`npm run dev` only) is a lazy chunk: never loaded inside the browser.
export const bridge = connectPage((cmd, args) => import('./devMock').then((m) => m.devMock(cmd, args)));

/** Query prefixes (KEY-004). "?" (ask AI) is shown as not available yet. */
export type Prefix = '' | '>' | '@' | '*' | '#' | '/' | '?';
export const PREFIXES: { p: Exclude<Prefix, ''>; label: string }[] = [
  { p: '>', label: 'Commands' },
  { p: '@', label: 'Tabs' },
  { p: '*', label: 'Bookmarks' },
  { p: '#', label: 'History' },
  { p: '/', label: 'Settings' },
  { p: '?', label: 'Ask AI' },
];

export function splitQuery(text: string): { prefix: Prefix; q: string } {
  const c = text.charAt(0);
  if (c && '>@*#/?'.includes(c)) return { prefix: c as Prefix, q: text.slice(1).trim() };
  return { prefix: '', q: text.trim() };
}

export type Kind = 'cmd' | 'tab' | 'closed' | 'bookmark' | 'history' | 'setting' | 'profile' | 'info';

export interface Row {
  key: string; // Unique: "<kind>:<id>" (tests match on it).
  kind: Kind;
  title: string;
  detail: string;
  keys: string[];
  /** Extra text the query matches (keywords, URL). */
  extra: string;
  boost: number;
  act?: (current: boolean) => Promise<unknown>;
}

export interface Command {
  id: string;
  title: string;
  category: string;
  keywords: string;
  keys: string[];
  palette: boolean;
}

export interface Tab {
  id: number;
  windowId: number;
  title: string;
  url: string;
  active: boolean;
  here: boolean;
}

export interface Listing {
  platform: 'win' | 'mac';
  commands: Command[];
  recent: string[];
  tabs: Tab[];
}

const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);
const str = (v: unknown, max = 2048): string => (typeof v === 'string' ? v.slice(0, max) : '');
const int = (v: unknown): number | null => (typeof v === 'number' && Number.isSafeInteger(v) ? v : null);
const list = (v: unknown): unknown[] => (Array.isArray(v) ? v.slice(0, 1000) : []);

export async function loadListing(): Promise<Listing> {
  const r = await bridge.call('palette.list');
  if (!isObj(r)) throw new Error('malformed palette.list reply');
  const commands: Command[] = [];
  for (const c of list(r.commands)) {
    if (!isObj(c) || !str(c.id) || !str(c.title)) continue;
    commands.push({
      id: str(c.id, 64),
      title: str(c.title, 200),
      category: str(c.category, 60),
      keywords: str(c.keywords, 400),
      keys: list(c.keys).map((k) => str(k, 40)).filter(Boolean),
      palette: c.palette !== false,
    });
  }
  const tabs: Tab[] = [];
  for (const t of list(r.tabs)) {
    const id = isObj(t) ? int(t.id) : null;
    if (!isObj(t) || id === null) continue;
    tabs.push({ id, windowId: int(t.windowId) ?? 0, title: str(t.title, 1024), url: str(t.url, 8192), active: t.active === true, here: t.here === true });
  }
  return {
    platform: r.platform === 'mac' ? 'mac' : 'win',
    commands,
    recent: list(r.recent).map((x) => str(x, 64)).filter(Boolean),
    tabs,
  };
}

const ok = () => bridge.call('palette.close');

/** Display host of a URL ("" if none). */
export function host(url: string): string {
  try {
    const u = new URL(url);
    if (u.protocol === 'http:' || u.protocol === 'https:') return u.host;
    // veyra://newtab, chrome://extensions; file paths and data: URLs as they are.
    return u.host ? `${u.protocol}//${u.host}` : url.slice(0, 120);
  } catch {
    return url;
  }
}

const tabTitle = (title: string, url: string) => (url.startsWith('veyra://newtab') ? 'New Tab' : title || host(url) || 'Untitled');

export function commandRows(listing: Listing): Row[] {
  const recent = listing.recent;
  return listing.commands
    .filter((c) => c.palette && c.id !== 'palette.open')
    .map((c) => {
      const r = recent.indexOf(c.id);
      return {
        key: `cmd:${c.id}`,
        kind: 'cmd' as const,
        title: c.title,
        detail: c.category,
        keys: c.keys.slice(0, 1),
        extra: `${c.keywords} ${c.category}`,
        // Recent commands first (most recent highest), then registry order; a command wins a tie with a tab or
        // page of the same name ("new tab" runs New tab rather than switching to an open New Tab page).
        boost: r >= 0 ? 60 - r : 5,
        act: () => bridge.call('palette.run', { id: c.id }),
      };
    });
}

export function tabRows(tabs: Tab[]): Row[] {
  // This window's tabs first, then the other windows, each in strip order.
  return [...tabs.filter((t) => t.here), ...tabs.filter((t) => !t.here)].map((t) => ({
    key: `tab:${t.id}`,
    kind: 'tab' as const,
    title: tabTitle(t.title, t.url),
    detail: `${host(t.url)}${t.here ? '' : ' · other window'}${t.active ? ' · current' : ''}`,
    keys: [],
    extra: t.url,
    boost: t.here ? 2 : 0,
    act: () => bridge.call('palette.activateTab', { tabId: t.id }),
  }));
}

export async function closedRows(): Promise<Row[]> {
  const r = await bridge.call('session.recentlyClosed', { limit: 10 }).catch(() => null);
  if (!isObj(r)) return [];
  const rows: Row[] = [];
  for (const e of list(r.items)) {
    const id = isObj(e) ? int(e.id) : null;
    if (!isObj(e) || id === null) continue;
    const windowEntry = e.kind === 'window';
    const n = int(e.tabs) ?? 1;
    rows.push({
      key: `closed:${id}`,
      kind: 'closed',
      title: windowEntry ? `Window with ${n} tab${n === 1 ? '' : 's'}` : tabTitle(str(e.title, 1024), str(e.url, 8192)),
      detail: `Recently closed${windowEntry ? '' : ` · ${host(str(e.url, 8192))}`}`,
      keys: [],
      extra: str(e.url, 8192),
      boost: -1,
      act: async () => {
        await bridge.call('session.reopen', { id });
        await ok();
      },
    });
  }
  return rows;
}

const openUrl = (url: string) => (current: boolean) => bridge.call('palette.openUrl', { url, where: current ? 'current' : 'tab' });
const openable = (url: string) => /^(https?|file):\/\//i.test(url);

export async function bookmarkRows(q: string): Promise<Row[]> {
  if (!q) return [];
  const r = await bridge.call('bookmarks.search', { query: q.slice(0, 512), limit: 20 }).catch(() => null);
  if (!isObj(r)) return [];
  return list(r.items).flatMap((n): Row[] => {
    if (!isObj(n) || n.type !== 'url' || int(n.id) === null) return [];
    const url = str(n.url, 8192);
    if (!openable(url)) return [];
    return [{ key: `bookmark:${int(n.id)}`, kind: 'bookmark', title: str(n.title, 1024) || host(url), detail: host(url), keys: [], extra: url, boost: -5, act: openUrl(url) }];
  });
}

export async function historyRows(q: string): Promise<Row[]> {
  const r = await bridge.call('history.search', { query: q.slice(0, 512), limit: 20 }).catch(() => null);
  if (!isObj(r)) return [];
  const seen = new Set<string>();
  return list(r.items).flatMap((v): Row[] => {
    if (!isObj(v) || int(v.id) === null) return [];
    const url = str(v.url, 8192);
    if (!openable(url) || seen.has(url)) return [];
    seen.add(url);
    return [{ key: `history:${int(v.id)}`, kind: 'history', title: str(v.title, 1024) || host(url), detail: host(url), keys: [], extra: url, boost: -10, act: openUrl(url) }];
  });
}

/** Settings sections and a few rows (veyra://settings/#<id>, UI-022). */
const SETTINGS: [id: string, title: string, words: string][] = [
  ['profiles', 'Profiles', 'people add switch'],
  ['appearance', 'Appearance', 'theme light dark finish matte glossy frosted satin paper aurora'],
  ['search', 'Search engine', 'address bar default'],
  ['startup', 'On startup', 'restore session pages'],
  ['newtab', 'New tab page', 'shortcuts clock greeting'],
  ['privacy', 'Privacy', 'history retention excluded sites'],
  ['clear-history', 'Clear browsing history', 'delete privacy'],
  ['clear-data', 'Clear cookies and cache', 'site data delete privacy'],
  ['passwords', 'Passwords', 'saved logins sign in accounts generator import export'],
  ['shields', 'Shields', 'ads trackers blocking filter lists'],
  ['downloads', 'Downloads', 'folder location ask'],
  ['about', 'About Veyra', 'version'],
];

export function settingRows(): Row[] {
  return SETTINGS.map(([id, title, words]) => ({
    key: `setting:${id}`,
    kind: 'setting' as const,
    title: `Settings: ${title}`,
    detail: 'Settings',
    keys: [],
    extra: words,
    boost: -2,
    act: () => bridge.call('palette.openSettings', { section: id }),
  }));
}

export async function profileRows(): Promise<Row[]> {
  const r = await bridge.call('profiles.list').catch(() => null);
  if (!isObj(r)) return [];
  const current = int(r.currentId);
  const rows: Row[] = [];
  for (const p of list(r.profiles)) {
    const id = isObj(p) ? int(p.id) : null;
    if (!isObj(p) || id === null || id === current) continue;
    rows.push({
      key: `profile:${id}`,
      kind: 'profile',
      title: `Switch to profile: ${str(p.name, 100)}`,
      detail: 'Profiles',
      keys: [],
      extra: 'profile person',
      boost: -3,
      act: async () => {
        await bridge.call('profiles.open', { id });
        await ok();
      },
    });
  }
  rows.push({
    key: 'profile:new',
    kind: 'profile',
    title: 'New profile',
    detail: 'Profiles',
    keys: [],
    extra: 'add create person',
    boost: -3,
    act: async () => {
      await bridge.call('profiles.create', { open: true });
      await ok();
    },
  });
  return rows;
}

/** "Send tab to <device>" (SYNC-012, docs/bridge/synctabs.md): the sync account's other devices, none when signed
 *  out or in a private window (403). The sidebar confirms the send with a toast. */
export async function sendRows(): Promise<Row[]> {
  const r = await bridge.call('synctabs.devices').catch(() => null);
  if (!isObj(r) || r.signedIn !== true) return [];
  const rows: Row[] = [];
  for (const d of list(r.devices).slice(0, 20)) {
    const id = isObj(d) ? str(d.id, 64) : '';
    if (!isObj(d) || !id) continue;
    rows.push({
      key: `send:${id}`,
      kind: 'cmd',
      title: `Send tab to ${str(d.name, 100) || 'device'}`,
      detail: 'Sync',
      keys: [],
      extra: 'send share device phone laptop computer sync',
      boost: -2,
      act: async () => {
        await bridge.call('synctabs.send', { deviceId: id });
        await ok();
      },
    });
  }
  return rows;
}

export const info = (key: string, title: string, detail = ''): Row => ({ key: `info:${key}`, kind: 'info', title, detail, keys: [], extra: '', boost: 0 });

/** Ranks |rows| for |q| (fuzzy title match, keywords/URL weighted lower; boosts break ties). */
export function rankRows(rows: Row[], q: string, limit = 60): Row[] {
  const fields = (r: Row): RankField[] => [
    { text: r.title, weight: 1 },
    { text: r.extra, weight: 0.6 },
    { text: r.detail, weight: 0.5 },
  ];
  return rank(rows, q, fields, (r) => r.boost).slice(0, limit);
}

/** KEY-007: every command with a shortcut, grouped by category, filtered by |q|. */
export function shortcutGroups(listing: Listing, q: string): { category: string; rows: Command[] }[] {
  const groups = new Map<string, Command[]>();
  for (const c of listing.commands) {
    if (!c.keys.length) continue;
    if (q && fuzzyScore(q, `${c.title} ${c.category} ${c.keys.join(' ')}`) < 0) continue;
    const g = groups.get(c.category) ?? [];
    g.push(c);
    groups.set(c.category, g);
  }
  return [...groups].map(([category, rows]) => ({ category, rows }));
}
