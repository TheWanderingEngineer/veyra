// Types of the vault.* / stash.* bridge (docs/bridge/vault.md, docs/VAULT_SPEC.md). Contract written 2026-11-27,
// before the implementation: the field names here are the source of truth for the bridge JSON. The UI helper may add
// UI-internal types in its own files; wire types change only together with docs/bridge/vault.md and the C++ side.
// Types only (plus small `as const` lists for validators): nothing here costs bytes unless a page imports a value.

/** Vault / Stash availability for this window. `private`: private windows never use the Vault. */
export type VaultState = 'private' | 'signed_out' | 'unavailable' | 'loading' | 'ready' | 'syncing' | 'offline' | 'error';
export const VAULT_STATES: readonly VaultState[] = ['private', 'signed_out', 'unavailable', 'loading', 'ready', 'syncing', 'offline', 'error'];

export type NodeKind = 'folder' | 'file' | 'note' | 'link';
export const NODE_KINDS: readonly NodeKind[] = ['folder', 'file', 'note', 'link'];

/** Filter chips and icons. Files are image | video | audio | document | archive | code | other. */
export type Category = 'folder' | 'image' | 'video' | 'audio' | 'document' | 'archive' | 'code' | 'note' | 'link' | 'other';
export const CATEGORIES: readonly Category[] = ['folder', 'image', 'video', 'audio', 'document', 'archive', 'code', 'note', 'link', 'other'];

/** The chips of the filter row (VAULT_SPEC §12.1) and the categories each one sends to vault.search / vault.list. */
export type FilterChip = 'all' | 'files' | 'images' | 'videos' | 'documents' | 'links' | 'notes';
export const FILTER_CATEGORIES: Readonly<Record<FilterChip, readonly Category[]>> = {
  all: [],
  files: ['image', 'video', 'audio', 'document', 'archive', 'code', 'other'],
  images: ['image'],
  videos: ['video'],
  documents: ['document'],
  links: ['link'],
  notes: ['note'],
};

export type SortKey = 'name' | 'modified' | 'added' | 'size' | 'kind';
export const SORT_KEYS: readonly SortKey[] = ['name', 'modified', 'added', 'size', 'kind'];

/** synced: on the server · pending: a queued change not applied yet (offline or in flight) · uploading: this device is
 *  uploading it (not visible on other devices yet) · failed: upload failed (Retry) · conflict: a "keep both" copy not
 *  opened yet · damaged: the server reports its stored data damaged. */
export type ItemState = 'synced' | 'pending' | 'uploading' | 'failed' | 'conflict' | 'damaged';

export interface DeviceRef {
  /** Device ID ('' if unknown). */
  id: string;
  /** Current name if the device still exists, else the name stored with the item. */
  name: string;
  thisDevice: boolean;
}

export interface VaultItem {
  /** 22-character ID. */
  id: string;
  /** '' = the Vault root. */
  parentId: string;
  kind: NodeKind;
  /** Folder / file name, note or link title. */
  name: string;
  /** Lowercase extension without the dot ('' if none). */
  ext: string;
  mime: string;
  category: Category;
  /** Bytes: files the plaintext size; folders the total of their subtree; notes their text size. */
  size: number;
  /** Folders: direct children. */
  childCount: number;
  /** Entered the Vault / last changed by a user (ms). */
  createdMs: number;
  modifiedMs: number;
  tags: string[];
  /** Folder pinned to Home. */
  pinned: boolean;
  /** veyra://vault-file/t/... (WebP) or null. Use as <img src>; never build it. */
  thumb: string | null;
  /** veyra://vault-file/n/... when the item can be shown in a tab (images, video, audio, PDF, text), else null. */
  fileUrl: string | null;
  viewable: boolean;
  /** Links. */
  url?: string;
  /** Notes: the first 200 characters. */
  notePreview?: string;
  state: ItemState;
  /** 0..1 while uploading. */
  progress?: number;
  /** Trash roots: when it was trashed / when it is deleted forever (ms). */
  trashedMs?: number;
  purgeMs?: number;
  addedBy: DeviceRef;
  changedBy: DeviceRef;
  /** Node version (send it back as baseVersion). */
  version: number;
  /** Kept earlier versions of the content. */
  versions: number;
}

