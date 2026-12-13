// Typed access to the history bridge commands (docs/bridge/history.md) for veyra://history/. Every reply is
// untrusted input: it is validated here and malformed rows are dropped.
import { connectPage, type PageBridge } from '../../lib/page-bridge';

export interface Visit {
  id: number;
  url: string;
  title: string;
  time: number;
}

export interface Cursor {
  before: number;
  beforeId: number;
}

export interface SearchResult {
  items: Visit[];
  next: Cursor | null;
}

export interface HistorySettings {
  retentionDays: number;
  excludedHosts: string[];
}

const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);
const isNum = (v: unknown): v is number => typeof v === 'number' && Number.isFinite(v);
const MAX_URL = 8192;

function parseVisit(v: unknown): Visit | null {
  if (!isObj(v) || !isNum(v.id) || !isNum(v.time) || typeof v.url !== 'string' || typeof v.title !== 'string') return null;
  if (v.url.length === 0 || v.url.length > MAX_URL) return null;
  return { id: v.id, url: v.url, title: v.title.slice(0, 1024), time: v.time };
}

export function parseSearch(reply: unknown): SearchResult {
  if (!isObj(reply) || !Array.isArray(reply.items)) throw new Error('malformed history.search reply');
  const items = reply.items.map(parseVisit).filter((v): v is Visit => v !== null);
  const n = reply.next;
  const next = isObj(n) && isNum(n.before) && isNum(n.beforeId) ? { before: n.before, beforeId: n.beforeId } : null;
  return { items, next };
}

function parseSettings(reply: unknown): HistorySettings {
  if (!isObj(reply) || !isNum(reply.retentionDays) || !Array.isArray(reply.excludedHosts)) {
    throw new Error('malformed history.getSettings reply');
  }
  return {
    retentionDays: reply.retentionDays,
    excludedHosts: reply.excludedHosts.filter((h): h is string => typeof h === 'string' && h.length <= 253),
  };
}

// The dev mock is a separate chunk, only fetched outside CEF (`npm run dev`).
const bridge: PageBridge = connectPage(async (cmd, args) => (await import('./devMock')).devMock(cmd, args));

export const isMock = bridge.mock;

export const api = {
  async search(query: string, cursor: Cursor | null, limit = 100): Promise<SearchResult> {
    const args: Record<string, unknown> = { query, limit };
    if (cursor) Object.assign(args, cursor);
    return parseSearch(await bridge.call('history.search', args));
  },
  async settings(): Promise<HistorySettings> {
    return parseSettings(await bridge.call('history.getSettings'));
  },
  deleteVisits: (ids: number[]) => bridge.call('history.deleteVisits', { ids }),
  deleteUrl: (url: string) => bridge.call('history.delete', { url }),
  /** hostLists (the time-range dialog, not "Remove day"): Chromium's hidden lists of visited sites go too, at the
   *  next start (PRIV-022). */
  deleteRange: (from: number, to: number, hostLists = false) =>
    bridge.call('history.deleteRange', hostLists ? { from, to, hostLists } : { from, to }),
  deleteHost: (host: string) => bridge.call('history.deleteHost', { host }),
  clearAll: () => bridge.call('history.clearAll'),
  excludeHost: (host: string) => bridge.call('history.addExcludedHost', { host }),
  includeHost: (host: string) => bridge.call('history.removeExcludedHost', { host }),
  /** Opens |url| in this tab, or in a new tab (background unless |foreground|). */
  open(url: string, newTab: boolean, foreground = false) {
    return newTab ? bridge.call('tabs.new', { url, background: !foreground }) : bridge.call('nav.go', { text: url });
  },
  onChanged(listener: () => void): void {
    bridge.subscribe((e) => {
      if (e.event === 'history.changed') listener();
    });
  },
};
