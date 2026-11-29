// Types and parsers of the sync bridge (docs/bridge/sync.md), shared by Settings -> Sync (pages/settings/syncApi.ts,
// a lazy chunk) and veyra://sync-internals/ (pages/sync-internals). Every reply and event is untrusted input and is
// validated here. Pure and import-free, so tests/sync.test.mjs can load it on its own.

export type SyncState = 'loading' | 'signed_out' | 'signing_in' | 'ok' | 'syncing' | 'offline' | 'error' | 'removed';
export type FlowKind =
  | ''
  | 'register'
  | 'signin'
  | 'recover'
  | 'change_password'
  | 'pair_show'
  | 'pair_join'
  | 'delete'
  | 'signout'
  | 'rotate';
export type FlowStep =
  | ''
  | 'working'
  | 'deriving'
  | 'recovery_kit'
  | 'new_password'
  | 'show_code'
  | 'compare'
  | 'waiting'
  | 'done'
  | 'error';
/** "Sync on metered connections": everything, everything except history (the default), nothing. */
export type MeteredMode = 'all' | 'except_history' | 'none';
export type LogKind = 'conflict' | 'integrity' | 'error' | 'rollback' | 'info';

export interface Flow {
  kind: FlowKind;
  step: FlowStep;
  progress: number;
  error: string;
  recoveryKey: string;
  kitText: string;
  code: string;
  sas: string;
  peerName: string;
}

export interface SyncProfile {
  dir: string;
  name: string;
  color: string;
  avatar: string;
  current: boolean;
  enabled: boolean;
  types: string[];
  syncId: string;
}

export interface SyncStatus {
  state: SyncState;
  message: string;
  server: string;
  username: string;
  accountId: string;
  deviceId: string;
  deviceName: string;
  lastSync: number;
  lastError: number;
  connected: boolean;
  rollbackWarning: boolean;
  recoveryKitPending: boolean;
  pendingChanges: number;
  collections: string[];
  /** Key epoch of the account (rises with every key rotation). */
  epoch: number;
  /** A key rotation was interrupted and must be finished (needs the password again). */
  rotationPending: boolean;
  meteredMode: MeteredMode;
  /** The current network is metered. */
  onMetered: boolean;
  /** Wire collections waiting for an unmetered network. */
  deferred: string[];
  /** Enrolled, but the OS keystore refused the sync keys (state 'error'): nothing syncs, nothing was deleted.
   *  sync.syncNow reads them again ("Try again"). */
  keysLocked: boolean;
  flow: Flow;
  profiles: SyncProfile[];
}

export interface Device {
  id: string;
  name: string;
  platform: string;
  created: number;
  lastSeen: number;
  current: boolean;
  revoked: boolean;
  verified: boolean;
  enrolledVia: string;
  /** An old copy of the device with this ID (same name and platform, unused since that one was added, idle > 1 day); '' if not. */
  replacedBy: string;
}

export interface Diagnostics {
  collections: { name: string; lastSeq: number; maxSeenSeq: number; records: number; pending: number; fullResync: boolean; lastSync: number }[];
  log: { time: number; kind: string; collection: string; message: string }[];
}

/** veyra://sync-internals/ (sync.internals). Times are ms since the epoch (0 = never), delays durations in ms. */
export interface Internals {
  account: {
    state: SyncState;
    message: string;
    server: string;
    serverId: string;
    accountId: string;
    deviceId: string;
    deviceName: string;
    username: string;
    epoch: number;
    rotationPending: boolean;
    recoveryKitPending: boolean;
    rollbackWarning: boolean;
    lastSync: number;
    lastError: number;
  };
  stream: { connected: boolean; lastEventMs: number; reconnectDelayMs: number; pollDelayMs: number };
  network: { metered: boolean; mode: MeteredMode };
  collections: InternalsCollection[];
  log: LogEntry[];
}

export interface InternalsCollection {
  name: string;
  type: string;
  lastSeq: number;
  maxSeenSeq: number;
  records: number;
  pending: number;
  /** Entries backed off after 5 conflicts. */
  stuck: number;
  oldestPendingMs: number;
  fullResync: boolean;
  lastSync: number;
  deferred: boolean;
  lastError: string;
  lastErrorMs: number;
}

export interface LogEntry {
  time: number;
  kind: LogKind;
  collection: string;
  message: string;
}

export interface DiagnosticsExport {
  json: string;
  filename: string;
}

