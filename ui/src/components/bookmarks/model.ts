// Bookmark types and reply validation (docs/bridge/bookmarks.md), shared by the sidebar pieces and the manager
// page (veyra://bookmarks/). Every reply is untrusted input: invalid nodes are dropped, never trusted.

export const BAR_ID = 1;
export const OTHER_ID = 2;
export const MOBILE_ID = 3;

export type RootKey = 'bar' | 'other' | 'mobile';

export interface BookmarkNode {
  id: number;
  parentId: number;
  index: number;
  type: 'url' | 'folder';
  title: string;
  url: string; // '' for folders
  deleted: number; // 0 when live
  root: RootKey | '';
  childCount: number;
}

export interface TreeNode extends BookmarkNode {
  children: TreeNode[];
}

const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);
const isId = (v: unknown): v is number => Number.isInteger(v) && (v as number) > 0;
const num = (v: unknown): number => (typeof v === 'number' && Number.isFinite(v) ? v : 0);
const str = (v: unknown, max: number): string => (typeof v === 'string' ? v.slice(0, max) : '');

export function parseNode(v: unknown): BookmarkNode | null {
  if (!isObj(v) || !isId(v.id) || (v.type !== 'url' && v.type !== 'folder')) return null;
  const root = v.root === 'bar' || v.root === 'other' || v.root === 'mobile' ? v.root : '';
  const url = v.type === 'url' ? str(v.url, 8192) : '';
  if (v.type === 'url' && !url) return null;
  return {
    id: v.id,
    parentId: Number.isInteger(v.parentId) ? (v.parentId as number) : 0,
    index: Number.isInteger(v.index) ? (v.index as number) : 0,
    type: v.type,
    title: str(v.title, 4096),
    url,
    deleted: num(v.deleted),
    root,
    childCount: Number.isInteger(v.childCount) ? Math.max(0, v.childCount as number) : 0,
  };
}

export function parseNodes(v: unknown): BookmarkNode[] {
  if (!Array.isArray(v)) return [];
  const out: BookmarkNode[] = [];
  for (const item of v) {
    const node = parseNode(item);
    if (node) out.push(node);
  }
  return out;
}

export function parseTree(v: unknown, depth = 0): TreeNode[] {
  if (!Array.isArray(v) || depth > 64) return [];
  const out: TreeNode[] = [];
  for (const item of v) {
    const node = parseNode(item);
    if (!node) continue;
    out.push({ ...node, children: node.type === 'folder' && isObj(item) ? parseTree(item.children, depth + 1) : [] });
  }
  return out;
}

/** Field of an object reply, or undefined. */
export function field(reply: unknown, key: string): unknown {
  return isObj(reply) ? reply[key] : undefined;
}

export function isIdValue(v: unknown): v is number {
  return isId(v);
}

const ROOT_TITLES: Record<RootKey, string> = { bar: 'Bookmarks bar', other: 'Other bookmarks', mobile: 'Mobile bookmarks' };

/** Name shown for a node: localized root names, else the title, else the URL. */
export function displayTitle(n: Pick<BookmarkNode, 'root' | 'title' | 'url'>): string {
  if (n.root) return ROOT_TITLES[n.root];
  return n.title.trim() || n.url || 'Untitled';
}

/** Flattened folder list for pickers: [{node, depth}] in tree order. */
export function flattenFolders(roots: TreeNode[], skip?: Set<number>): { node: TreeNode; depth: number }[] {
  const out: { node: TreeNode; depth: number }[] = [];
  const walk = (list: TreeNode[], depth: number) => {
    for (const n of list) {
      if (n.type !== 'folder' || skip?.has(n.id)) continue;
      out.push({ node: n, depth });
      walk(n.children, depth + 1);
    }
  };
  walk(roots, 0);
  return out;
}

/** "host/path" for http(s) URLs, else the whole URL (file:, veyra:, ...). */
export function shortUrl(url: string): string {
  try {
    const u = new URL(url);
    return u.protocol.startsWith('http') ? u.host.replace(/^www\./, '') + (u.pathname === '/' ? '' : u.pathname) : url;
  } catch {
    return url;
  }
}

/** Letter placeholder icon: first letter of the host (without "www.") or title, and a tint bucket 0..5. */
export function monogram(url: string, title: string): [string, number] {
  let host = '';
  try {
    host = new URL(url).hostname.replace(/^www\./, '');
  } catch {
    /* Not a URL. */
  }
  const s = host || title.trim();
  let h = 0;
  for (const c of s) h = (h * 31 + c.charCodeAt(0)) | 0;
  return [s ? [...s][0]!.toUpperCase() : '·', Math.abs(h) % 6];
}
