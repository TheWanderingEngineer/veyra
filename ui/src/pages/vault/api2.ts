// The vault.* / stash.* commands of the lazy parts of veyra://vault/ (docs/bridge/vault.md): writes, uploads,
// details, versions, notes, downloads, the clipboard and thumbnails. Replies validated by ./parse.ts / ./parse2.ts.
import type { PinRef } from '../../lib/vault-types';
import { parseStashItem } from '../../components/stash/parse';
import { call } from './api';
import { parseItem, parseItems } from './parse';
import { parseBulk, parseGet, parseNote, parseTransfers, parseVersions } from './parse2';

const itemOf = (v: unknown) => {
  const item = parseItem((v as { item?: unknown } | null)?.item);
  if (!item) throw new Error('malformed reply');
  return item;
};
const queued = (v: unknown) => Math.max(0, Number((v as { queued?: unknown } | null)?.queued) || 0);

export { call };

export const ops = {
  folders: async (parentId: string) => parseItems(((await call('vault.folders', { parentId })) as { folders?: unknown })?.folders, 10000).filter((f) => f.kind === 'folder'),
  get: async (id: string) => parseGet(await call('vault.get', { id })),
  versions: async (id: string) => parseVersions(await call('vault.versions', { id })),
  note: async (id: string) => parseNote(await call('vault.note', { id })),

  createFolder: async (parentId: string, name: string) => itemOf(await call('vault.createFolder', { parentId, name })),
  createNote: async (parentId: string, title: string, text: string, monospace = false) => itemOf(await call('vault.createNote', { parentId, title, text, monospace })),
  updateNote: async (id: string, baseVersion: number, title: string, text: string, monospace: boolean) =>
    itemOf(await call('vault.updateNote', { id, baseVersion, title, text, monospace })),
  createLink: async (parentId: string, url: string, title = '') => itemOf(await call('vault.createLink', { parentId, url, title })),
  rename: async (id: string, name: string) => itemOf(await call('vault.rename', { id, name })),
  move: async (ids: string[], folderId: string) => parseBulk(await call('vault.move', { ids, folderId })),
  copy: async (ids: string[], folderId: string) => parseBulk(await call('vault.copy', { ids, folderId })),
  trash: async (ids: string[]) => parseBulk(await call('vault.trash', { ids })),
  restore: async (ids: string[]) => parseBulk(await call('vault.restore', { ids })),
  purge: async (ids: string[]) => parseBulk(await call('vault.purge', { ids })),
  emptyTrash: async () => parseBulk(await call('vault.emptyTrash')),
  setTags: async (ids: string[], add: string[], remove: string[]) => parseBulk(await call('vault.setTags', { ids, add, remove })),
  pin: (ref: PinRef, pinned: boolean) => call('vault.pin', { ...ref, pinned }),
  reorderPins: (pins: PinRef[]) => call('vault.reorderPins', { pins }),

  pick: async (folderId: string, folders = false) => queued(await call('vault.pick', { folderId, folders })),
  drop: async (folderId: string, files: { name: string; size: number }[], hasLink: boolean, hasText: boolean) => {
    const r = (await call('vault.drop', { folderId, files, hasLink, hasText })) as { accepted?: unknown };
    return { accepted: r?.accepted === true, queued: queued(r) };
  },
  paste: async (folderId: string) => {
    const r = (await call('vault.paste', { folderId })) as { kind?: unknown };
    return { queued: queued(r), kind: typeof r?.kind === 'string' ? r.kind : 'none' };
  },
  replace: async (id: string, baseVersion: number) => queued(await call('vault.replace', { id, baseVersion })),
  open: (id: string, background = false, version?: number) => call('vault.open', version ? { id, version, background } : { id, background }),
  download: (ids: string[], saveAs = false) => call('vault.download', { ids, saveAs }),
  downloadVersion: (id: string, version: number) => call('vault.downloadVersion', { id, version }),
  restoreVersion: async (id: string, version: number) => itemOf(await call('vault.restoreVersion', { id, version })),
  copyToClipboard: async (id: string) => String(((await call('vault.copyToClipboard', { id })) as { kind?: unknown })?.kind ?? ''),
  setThumbnail: (id: string, version: number, data: string, width: number, height: number) => call('vault.setThumbnail', { id, version, data, width, height }),
  transfers: async () => parseTransfers(((await call('vault.transfers')) as { items?: unknown })?.items),
  cancelTransfer: (id: string) => call('vault.cancelTransfer', { id }),
  retryTransfer: (id: string) => call('vault.retryTransfer', { id }),
  showInFolder: (id: string) => call('vault.showInFolder', { id }),
  syncNow: () => call('vault.syncNow'),

  stashToVault: async (id: string, folderId?: string) => itemOf(await call('stash.toVault', folderId === undefined ? { id } : { id, folderId })),
  stashAddText: async (text: string) => parseStashItem(((await call('stash.addText', { text })) as { item?: unknown })?.item),
};