/** Breadcrumb, root first; id '' = "Vault" (the root). */
export interface Crumb {
  id: string;
  name: string;
}

export interface Properties {
  addedMs: number;
  modifiedMs: number;
  /** The source file's own modification time (0 = unknown). */
  fileModifiedMs: number;
  /** Last change as the server recorded it. */
  serverModifiedMs: number;
  addedBy: DeviceRef;
  changedBy: DeviceRef;
  /** Bytes the server stores (encrypted, padded). */
  storedBytes: number;
  /** First 16 hex characters of the content hash ('' for folders, short notes, links). */
  contentHash: string;
  /** Downloaded on this device and the content hash matched. */
  verified: boolean;
  location: Crumb[];
}

export interface VersionInfo {
  version: number;
  replacedMs: number;
  expiresMs: number;
  by: DeviceRef;
  size: number;
  fileUrl: string | null;
}

export interface Collection {
  kind: 'folder' | 'tag';
  /** kind 'folder'. */
  id?: string;
  /** kind 'tag'. */
  tag?: string;
  title: string;
  count: number;
  size: number;
  /** Up to 4 thumbnail URLs for the card mosaic. */
  covers: string[];
  /** The pinned folder no longer exists (offer Unpin). */
  missing: boolean;
}

export interface TagCount {
  tag: string;
  count: number;
}

export type PinRef = { kind: 'folder'; id: string } | { kind: 'tag'; tag: string };

export type StashKind = 'text' | 'link' | 'image' | 'file';
export const STASH_KINDS: readonly StashKind[] = ['text', 'link', 'image', 'file'];

export interface StashItem {
  id: string;
  kind: StashKind;
  /** What to show as the first line: first line of text, page title or host, file name. */
  title: string;
  text?: string;
  url?: string;
  name?: string;
  mime?: string;
  size: number;
  /** Server time (ms). */
  createdMs: number;
  /** Server time (ms): created + the account's Stash lifetime. Compare with the reply's nowMs. */
  expiresMs: number;
  device: DeviceRef;
  thumb: string | null;
  fileUrl: string | null;
  viewable: boolean;
  /** pending: queued while offline · uploading: this device is still uploading it (others don't see it yet). */
  state: 'ready' | 'pending' | 'uploading' | 'failed';
  progress?: number;
  transferId?: string;
}

export type TransferState =
  | 'queued'
  | 'running'
  | 'paused'
  | 'waiting_network'
  | 'waiting_metered'
  | 'verifying'
  | 'done'
  | 'failed'
  | 'cancelled';

export type TransferError =
  | ''
  | 'network'
  | 'server'
  | 'quota'
  | 'disk_full'
  | 'local_disk'
  | 'integrity'
  | 'source_changed'
  | 'source_missing'
  | 'cancelled'
  | 'name';

export interface Transfer {
  id: string;
  direction: 'up' | 'down';
  area: 'vault' | 'stash';
  name: string;
  size: number;
  /** Bytes done. */
  done: number;
  /** Bytes per second (0 when not running). */
  speed: number;
  state: TransferState;
  error: TransferError;
  /** Folder name (uploads), "Stash", or "Downloads". */
  target: string;
  /** The node / stash item once it exists. */
  itemId?: string;
  /** Finished downloads: where the file was saved (for display; "Show in folder" uses vault.showInFolder). */
  savedPath?: string;
  startedMs: number;
  endedMs: number;
}

export interface Usage {
  usedBytes: number;
  vaultBytes: number;
  trashBytes: number;
  versionsBytes: number;
  stashBytes: number;
  /** used + available: show "used of capacity" ("24 GB of 586 GB"). */
  capacityBytes: number;
  availableBytes: number;
  /** 0 = no per-account quota. */
  quotaBytes: number;
  diskTotalBytes: number;
  diskFreeBytes: number;
  /** Free space kept for other things on the server's disk. */
  reserveBytes: number;
}

