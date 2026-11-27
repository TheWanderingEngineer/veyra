// The startup part of the vault page's logic (VAULT_SPEC §12): routes, filter chips, sort labels, selection basics,
// tag completion in the search field, the storage meter and connection line, and the reason word of a failure. The
// rest is ./model.ts (lazy views, menus, dialogs; it re-exports this). Pure: tests/vault.test.mjs.
import type { Category, FilterChip, SortKey, Usage, VaultItem, VaultStatus } from '../../lib/vault-types';
import { bytes } from '../../components/stash/bytes';

/** Vault items dragged inside the page (a move onto a folder, a breadcrumb or the navigation). Same value as
 *  VAULT_MIME in components/stash/upload.ts. */
export const VAULT_MIME = 'application/x-veyra-vault';

export type View = 'home' | 'files' | 'stash' | 'collections' | 'recent' | 'trash';

export interface Route {
  view: View;
  /** Folder shown by 'files' ('' = root) or the trashed folder opened read-only in 'trash'. */
  folderId: string;
}

const VIEWS: readonly View[] = ['home', 'files', 'stash', 'collections', 'recent', 'trash'];

const ID = /^[A-Za-z0-9_-]{22}$/;

export function routeOf(hash: string): Route {
  const [view, id] = hash.replace(/^#\/?/, '').split('/');
  const v = VIEWS.includes(view as View) ? (view as View) : 'home';
  return { view: v, folderId: (v === 'files' || v === 'trash') && id && ID.test(id) ? id : '' };
}

export const hashOf = (r: Route): string => (r.view === 'home' ? '#/' : `#/${r.view}${r.folderId ? `/${r.folderId}` : ''}`);

export const CHIPS: readonly (readonly [FilterChip, string])[] = [
  ['all', 'All'],
  ['files', 'Files'],
  ['images', 'Images'],
  ['videos', 'Videos'],
  ['documents', 'Documents'],
  ['links', 'Links'],
  ['notes', 'Notes'],
];

export const CHIP_CATEGORIES: Readonly<Record<FilterChip, readonly Category[]>> = {
  all: [],
  files: ['image', 'video', 'audio', 'document', 'archive', 'code', 'other'],
  images: ['image'],
  videos: ['video'],
  documents: ['document'],
  links: ['link'],
  notes: ['note'],
};

/** Folders always stay visible while browsing (they lead to matching files). */
export const chipMatches = (item: VaultItem, chip: FilterChip, keepFolders = true): boolean =>
  chip === 'all' || (keepFolders && item.kind === 'folder') || CHIP_CATEGORIES[chip].includes(item.category);

export const SORT_LABELS: Readonly<Record<SortKey, string>> = {
  name: 'Name',
  modified: 'Date modified',
  added: 'Date added',
  size: 'Size',
  kind: 'Kind',
};

export interface Selection {
  ids: ReadonlySet<string>;
  /** Index the next Shift range starts from. */
  anchor: number;
}

export const emptySelection = (): Selection => ({ ids: new Set(), anchor: -1 });

/** Keeps only IDs still in the view (after a reload). */
export function pruneSelection(sel: Selection, order: readonly string[]): Selection {
  if (!sel.ids.size) return sel;
  const live = new Set(order);
  const ids = new Set([...sel.ids].filter((id) => live.has(id)));
  return ids.size === sel.ids.size ? sel : { ids, anchor: Math.min(sel.anchor, order.length - 1) };
}

export type Tone = 'ok' | 'busy' | 'off' | 'warn';

/** The connection line under the storage meter. */
export function connectionLine(s: VaultStatus): { text: string; tone: Tone } {
  const host = s.serverHost || 'your server';
  if (s.state === 'signed_out') return { text: 'Not signed in to Sync', tone: 'off' };
  if (s.state === 'private') return { text: 'Private window', tone: 'off' };
  if (s.state === 'unavailable') return { text: 'No Vault on the server', tone: 'warn' };
  if (s.storageFull) return { text: 'Server storage full', tone: 'warn' };
  if (s.state === 'offline') return { text: 'Offline — changes wait', tone: 'off' };
  if (s.state === 'error') return { text: s.message || "Can't reach the Vault", tone: 'warn' };
  if (s.state === 'loading') return { text: 'Getting your Vault ready…', tone: 'busy' };
  const busy = s.transfers.running + s.transfers.queued + s.pendingOps;
  if (s.state === 'syncing' || busy > 0) return { text: busy ? `Syncing ${busy} item${busy === 1 ? '' : 's'}…` : 'Syncing…', tone: 'busy' };
  return { text: `Connected · ${host}`, tone: s.connected ? 'ok' : 'busy' };
}

/** "24 GB of 586 GB" (used of usable capacity, decision D-1), the bar fraction and whether it is above 90 %. */
export function storageLine(u: Usage | null): { text: string; ratio: number; warn: boolean; hint: string } {
  if (!u || u.capacityBytes <= 0) return { text: 'Storage unknown', ratio: 0, warn: false, hint: '' };
  const ratio = Math.min(1, u.usedBytes / u.capacityBytes);
  const hint =
    u.quotaBytes > 0 && u.quotaBytes <= u.usedBytes + u.availableBytes
      ? `Your account may use ${bytes(u.quotaBytes)} on the server.`
      : `${bytes(u.capacityBytes)} is what is free for the Vault on the server's disk after keeping ${bytes(u.reserveBytes)} for other things.`;
  return { text: `${bytes(u.usedBytes)} of ${bytes(u.capacityBytes)}`, ratio, warn: ratio > 0.9, hint };
}

/** The reason word of a bridge failure: the start of its message before ": " (or the HTTP-like code's meaning). */
export function reasonOf(e: unknown): string {
  const err = e as { code?: number; message?: string } | null;
  const msg = String(err?.message ?? e ?? '');
  // PageBridgeError messages look like "vault.rename failed (409): name_taken: A file …".
  const inner = /failed \(-?\d+\): (.*)$/s.exec(msg)?.[1] ?? msg;
  const m = /^([a-z_]+): /.exec(inner);
  if (m) return m[1]!;
  const code = err?.code;
  return code === 503 ? 'offline' : code === 507 ? 'storage_full' : code === 403 ? 'forbidden' : code === 404 ? 'not_found' : code === 410 ? 'gone' : 'internal';
}