export const STATES: readonly SyncState[] = ['loading', 'signed_out', 'signing_in', 'ok', 'syncing', 'offline', 'error', 'removed'];
const KINDS: readonly FlowKind[] = ['', 'register', 'signin', 'recover', 'change_password', 'pair_show', 'pair_join', 'delete', 'signout', 'rotate'];
const STEPS: readonly FlowStep[] = ['', 'working', 'deriving', 'recovery_kit', 'new_password', 'show_code', 'compare', 'waiting', 'done', 'error'];
export const METERED_MODES: readonly MeteredMode[] = ['all', 'except_history', 'none'];
export const LOG_KINDS: readonly LogKind[] = ['conflict', 'integrity', 'error', 'rollback', 'info'];

type Obj = Record<string, unknown>;
const isObj = (v: unknown): v is Obj => typeof v === 'object' && v !== null && !Array.isArray(v);
const str = (v: unknown, max: number): string => (typeof v === 'string' ? v.slice(0, max) : '');
const num = (v: unknown): number => (typeof v === 'number' && Number.isFinite(v) && v > 0 ? v : 0);
const int = (v: unknown): number => Math.floor(num(v));
const strs = (v: unknown, max: number): string[] =>
  Array.isArray(v) ? v.filter((x): x is string => typeof x === 'string' && x.length > 0 && x.length <= 64).slice(0, max) : [];
const metered = (v: unknown): MeteredMode => (METERED_MODES.includes(v as MeteredMode) ? (v as MeteredMode) : 'except_history');

function parseFlow(v: unknown): Flow {
  const o = isObj(v) ? v : {};
  return {
    kind: KINDS.includes(o.kind as FlowKind) ? (o.kind as FlowKind) : '',
    step: STEPS.includes(o.step as FlowStep) ? (o.step as FlowStep) : '',
    progress: Math.min(1, num(o.progress)),
    error: str(o.error, 500),
    recoveryKey: str(o.recoveryKey, 64),
    kitText: str(o.kitText, 4096),
    code: str(o.code, 16),
    sas: str(o.sas, 16),
    peerName: str(o.peerName, 80),
  };
}

function parseProfile(v: unknown): SyncProfile | null {
  if (!isObj(v) || typeof v.dir !== 'string' || !v.dir) return null;
  return {
    dir: v.dir.slice(0, 128),
    name: str(v.name, 120),
    color: str(v.color, 16),
    avatar: str(v.avatar, 32),
    current: v.current === true,
    enabled: v.enabled === true,
    types: strs(v.types, 16),
    syncId: str(v.syncId, 16),
  };
}

export function parseStatus(v: unknown): SyncStatus {
  if (!isObj(v) || !STATES.includes(v.state as SyncState)) throw new Error('malformed sync status');
  return {
    state: v.state as SyncState,
    message: str(v.message, 300),
    server: str(v.server, 512),
    username: str(v.username, 64),
    accountId: str(v.accountId, 64),
    deviceId: str(v.deviceId, 64),
    deviceName: str(v.deviceName, 80),
    lastSync: num(v.lastSync),
    lastError: num(v.lastError),
    connected: v.connected === true,
    rollbackWarning: v.rollbackWarning === true,
    recoveryKitPending: v.recoveryKitPending === true,
    pendingChanges: int(v.pendingChanges),
    collections: strs(v.collections, 300),
    epoch: int(v.epoch),
    rotationPending: v.rotationPending === true,
    meteredMode: metered(v.meteredMode),
    onMetered: v.onMetered === true,
    deferred: strs(v.deferred, 300),
    keysLocked: v.keysLocked === true,
    flow: parseFlow(v.flow),
    profiles: Array.isArray(v.profiles) ? v.profiles.map(parseProfile).filter((p): p is SyncProfile => p !== null).slice(0, 64) : [],
  };
}

export function parseDevices(v: unknown): Device[] {
  if (!isObj(v) || !Array.isArray(v.devices)) throw new Error('malformed sync.devices reply');
  const out: Device[] = [];
  for (const d of v.devices.slice(0, 200)) {
    if (!isObj(d) || typeof d.id !== 'string' || !d.id) continue;
    out.push({
      id: d.id.slice(0, 64),
      name: str(d.name, 80) || 'Unnamed device',
      platform: str(d.platform, 32),
      created: num(d.created),
      lastSeen: num(d.lastSeen),
      current: d.current === true,
      revoked: d.revoked === true,
      verified: d.verified === true,
      enrolledVia: str(d.enrolledVia, 32),
      replacedBy: str(d.replacedBy, 64),
    });
  }
  return out;
}

export function parseDiagnostics(v: unknown): Diagnostics {
  const o = isObj(v) ? v : {};
  const colls = Array.isArray(o.collections) ? o.collections : [];
  const log = Array.isArray(o.log) ? o.log : [];
  return {
    collections: colls.filter(isObj).map((c) => ({
      name: str(c.name, 64),
      lastSeq: num(c.lastSeq),
      maxSeenSeq: num(c.maxSeenSeq),
      records: int(c.records),
      pending: int(c.pending),
      fullResync: c.fullResync === true,
      lastSync: num(c.lastSync),
    })),
    log: log.filter(isObj).map((l) => ({ time: num(l.time), kind: str(l.kind, 16), collection: str(l.collection, 64), message: str(l.message, 300) })),
  };
}

