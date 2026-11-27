// Validation of the replies only the lazy parts of veyra://vault/ use (details, versions, notes, bulk results, device
// settings, change and notice events; docs/bridge/vault.md). Same rules as ./parse.ts, which holds what the startup
// bundle needs.
import type { BulkResult, DeviceSettings, GetReply, NoteReply, NoticeKind, Properties, VaultChangedEvent, VaultNoticeEvent, VersionInfo, Transfer, TransferError, TransferState } from '../../lib/vault-types';
import { fileUrl, ID, int, isObj, num, parseDevice, str } from '../../components/stash/parse';
import { parseCrumbs, parseItem } from './parse';

const pick = <T extends string>(list: readonly T[], v: unknown, fallback: T): T => (list.includes(v as T) ? (v as T) : fallback);
const isId = (v: unknown): v is string => typeof v === 'string' && ID.test(v);

export function parseProperties(v: unknown): Properties {
  const o = isObj(v) ? v : {};
  return {
    addedMs: int(o.addedMs),
    modifiedMs: int(o.modifiedMs),
    fileModifiedMs: int(o.fileModifiedMs),
    serverModifiedMs: int(o.serverModifiedMs),
    addedBy: parseDevice(o.addedBy),
    changedBy: parseDevice(o.changedBy),
    storedBytes: int(o.storedBytes),
    contentHash: /^[0-9a-f]{0,64}$/.test(str(o.contentHash, 64)) ? str(o.contentHash, 64) : '',
    verified: o.verified === true,
    location: parseCrumbs(o.location),
  };
}


export function parseGet(v: unknown): GetReply {
  const item = isObj(v) ? parseItem(v.item) : null;
  if (!item) throw new Error('malformed vault.get reply');
  return { item, path: parseCrumbs((v as Record<string, unknown>).path), properties: parseProperties((v as Record<string, unknown>).properties) };
}


export function parseVersions(v: unknown): VersionInfo[] {
  if (!isObj(v) || !Array.isArray(v.versions)) throw new Error('malformed vault.versions reply');
  return v.versions
    .filter(isObj)
    .map((x) => ({
      version: int(x.version),
      replacedMs: int(x.replacedMs),
      expiresMs: int(x.expiresMs),
      by: parseDevice(x.by),
      size: int(x.size),
      fileUrl: fileUrl(x.fileUrl),
    }))
    .filter((x) => x.version > 0)
    .slice(0, 20);
}


export function parseNote(v: unknown): NoteReply {
  if (!isObj(v) || typeof v.text !== 'string') throw new Error('malformed vault.note reply');
  return { title: str(v.title, 255), text: str(v.text, 4 * 1024 * 1024), version: int(v.version), monospace: v.monospace === true };
}


export function parseBulk(v: unknown): BulkResult {
  const o = isObj(v) ? v : {};
  const ids = (x: unknown) => (Array.isArray(x) ? x.filter(isId).slice(0, 1000) : []);
  return {
    done: int(o.done),
    renamed: ids(o.renamed),
    movedToRoot: ids(o.movedToRoot),
    failed: (Array.isArray(o.failed) ? o.failed : [])
      .filter((f) => isObj(f) && isId(f.id))
      .map((f) => ({ id: (f as Record<string, unknown>).id as string, reason: str((f as Record<string, unknown>).reason, 64) || 'internal' }))
      .slice(0, 1000),
  };
}


export function parseDeviceSettings(v: unknown): DeviceSettings {
  if (!isObj(v)) throw new Error('malformed vault.settings reply');
  const limits = [268435456, 536870912, 2147483648, 8589934592];
  return {
    cacheLimit: limits.includes(num(v.cacheLimit)) ? num(v.cacheLimit) : 536870912,
    cacheBytes: int(v.cacheBytes),
    meteredLarge: v.meteredLarge === 'allow' ? 'allow' : 'wait',
    downloadsDir: str(v.downloadsDir, 1024),
  };
}


export function parseChanged(v: unknown): VaultChangedEvent {
  const o = isObj(v) ? v : {};
  const out: VaultChangedEvent = { seq: int(o.seq), remote: o.remote === true };
  if (Array.isArray(o.ids)) out.ids = o.ids.filter(isId).slice(0, 200);
  return out;
}

const NOTICES: readonly NoticeKind[] = ['conflict', 'renamed', 'moved_to_root', 'dropped', 'quota', 'disk_full', 'integrity', 'source_changed', 'error', 'info'];
export function parseNotice(v: unknown): VaultNoticeEvent | null {
  if (!isObj(v) || typeof v.message !== 'string' || !v.message) return null;
  const out: VaultNoticeEvent = { kind: pick(NOTICES, v.kind, 'info'), message: str(v.message, 300) };
  if (Array.isArray(v.ids)) out.ids = v.ids.filter(isId).slice(0, 200);
  return out;
}

const T_STATES: readonly TransferState[] = ['queued', 'running', 'paused', 'waiting_network', 'waiting_metered', 'verifying', 'done', 'failed', 'cancelled'];
const T_ERRORS: readonly TransferError[] = ['', 'network', 'server', 'quota', 'disk_full', 'local_disk', 'integrity', 'source_changed', 'source_missing', 'cancelled', 'name'];

export function parseTransfer(v: unknown): Transfer | null {
  if (!isObj(v) || typeof v.id !== 'string' || !v.id || v.id.length > 64) return null;
  const t: Transfer = {
    id: v.id,
    direction: v.direction === 'down' ? 'down' : 'up',
    area: v.area === 'stash' ? 'stash' : 'vault',
    name: str(v.name, 255) || 'File',
    size: int(v.size),
    done: int(v.done),
    speed: int(v.speed),
    state: pick(T_STATES, v.state, 'queued'),
    error: pick(T_ERRORS, v.error, ''),
    target: str(v.target, 255),
    startedMs: int(v.startedMs),
    endedMs: int(v.endedMs),
  };
  if (isId(v.itemId)) t.itemId = v.itemId;
  if (typeof v.savedPath === 'string') t.savedPath = str(v.savedPath, 1024);
  return t;
}

export const parseTransfers = (v: unknown): Transfer[] =>
  Array.isArray(v) ? v.map(parseTransfer).filter((x): x is Transfer => x !== null).slice(0, 2000) : [];
