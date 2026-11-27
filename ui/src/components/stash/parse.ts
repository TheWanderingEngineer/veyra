// Validation of the stash.* replies and events (docs/bridge/vault.md) and the small helpers every Vault and Stash
// validator uses. Every reply is untrusted input, like syncModel.ts. Its own module, without presentation code, so the
// vault page's startup bundle carries only the validators (the popover's model is ./model.ts). Pure:
// tests/stash.test.mjs, tests/vault.test.mjs.
import type { DeviceRef, StashChangedEvent, StashItem, StashListReply, StashStatusReply, VaultState } from '../../lib/vault-types';

type Obj = Record<string, unknown>;
export const isObj = (v: unknown): v is Obj => typeof v === 'object' && v !== null && !Array.isArray(v);
export const str = (v: unknown, max = 1024): string => (typeof v === 'string' ? v.slice(0, max) : '');
export const num = (v: unknown, fallback = 0): number => (typeof v === 'number' && Number.isFinite(v) ? v : fallback);
export const int = (v: unknown, min = 0, max = Number.MAX_SAFE_INTEGER): number =>
  typeof v === 'number' && Number.isFinite(v) ? Math.min(max, Math.max(min, Math.round(v))) : min;

/** Node and stash item IDs: 22 characters of [A-Za-z0-9_-] ('' only for the root, which callers allow). */
export const ID = /^[A-Za-z0-9_-]{22}$/;

const STATES: readonly VaultState[] = ['private', 'signed_out', 'unavailable', 'loading', 'ready', 'syncing', 'offline', 'error'];
export const vaultState = (v: unknown): VaultState => (STATES.includes(v as VaultState) ? (v as VaultState) : 'error');

/** Only http(s) links are ever shown as links or opened. */
export const httpUrl = (v: unknown): string => {
  const s = str(v, 8192);
  return /^https?:\/\/[^\s]+$/i.test(s) ? s : '';
};
/** veyra://vault-file/... URLs (thumbnails, viewers) come from the browser; anything else is dropped. In the dev
 *  mock, data: images stand in for them. */
export const fileUrl = (v: unknown): string | null => {
  const s = str(v, 4096);
  return s.startsWith('veyra://vault-file/') || s.startsWith('data:image/') ? s : null;
};

export function parseDevice(v: unknown): DeviceRef {
  const o = isObj(v) ? v : {};
  return { id: str(o.id, 64), name: str(o.name, 80) || 'Unknown device', thisDevice: o.thisDevice === true };
}

const KINDS = ['text', 'link', 'image', 'file'] as const;
const ITEM_STATES = ['ready', 'pending', 'uploading', 'failed'] as const;

export function parseStashItem(v: unknown): StashItem | null {
  if (!isObj(v) || typeof v.id !== 'string' || !ID.test(v.id)) return null;
  const kind = KINDS.find((k) => k === v.kind);
  if (!kind) return null;
  const url = kind === 'link' ? httpUrl(v.url) : '';
  if (kind === 'link' && !url) return null;
  const item: StashItem = {
    id: v.id,
    kind,
    title: str(v.title, 300),
    size: int(v.size),
    createdMs: int(v.createdMs),
    expiresMs: int(v.expiresMs),
    device: parseDevice(v.device),
    thumb: fileUrl(v.thumb),
    fileUrl: fileUrl(v.fileUrl),
    viewable: v.viewable === true,
    state: ITEM_STATES.find((s) => s === v.state) ?? 'ready',
  };
  if (kind === 'text') item.text = str(v.text, 64 * 1024);
  if (url) item.url = url;
  if (typeof v.name === 'string') item.name = str(v.name, 255);
  if (typeof v.mime === 'string') item.mime = str(v.mime, 128);
  if (typeof v.progress === 'number') item.progress = Math.min(1, Math.max(0, num(v.progress)));
  if (typeof v.transferId === 'string') item.transferId = str(v.transferId, 64);
  if (!item.title) item.title = item.name || (item.text ?? '').split('\n')[0]!.slice(0, 120) || item.url || 'Untitled';
  return item;
}

export const parseStashItems = (v: unknown): StashItem[] =>
  Array.isArray(v) ? v.map(parseStashItem).filter((x): x is StashItem => x !== null).slice(0, 1000) : [];

export function parseStashList(v: unknown): StashListReply {
  if (!isObj(v) || !Array.isArray(v.items)) throw new Error('malformed stash.list reply');
  return { items: parseStashItems(v.items), ttlSeconds: int(v.ttlSeconds, 0, 2592000) || 86400, nowMs: int(v.nowMs) || Date.now() };
}

export function parseStashStatus(v: unknown): StashStatusReply {
  if (!isObj(v)) throw new Error('malformed stash.status reply');
  return {
    state: vaultState(v.state),
    count: int(v.count, 0, 100000),
    ttlSeconds: int(v.ttlSeconds, 0, 2592000) || 86400,
    nextExpiryMs: int(v.nextExpiryMs),
    nowMs: int(v.nowMs) || Date.now(),
  };
}

export function parseStashChanged(v: unknown): StashChangedEvent | null {
  if (!isObj(v)) return null;
  return { count: int(v.count, 0, 100000), nextExpiryMs: int(v.nextExpiryMs), ttlSeconds: int(v.ttlSeconds, 0, 2592000) || 86400 };
}
