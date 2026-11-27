// Validation of the vault.* replies the startup bundle needs (docs/bridge/vault.md, lib/vault-types.ts; the rest is
// ./parse2.ts, lazy). Every reply is
// untrusted input: malformed items are dropped, strings are capped, enums fall back to a safe value, URLs that are
// not the browser's veyra://vault-file/ ones are discarded (as syncModel.ts does for Sync). Pure: tests/vault.test.mjs.
import type {
  Category,
  Collection,
  Crumb,
  HomeReply,
  ItemState,
  ListReply,
  NodeKind,
  SearchReply,
  SortKey,
  TagCount,
  Usage,
  VaultItem,
  VaultStatus,
  ViewPrefs,
} from '../../lib/vault-types';
import { fileUrl, httpUrl, ID, int, isObj, num, parseDevice, parseStashItems, str, vaultState } from '../../components/stash/parse';

const pick = <T extends string>(list: readonly T[], v: unknown, fallback: T): T => (list.includes(v as T) ? (v as T) : fallback);
const KINDS: readonly NodeKind[] = ['folder', 'file', 'note', 'link'];
const CATEGORIES: readonly Category[] = ['folder', 'image', 'video', 'audio', 'document', 'archive', 'code', 'note', 'link', 'other'];
const ITEM_STATES: readonly ItemState[] = ['synced', 'pending', 'uploading', 'failed', 'conflict', 'damaged'];
export const SORTS: readonly SortKey[] = ['name', 'modified', 'added', 'size', 'kind'];
const isId = (v: unknown): v is string => typeof v === 'string' && ID.test(v);
const tags = (v: unknown): string[] =>
  Array.isArray(v) ? [...new Set(v.filter((t): t is string => typeof t === 'string' && t.length > 0).map((t) => t.slice(0, 64)))].slice(0, 32) : [];

export function parseItem(v: unknown): VaultItem | null {
  if (!isObj(v) || !isId(v.id)) return null;
  const kind = pick(KINDS, v.kind, 'file');
  if (v.kind !== kind) return null;
  const parentId = v.parentId === '' || isId(v.parentId) ? (v.parentId as string) : '';
  const item: VaultItem = {
    id: v.id,
    parentId,
    kind,
    name: str(v.name, 255) || 'Untitled',
    ext: str(v.ext, 16).toLowerCase(),
    mime: str(v.mime, 128),
    category: kind === 'folder' ? 'folder' : kind === 'note' ? 'note' : kind === 'link' ? 'link' : pick(CATEGORIES, v.category, 'other'),
    size: int(v.size),
    childCount: int(v.childCount),
    createdMs: int(v.createdMs),
    modifiedMs: int(v.modifiedMs),
    tags: tags(v.tags),
    pinned: v.pinned === true,
    thumb: fileUrl(v.thumb),
    fileUrl: fileUrl(v.fileUrl),
    viewable: v.viewable === true,
    state: pick(ITEM_STATES, v.state, 'synced'),
    addedBy: parseDevice(v.addedBy),
    changedBy: parseDevice(v.changedBy),
    version: int(v.version, 0),
    versions: int(v.versions, 0, 1000),
  };
  if (kind === 'link') {
    const url = httpUrl(v.url);
    if (url) item.url = url;
  }
  if (kind === 'note' && typeof v.notePreview === 'string') item.notePreview = str(v.notePreview, 200);
  if (typeof v.progress === 'number') item.progress = Math.min(1, Math.max(0, num(v.progress)));
  if (typeof v.trashedMs === 'number' && v.trashedMs > 0) item.trashedMs = int(v.trashedMs);
  if (typeof v.purgeMs === 'number' && v.purgeMs > 0) item.purgeMs = int(v.purgeMs);
  return item;
}

export const parseItems = (v: unknown, max = 100000): VaultItem[] =>
  Array.isArray(v) ? v.slice(0, max).map(parseItem).filter((x): x is VaultItem => x !== null) : [];

export function parseCrumbs(v: unknown): Crumb[] {
  if (!Array.isArray(v)) return [];
  return v
    .filter((c): c is Record<string, unknown> => isObj(c) && (c.id === '' || isId(c.id)))
    .map((c) => ({ id: c.id as string, name: str(c.name, 255) || (c.id === '' ? 'Vault' : 'Folder') }))
    .slice(0, 65);
}

