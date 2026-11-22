// In-memory stand-in for the bookmarks feature during `npm run dev` (never loaded inside CEF: page-bridge.ts
// uses the real bridge whenever window.cefQuery exists). Mirrors docs/bridge/bookmarks.md closely enough to
// develop the manager; the C++ store (unit tested) is the reference.

interface MockNode {
  id: number;
  guid: string;
  parentId: number;
  index: number;
  type: 'url' | 'folder';
  title: string;
  url?: string;
  created: number;
  modified: number;
  deleted?: number;
  root?: string;
  trash?: boolean;
}

const nodes = new Map<number, MockNode>();
let nextId = 1;
const now = () => Date.now();

function make(parentId: number, type: 'url' | 'folder', title: string, url?: string, root?: string): MockNode {
  const id = nextId++;
  const n: MockNode = { id, guid: crypto.randomUUID(), parentId, index: 0, type, title, url, created: now() - id * 3.6e6, modified: now(), root };
  nodes.set(id, n);
  if (parentId) n.index = live(parentId).length - 1;
  return n;
}

const live = (parentId: number) =>
  [...nodes.values()].filter((n) => n.parentId === parentId && !n.deleted).sort((a, b) => a.index - b.index);

function renumber(parentId: number, order = live(parentId)) {
  order.forEach((n, i) => (n.index = i));
}

function out(n: MockNode) {
  const o: Record<string, unknown> = { ...n };
  delete o.trash;
  if (n.type === 'folder') o.childCount = n.deleted ? [...nodes.values()].filter((c) => c.parentId === n.id && !c.trash).length : live(n.id).length;
  return o;
}

function tree(n: MockNode, foldersOnly: boolean): Record<string, unknown> {
  const o = out(n);
  if (n.type === 'folder') o.children = live(n.id).filter((c) => !foldersOnly || c.type === 'folder').map((c) => tree(c, foldersOnly));
  return o;
}

function subtree(id: number): MockNode[] {
  const res: MockNode[] = [];
  const walk = (pid: number) => {
    for (const n of nodes.values()) if (n.parentId === pid && !n.trash) (res.push(n), walk(n.id));
  };
  walk(id);
  return res;
}

const ancestors = (id: number) => {
  const res: MockNode[] = [];
  for (let n = nodes.get(id); n && n.parentId; ) {
    n = nodes.get(n.parentId);
    if (n) res.unshift(n);
  }
  return res;
};

function fail(code: number, message: string): never {
  throw Object.assign(new Error(`${message} (${code})`), { code });
}

function get(id: unknown, folder?: boolean): MockNode {
  const n = typeof id === 'number' ? nodes.get(id) : undefined;
  if (!n || n.deleted || (folder && n.type !== 'folder')) fail(404, 'not found');
  return n;
}

function fixUrl(raw: unknown): string {
  let url = typeof raw === 'string' ? raw.trim() : '';
  if (url && !/^[a-z][a-z0-9+.-]*:/i.test(url)) url = 'https://' + url;
  try {
    const u = new URL(url);
    if (!['http:', 'https:', 'file:', 'ftp:', 'veyra:'].includes(u.protocol)) fail(400, 'url not allowed');
    return u.href;
  } catch {
    return fail(400, 'url not allowed');
  }
}

// Seed data.
const bar = make(0, 'folder', 'Bookmarks bar', undefined, 'bar');
const other = make(0, 'folder', 'Other bookmarks', undefined, 'other');
make(0, 'folder', 'Mobile bookmarks', undefined, 'mobile');
bar.index = 0;
other.index = 1;
nodes.get(3)!.index = 2;
make(bar.id, 'url', 'Veyra project', 'https://example.com/veyra');
const dev = make(bar.id, 'folder', 'Development');
make(dev.id, 'url', 'MDN Web Docs', 'https://developer.mozilla.org/');
make(dev.id, 'url', 'Svelte', 'https://svelte.dev/docs');
const nested = make(dev.id, 'folder', 'Chromium');
make(nested.id, 'url', 'CEF Forum', 'https://magpcss.org/ceforum/');
make(other.id, 'url', 'Wikipedia', 'https://en.wikipedia.org/wiki/Main_Page');
make(other.id, 'url', 'Hacker News', 'https://news.ycombinator.com/');
make(other.id, 'url', 'Local notes', 'file:///C:/notes/todo.txt');

/** Address-bar keywords (OMN-006): bookmark id -> keyword. */
const keywords = new Map<number, string>();