export interface VaultStatus {
  state: VaultState;
  /** One user-visible sentence ('' when fine). */
  message: string;
  /** Server host for the connection line ("thelostminipc", "100.74.232.97"). */
  serverHost: string;
  /** Live connection (event stream up). */
  connected: boolean;
  lastSyncMs: number;
  pendingOps: number;
  transfers: { running: number; queued: number; failed: number };
  usage: Usage | null;
  trashCount: number;
  stashCount: number;
  /** Account Stash lifetime. */
  ttlSeconds: number;
  /** Server disk or quota full: uploads wait. */
  storageFull: boolean;
  /** "Server presented older data" (VAULT_SPEC §7.4). */
  rollbackWarning: boolean;
  /** Items hidden because they failed their integrity check. */
  integrityErrors: number;
}

export interface BulkResult {
  done: number;
  renamed: string[];
  movedToRoot: string[];
  failed: { id: string; reason: string }[];
}

export interface ViewPrefs {
  view: 'grid' | 'list';
  sort: SortKey;
  desc: boolean;
  /** Details pane open. */
  details: boolean;
}

export interface DeviceSettings {
  /** Local encrypted cache limit (bytes): 256 MiB, 512 MiB (default), 2 GiB or 8 GiB. */
  cacheLimit: number;
  cacheBytes: number;
  meteredLarge: 'wait' | 'allow';
  /** Where downloads go (the profile's downloads folder). */
  downloadsDir: string;
}

export const CACHE_LIMITS = [268435456, 536870912, 2147483648, 8589934592] as const;

/** Stash lifetime presets (seconds) and the allowed custom range. */
export const STASH_TTL_PRESETS = { hour: 3600, day: 86400, week: 604800 } as const;
export const STASH_TTL_MIN = 600;
export const STASH_TTL_MAX = 2592000;

export type NoticeKind =
  | 'conflict'
  | 'renamed'
  | 'moved_to_root'
  | 'dropped'
  | 'quota'
  | 'disk_full'
  | 'integrity'
  | 'source_changed'
  | 'error'
  | 'info';

// ---- replies ----

export interface HomeReply {
  pinned: Collection[];
  recent: VaultItem[];
  tags: TagCount[];
  stash: StashItem[];
  status: VaultStatus;
  nowMs: number;
}

export interface ListReply {
  items: VaultItem[];
  total: number;
  /** The listed folder (null for the root and the trash). */
  folder: VaultItem | null;
  path: Crumb[];
}

export interface SearchReply {
  items: VaultItem[];
  total: number;
  stash: StashItem[];
}

export interface GetReply {
  item: VaultItem;
  path: Crumb[];
  properties: Properties;
}

export interface NoteReply {
  title: string;
  text: string;
  version: number;
  monospace: boolean;
}

export interface DropReply {
  /** false: the browser has no matching drag data; stream the files with vault.uploadBegin/uploadChunk/uploadEnd. */
  accepted: boolean;
  queued: number;
}

export interface PasteReply {
  queued: number;
  kind: 'files' | 'image' | 'link' | 'text' | 'none';
}

export interface StashListReply {
  items: StashItem[];
  ttlSeconds: number;
  nowMs: number;
}

export interface StashStatusReply {
  state: VaultState;
  count: number;
  ttlSeconds: number;
  /** Server time of the next expiry (0 = none). */
  nextExpiryMs: number;
  nowMs: number;
}

// ---- events ----

export interface VaultChangedEvent {
  seq: number;
  /** Changed items (<= 200); absent = reload the current view. */
  ids?: string[];
  remote: boolean;
}

export interface VaultTransfersEvent {
  items: Transfer[];
  removed?: string[];
}

export interface VaultNoticeEvent {
  kind: NoticeKind;
  message: string;
  ids?: string[];
}

export interface StashChangedEvent {
  count: number;
  nextExpiryMs: number;
  ttlSeconds: number;
}

export interface StashShowEvent {
  windowId: number;
}
