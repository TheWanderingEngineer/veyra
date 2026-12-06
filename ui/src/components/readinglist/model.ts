// The sidebar's reading list (RL-001..RL-003; docs/bridge/readinglist.md): bridge replies and the list's views.
// Pure, unit tested in ui/tests/readinglist.test.mjs.

export interface ReadingItem {
  id: string;
  url: string;
  title: string;
  site: string;
  excerpt: string;
  minutes: number;
  lang: string;
  dir: '' | 'ltr' | 'rtl';
  read: boolean;
  permille: number;
  addedMs: number;
  readMs: number;
  offline: boolean;
}

/** The reader state of this window's tabs (readinglist.tab). */
export interface TabReaderState {
  tabId: number;
  windowId: number;
  reader: boolean;
  readerable: boolean;
  minutes: number;
  canSave: boolean;
  saved: boolean;
}

const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);
const str = (v: unknown, max: number): string => (typeof v === 'string' ? v.slice(0, max) : '');
const num = (v: unknown): number => (typeof v === 'number' && Number.isFinite(v) ? v : 0);
const ID = /^[0-9a-f]{32}$/;

function isWebUrl(url: string): boolean {
  if (url.length > 4096) return false;
  try {
    const u = new URL(url);
    return (u.protocol === 'https:' || u.protocol === 'http:') && !!u.hostname;
  } catch {
    return false;
  }
}

export function parseItem(v: unknown): ReadingItem | null {
  if (!isObj(v) || typeof v.id !== 'string' || !ID.test(v.id) || typeof v.url !== 'string' || !isWebUrl(v.url)) return null;
  const dir = str(v.dir, 8);
  return {
    id: v.id,
    url: v.url,
    title: str(v.title, 512),
    site: str(v.site, 128),
    excerpt: str(v.excerpt, 600),
    minutes: Math.min(999, Math.max(0, Math.round(num(v.minutes)))),
    lang: str(v.lang, 35),
    dir: dir === 'rtl' || dir === 'ltr' ? dir : '',
    read: v.read === true,
    permille: Math.min(1000, Math.max(0, Math.round(num(v.permille)))),
    addedMs: num(v.addedMs),
    readMs: num(v.readMs),
    offline: v.offline === true,
  };
}

/** readinglist.list: {items: [...]}; malformed entries are dropped. Throws on a malformed reply. */
export function parseList(reply: unknown): ReadingItem[] {
  if (!isObj(reply) || !Array.isArray(reply.items)) throw new Error('malformed readinglist.list reply');
  return reply.items.slice(0, 5000).map(parseItem).filter((i): i is ReadingItem => i !== null);
}

export function parseTabState(v: unknown): TabReaderState | null {
  if (!isObj(v) || typeof v.tabId !== 'number' || !Number.isInteger(v.tabId)) return null;
  return {
    tabId: v.tabId,
    windowId: Math.round(num(v.windowId)),
    reader: v.reader === true,
    readerable: v.readerable === true,
    minutes: Math.max(0, Math.round(num(v.minutes))),
    canSave: v.canSave === true,
    saved: v.saved === true,
  };
}

/** The title shown for an item: its title, else its address without the scheme. */
export function itemTitle(i: ReadingItem): string {
  return i.title.trim() || i.url.replace(/^https?:\/\//, '').replace(/\/$/, '');
}

/** Items matching |query| (title, site, address, excerpt; every word must match), unread and read apart. */
export function sections(items: readonly ReadingItem[], query: string): { unread: ReadingItem[]; read: ReadingItem[] } {
  const words = query.toLowerCase().split(/\s+/).filter(Boolean);
  const hit = (i: ReadingItem) => {
    if (!words.length) return true;
    const hay = `${i.title}\n${i.site}\n${i.url}\n${i.excerpt}`.toLowerCase();
    return words.every((w) => hay.includes(w));
  };
  const byAdded = (a: ReadingItem, b: ReadingItem) => b.addedMs - a.addedMs || (a.id < b.id ? -1 : 1);
  // Read items: most recently finished first.
  const byRead = (a: ReadingItem, b: ReadingItem) => b.readMs - a.readMs || byAdded(a, b);
  const shown = items.filter(hit);
  return { unread: shown.filter((i) => !i.read).sort(byAdded), read: shown.filter((i) => i.read).sort(byRead) };
}

/** "just now", "5 min ago", "3 h ago", "yesterday", "4 days ago", else a date. */
export function ago(ms: number, now: number): string {
  if (!ms) return '';
  const s = Math.max(0, (now - ms) / 1000);
  if (s < 60) return 'just now';
  if (s < 3600) return `${Math.floor(s / 60)} min ago`;
  if (s < 86400) return `${Math.floor(s / 3600)} h ago`;
  const days = Math.floor(s / 86400);
  if (days === 1) return 'yesterday';
  if (days < 7) return `${days} days ago`;
  return new Date(ms).toLocaleDateString(undefined, { day: 'numeric', month: 'short' });
}

/** The line under an item's title: site · reading time · progress. */
/** The parts of an item's second line (site, reading time, progress); each is shown isolated (bidi). */
export function itemMetaParts(i: ReadingItem): string[] {
  const parts = [i.site || hostOf(i.url)];
  if (i.minutes) parts.push(`${i.minutes} min`);
  if (!i.read && i.permille >= 20 && i.permille < 985) parts.push(`${Math.round(i.permille / 10)}% read`);
  return parts.filter(Boolean);
}

export function itemMeta(i: ReadingItem): string {
  return itemMetaParts(i).join(' · ');
}

export function hostOf(url: string): string {
  try {
    return new URL(url).hostname.replace(/^www\./, '');
  } catch {
    return '';
  }
}

/** The tab disposition for a click on an item: Ctrl/Cmd or middle click in the background. */
export function dispositionOf(e: { button?: number; ctrlKey?: boolean; metaKey?: boolean; shiftKey?: boolean }): string {
  if (e.button === 1 || e.ctrlKey || e.metaKey) return 'background';
  return 'tab';
}