export function handle(cmd: string, a: Record<string, unknown>): unknown {
  console.info('[dev mock]', cmd, a);
  const ids = Array.isArray(a.ids) ? (a.ids as number[]) : [];
  switch (cmd) {
    case 'bookmarks.keywords':
      return { items: [...keywords].map(([id, keyword]) => ({ id, keyword })) };
    case 'bookmarks.setKeyword': {
      const k = String(a.keyword ?? '');
      if (k && [...keywords].some(([id, kw]) => kw === k && id !== a.id)) fail(409, 'not allowed');
      if (k) keywords.set(Number(a.id), k);
      else keywords.delete(Number(a.id));
      return { ok: true };
    }
    case 'bookmarks.tree': {
      const roots = a.root ? [get(a.root, true)] : live(0);
      return { roots: roots.map((r) => tree(r, a.foldersOnly === true)) };
    }
    case 'bookmarks.children': {
      const f = get(a.id, true);
      return { folder: out(f), items: live(f.id).map(out), path: ancestors(f.id).map(out) };
    }
    case 'bookmarks.lookup': {
      const items = [...nodes.values()].filter((n) => !n.deleted && n.url === a.url);
      return { bookmarked: items.length > 0, bookmarkable: true, url: a.url, items: items.map(out) };
    }
    case 'bookmarks.search': {
      const words = String(a.query).toLowerCase().split(/\s+/).filter(Boolean);
      const hits = [...nodes.values()].filter(
        (n) => !n.deleted && !n.root && words.length && words.every((w) => (n.title + ' ' + (n.url ?? '')).toLowerCase().includes(w)),
      );
      return { items: hits.map(out) };
    }
    case 'bookmarks.deleted':
      return { items: [...nodes.values()].filter((n) => n.trash).sort((x, y) => y.deleted! - x.deleted!).map(out), retentionDays: 30 };
    case 'bookmarks.add': {
      const parent = get(a.parentId ?? other.id, true);
      const folder = a.type === 'folder';
      const url = folder ? undefined : fixUrl(a.url);
      const title = String(a.title ?? '').trim() || (folder ? 'New folder' : url!);
      const n = make(parent.id, folder ? 'folder' : 'url', title, url);
      const order = live(parent.id).filter((c) => c !== n);
      const at = typeof a.index === 'number' && a.index >= 0 ? Math.min(a.index, order.length) : order.length;
      order.splice(at, 0, n);
      renumber(parent.id, order);
      return { id: n.id };
    }
    case 'bookmarks.update': {
      const n = get(a.id);
      if (n.root) fail(409, 'not allowed');
      if (typeof a.title === 'string') n.title = a.title.trim();
      if (a.url !== undefined) n.url = fixUrl(a.url);
      n.modified = now();
      return { ok: true };
    }
    case 'bookmarks.move': {
      const parent = get(a.parentId, true);
      const moving = ids.map((id) => get(id)).filter((n) => !ancestors(n.id).some((x) => ids.includes(x.id)));
      for (const n of moving) {
        if (n.root || n.id === parent.id || ancestors(parent.id).some((x) => x.id === n.id)) fail(409, 'not allowed');
      }
      const dest = live(parent.id);
      const end = typeof a.index === 'number' && a.index >= 0 && a.index < dest.length ? a.index : dest.length;
      const at = dest.slice(0, end).filter((n) => !moving.includes(n)).length;
      const sources = new Set(moving.map((n) => n.parentId));
      const order = dest.filter((n) => !moving.includes(n));
      order.splice(at, 0, ...moving);
      moving.forEach((n) => (n.parentId = parent.id));
      sources.forEach((s) => renumber(s));
      renumber(parent.id, order);
      return { ok: true };
    }
    case 'bookmarks.remove': {
      const entries = ids.map((id) => get(id)).filter((n) => !ancestors(n.id).some((x) => ids.includes(x.id)));
      if (entries.some((n) => n.root)) fail(409, 'not allowed');
      const t = now();
      for (const n of entries) {
        for (const c of subtree(n.id)) if (!c.deleted) c.deleted = t;
        n.deleted = t;
        n.trash = true;
      }
      new Set(entries.map((n) => n.parentId)).forEach((p) => renumber(p));
      return { removed: entries.map((n) => n.id) };
    }
    case 'bookmarks.restore': {
      const entries = ids.map((id) => nodes.get(id)).filter((n): n is MockNode => !!n?.trash);
      if (entries.length !== ids.length) fail(404, 'not found');
      entries.sort((x, y) => x.index - y.index);
      const restored = entries.map((n) => {
        const p = nodes.get(n.parentId);
        const target = p && !p.deleted ? p.id : other.id;
        const order = live(target);
        order.splice(target === n.parentId ? Math.min(n.index, order.length) : order.length, 0, n);
        for (const c of subtree(n.id)) delete c.deleted;
        delete n.deleted;
        delete n.trash;
        n.parentId = target;
        renumber(target, order);
        return { id: n.id, parentId: target };
      });
      return { restored };
    }
    case 'bookmarks.purge': {
      for (const id of ids) {
        for (const c of subtree(id)) nodes.delete(c.id);
        nodes.delete(id);
      }
      return { purged: ids.length };
    }
    case 'bookmarks.sort': {
      const f = get(a.id, true);
      const key = (n: MockNode) => (n.type === 'folder' ? '0' : '1') + (a.by === 'url' && n.url ? n.url : n.title).toLowerCase();
      const order = live(f.id);
      if (a.by === 'newest' || a.by === 'oldest') order.sort((x, y) => (a.by === 'newest' ? y.created - x.created : x.created - y.created));
      else order.sort((x, y) => key(x).localeCompare(key(y)));
      renumber(f.id, order);
      return { ok: true };
    }
    case 'bookmarks.open':
      console.info('[dev mock] open', ids.map((id) => nodes.get(id)?.url), a.where);
      return { ok: true };
  }
  return fail(404, 'unknown command');
}