function parseCollection(c: unknown): InternalsCollection | null {
  if (!isObj(c) || typeof c.name !== 'string' || !c.name || c.name.length > 64) return null;
  return {
    name: c.name,
    type: str(c.type, 32),
    lastSeq: int(c.lastSeq),
    maxSeenSeq: int(c.maxSeenSeq),
    records: int(c.records),
    pending: int(c.pending),
    stuck: int(c.stuck),
    oldestPendingMs: num(c.oldestPendingMs),
    fullResync: c.fullResync === true,
    lastSync: num(c.lastSync),
    deferred: c.deferred === true,
    lastError: str(c.lastError, 300),
    lastErrorMs: num(c.lastErrorMs),
  };
}

export function parseInternals(v: unknown): Internals {
  if (!isObj(v) || !isObj(v.account) || !STATES.includes(v.account.state as SyncState)) throw new Error('malformed sync.internals reply');
  const a = v.account;
  const s = isObj(v.stream) ? v.stream : {};
  const n = isObj(v.network) ? v.network : {};
  const seen = new Set<string>();
  const collections: InternalsCollection[] = [];
  for (const raw of Array.isArray(v.collections) ? v.collections.slice(0, 300) : []) {
    const c = parseCollection(raw);
    if (c && !seen.has(c.name)) {
      seen.add(c.name);
      collections.push(c);
    }
  }
  const log: LogEntry[] = [];
  for (const l of Array.isArray(v.log) ? v.log.slice(0, 300) : []) {
    if (!isObj(l)) continue;
    log.push({
      time: num(l.time),
      kind: LOG_KINDS.includes(l.kind as LogKind) ? (l.kind as LogKind) : 'info',
      collection: str(l.collection, 64),
      message: str(l.message, 500),
    });
  }
  return {
    account: {
      state: a.state as SyncState,
      message: str(a.message, 300),
      server: str(a.server, 512),
      serverId: str(a.serverId, 64),
      accountId: str(a.accountId, 64),
      deviceId: str(a.deviceId, 64),
      deviceName: str(a.deviceName, 80),
      username: str(a.username, 64),
      epoch: int(a.epoch),
      rotationPending: a.rotationPending === true,
      recoveryKitPending: a.recoveryKitPending === true,
      rollbackWarning: a.rollbackWarning === true,
      lastSync: num(a.lastSync),
      lastError: num(a.lastError),
    },
    stream: {
      connected: s.connected === true,
      lastEventMs: num(s.lastEventMs),
      reconnectDelayMs: num(s.reconnectDelayMs),
      pollDelayMs: num(s.pollDelayMs),
    },
    network: { metered: n.metered === true, mode: metered(n.mode) },
    collections,
    log,
  };
}

const DEFAULT_EXPORT_NAME = 'veyra-sync-diagnostics.json';

/** sync.exportDiagnostics: the JSON text (≤ 4 MB) and a plain file name (no path, no reserved characters). */
export function parseExport(v: unknown): DiagnosticsExport {
  if (!isObj(v) || typeof v.json !== 'string' || v.json.length > 4 * 1024 * 1024) throw new Error('malformed sync.exportDiagnostics reply');
  const name = str(v.filename, 128)
    .replace(/[\u0000-\u001f\u007f<>:"/\\|?*]/g, '')
    .replace(/^[.\s]+|[.\s]+$/g, '');
  return { json: v.json, filename: name || DEFAULT_EXPORT_NAME };
}

/** The browser's own reason for a refused command ("Sign out first."), without the "cmd failed (409): " prefix. */
export function reason(e: unknown): string {
  const text = e instanceof Error ? e.message : String(e);
  return e instanceof Error && e.name === 'PageBridgeError' ? text.replace(/^.*? failed \(-?\d+\): /, '') : text;
}

/** "Synced 2 min ago" */
export function ago(ms: number): string {
  if (!ms) return 'never';
  const d = Date.now() - ms;
  if (d >= 0 && d < 60_000) return 'just now';
  if (d >= 0 && d < 3_600_000) return `${Math.floor(d / 60_000)} min ago`;
  if (d >= 0 && d < 86_400_000) return `${Math.floor(d / 3_600_000)} h ago`;
  return new Date(ms).toLocaleString();
}

/** "Windows", "macOS", ... */
export const platformName = (p: string): string =>
  p.startsWith('windows') ? 'Windows' : p.startsWith('macos') ? 'macOS' : p || 'Unknown platform';