export function parseUsage(v: unknown): Usage | null {
  if (!isObj(v)) return null;
  const n = (k: string) => int(v[k]);
  return {
    usedBytes: n('usedBytes'),
    vaultBytes: n('vaultBytes'),
    trashBytes: n('trashBytes'),
    versionsBytes: n('versionsBytes'),
    stashBytes: n('stashBytes'),
    capacityBytes: n('capacityBytes'),
    availableBytes: n('availableBytes'),
    quotaBytes: n('quotaBytes'),
    diskTotalBytes: n('diskTotalBytes'),
    diskFreeBytes: n('diskFreeBytes'),
    reserveBytes: n('reserveBytes'),
  };
}

export function parseStatus(v: unknown): VaultStatus {
  if (!isObj(v)) throw new Error('malformed vault.status reply');
  const t = isObj(v.transfers) ? v.transfers : {};
  return {
    state: vaultState(v.state),
    message: str(v.message, 300),
    serverHost: str(v.serverHost, 255),
    connected: v.connected === true,
    lastSyncMs: int(v.lastSyncMs),
    pendingOps: int(v.pendingOps),
    transfers: { running: int(t.running), queued: int(t.queued), failed: int(t.failed) },
    usage: parseUsage(v.usage),
    trashCount: int(v.trashCount),
    stashCount: int(v.stashCount),
    ttlSeconds: int(v.ttlSeconds, 0, 2592000) || 86400,
    storageFull: v.storageFull === true,
    rollbackWarning: v.rollbackWarning === true,
    integrityErrors: int(v.integrityErrors),
  };
}

export function parseCollection(v: unknown): Collection | null {
  if (!isObj(v) || (v.kind !== 'folder' && v.kind !== 'tag')) return null;
  if (v.kind === 'folder' && !isId(v.id)) return null;
  if (v.kind === 'tag' && (typeof v.tag !== 'string' || !v.tag)) return null;
  const c: Collection = {
    kind: v.kind,
    title: str(v.title, 255) || (v.kind === 'tag' ? `#${str(v.tag, 64)}` : 'Folder'),
    count: int(v.count),
    size: int(v.size),
    covers: (Array.isArray(v.covers) ? v.covers : []).map(fileUrl).filter((x): x is string => x !== null).slice(0, 4),
    missing: v.missing === true,
  };
  if (v.kind === 'folder') c.id = v.id as string;
  else c.tag = str(v.tag, 64);
  return c;
}

export const parseCollections = (v: unknown): Collection[] =>
  Array.isArray(v) ? v.map(parseCollection).filter((x): x is Collection => x !== null).slice(0, 64) : [];

export const parseTags = (v: unknown): TagCount[] =>
  Array.isArray(v)
    ? v.filter((t) => isObj(t) && typeof t.tag === 'string' && t.tag).map((t) => ({ tag: str((t as Record<string, unknown>).tag, 64), count: int((t as Record<string, unknown>).count) })).slice(0, 500)
    : [];

export function parseHome(v: unknown): HomeReply {
  if (!isObj(v)) throw new Error('malformed vault.home reply');
  return {
    pinned: parseCollections(v.pinned),
    recent: parseItems(v.recent, 12),
    tags: parseTags(v.tags).slice(0, 20),
    stash: parseStashItems(v.stash).slice(0, 5),
    status: parseStatus(v.status),
    nowMs: int(v.nowMs) || Date.now(),
  };
}

export function parseList(v: unknown): ListReply {
  if (!isObj(v) || !Array.isArray(v.items)) throw new Error('malformed vault.list reply');
  const items = parseItems(v.items);
  return { items, total: Math.max(int(v.total), items.length), folder: parseItem(v.folder), path: parseCrumbs(v.path) };
}

export function parseSearch(v: unknown): SearchReply {
  if (!isObj(v) || !Array.isArray(v.items)) throw new Error('malformed vault.search reply');
  const items = parseItems(v.items, 500);
  return { items, total: Math.max(int(v.total), items.length), stash: parseStashItems(v.stash) };
}

export function parseViewPrefs(v: unknown): ViewPrefs {
  const o = isObj(v) ? v : {};
  return { view: o.view === 'list' ? 'list' : 'grid', sort: pick(SORTS, o.sort, 'name'), desc: o.desc === true, details: o.details === true };
}
